"""Standalone SWD backup and deployment of an external GD32H77X SPI NOR volume."""
import argparse
from contextlib import ExitStack, contextmanager
import hashlib
import json
import os
from pathlib import Path
import sys
import struct
import subprocess
import tempfile
import time
import zlib

from pyocd.core.exceptions import TransferError
from pyocd.core.helpers import ConnectHelper
if __name__ == '__main__':
    sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from platform_config import _TKL_SPI_ROUTES, hardware_bindings_from_config, pmu_define_from_config
from toolchain_prepare import resolve_compiler
from gd32h77x_os.tools.firmware.pack_assets import CAPACITY, check_image

ROOT = Path(__file__).resolve().parent
BOX, DATA, CODE = 0x20038000, 0x20039000, 0x240A0000
BUFFERS = (DATA, 0x240A4000)
SIZE, STEP = CAPACITY, 16384
SCAN_BLOCKS = 32
HASHES = BOX + 0x100
PLATFORM = ROOT.parents[2]
SDK = PLATFORM.parents[1]
LOADER = ROOT / 'spi_nor_loader'
IDS = {'GD25Q256E': 0xc84019, 'MX25L25645G': 0xc22019, 'PY25Q256HB': 0x852019}
TLS = SDK / 'src/libtls/mbedtls-3.1.0'


def default_frequency(probe):
    return 20000000 if probe.description == 'Sipeed RV CMSIS-DAP' else 4000000


def allowed_ids(values):
    if values.get('CONFIG_ENABLE_GD32H77X_SPI_NOR') != 'y':
        raise ValueError('SPI NOR is disabled in the platform configuration')
    hardware_bindings_from_config(values)
    if values.get('CONFIG_GD32H77X_SPI_NOR_AUTO_DETECT') == 'y':
        return tuple(IDS.values())
    selected = [code for name, code in IDS.items() if values.get('CONFIG_GD32H77X_SPI_NOR_' + name) == 'y']
    if len(selected) != 1:
        raise ValueError('Expected one supported SPI NOR profile')
    return tuple(selected)


def load_image(path, values):
    allowed_ids(values)
    if not path.is_file() or path.stat().st_size != SIZE:
        raise ValueError(f'Expected an external image of exactly {SIZE} bytes')
    image = path.read_bytes()
    if len(image) != SIZE:
        raise ValueError('Image size changed during read')
    if values.get('CONFIG_ENABLE_GD32H77X_EXT_FS') == 'y':
        if not any(b'littlefs' in image[off:off+64] for off in (0, 4096)):
            raise ValueError('Missing LittleFS superblock magic')
        check_image(image)
    return image


def _clock(limit, source):
    for shift in range(8):
        if source <= limit * (2 << shift):
            return hex(0x00870007 | (shift << 28))
    raise ValueError('Selected SPI clock is below the available prescaler range')


def loader_flags(values):
    ids = allowed_ids(values)
    prefix = 'CONFIG_GD32H77X_SPI_NOR_'
    number = int(values[prefix + 'NUMBER'])
    clock = int(values[prefix + 'CLOCK_HZ'])
    read = int(values[prefix + 'DMA_READ_CLOCK_HZ']) or clock
    source = 64000000 if number < 3 else 300000000
    defines = {'NOR_SPI': f'SPI{number}', 'NOR_IDX': f'IDX_SPI{number}',
               'NOR_SOURCE': 'RCU_SPISRC_PER' if number < 3 else 'RCU_SPISRC_APB2',
               'NOR_RCU': f'RCU_SPI{number}', 'NOR_RST': f'RCU_SPI{number}RST',
               'COMMAND_CFG': _clock(clock, source), 'READ_CFG': _clock(read, source),
               'NOR_SUPPORTED(id)': '(' + ' || '.join(f'(id)=={hex(i)}' for i in ids) + ')'}
    pins = {name: values[prefix + name] for name in ('SCK', 'MISO', 'MOSI', 'CS')}
    if values.get('CONFIG_ENABLE_GD32H77X_POWER_HOLD') == 'y':
        pins['HOLD'] = values['CONFIG_GD32H77X_POWER_HOLD_GPIO']
        defines['HOLD_HIGH'] = int(values.get('CONFIG_ENABLE_GD32H77X_POWER_HOLD_ACTIVE_HIGH') == 'y')
    for name, pin in pins.items():
        defines[name + '_GPIO'] = 'GPIO' + pin[1]
        defines[name + '_RCU'] = 'RCU_GPIO' + pin[1]
        defines[name + '_PIN'] = 'GPIO_PIN_' + pin[2:]
        if name in ('SCK', 'MISO', 'MOSI'):
            defines[name + '_AF'] = 'GPIO_AF_' + str(_TKL_SPI_ROUTES[number][name][pin])
    return [f'-D{k}={v}' for k, v in defines.items()]


def build(write, values=None, *, benchmark=False):
    if benchmark and write:
        raise ValueError('RAM benchmark cannot enable NOR writes')
    target = values['CONFIG_GD32H77X_CANONICAL_CHIP']
    if target != 'GD32H77EIW':
        raise ValueError(f'Unvalidated loader SRAM layout for {target}')
    pmu = pmu_define_from_config(values)
    compiler = resolve_compiler()
    if not compiler:
        raise RuntimeError('Missing GD32H77X compiler. Run tos.py prepare')
    objcopy = compiler.with_name('arm-none-eabi-objcopy' + compiler.suffix)
    cmsis = PLATFORM / 'gd32h77x_os/gd32/CMSIS'
    vendor = cmsis.parent / 'GD32H77x_78x_standard_peripheral'
    components = PLATFORM / 'gd32h77x_os/components'
    includes = [cmsis, cmsis / 'Include', cmsis / 'GD/GD32H77x_78x/Include',
                vendor / 'Include', cmsis.parent / 'include', components / 'drivers',
                components / 'runtime', TLS / 'include']
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / 'tuya_tls_config.h').touch()
        elf = Path(tmp) / 'service.elf'
        binary = elf.with_suffix('.bin')
        subprocess.run([compiler, '-mcpu=cortex-m7', '-mthumb', '-O2',
                        '-nostdlib', '-Wall', '-Werror', '-T', 'loader.ld',
                        '-D' + target[:-2] + 'X' + target[-1], *loader_flags(values),
                        *(['-DRAM_BENCH'] if benchmark else []),
                        *(['-DALLOW_WRITE'] if write else []),
                        '-DMBEDTLS_CONFIG_FILE="sha_config.h"', '-I.', '-I', tmp,
                        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                        *['-I' + str(path) for path in includes], 'loader.c',
                        '-DUSE_STDPERIPH_DRIVER', *(['-D' + pmu] if pmu else []),
                        cmsis / 'GD/GD32H77x_78x/Source/system_gd32h77x_78x.c',
                        vendor / 'Source/gd32h77x_78x_pmu.c', vendor / 'Source/gd32h77x_78x_misc.c',
                        vendor / 'Source/gd32h77x_78x_gpio.c', vendor / 'Source/gd32h77x_78x_rcu.c',
                        TLS / 'library/sha256.c', TLS / 'library/platform_util.c',
                        '-lc', '-lgcc', '-o', elf], cwd=LOADER, check=True)
        subprocess.run([objcopy, '-O', 'binary', elf, binary], check=True)
        code = binary.read_bytes()
        if not code or CODE + len(code) > BUFFERS[1]:
            raise ValueError('Invalid service size or overlap with second transfer buffer')
        return code


def start(t, code, ids):
    t.reset_and_halt(t.ResetType.SYSRESETREQ)
    if (t.read32(0xe000ed00) >> 4) & 0xfff != 0xc27:
        raise RuntimeError('Expected a Cortex-M7 target')
    t.write_memory_block8(CODE, list(code))
    t.write32(BOX, 99)
    t.write32(0xe000ef50, 0)  # ICIALLU after replacing executable SRAM
    t.flush()
    if bytes(t.read_memory_block8(CODE, len(code))) != code:
        raise RuntimeError('SRAM load failed')
    for reg, value in [('primask', 1), ('control', 0), ('msp', 0x20040000),
                       ('xpsr', 1 << 24), ('pc', CODE | 1)]:
        t.write_core_register(reg, value)
    t.resume()
    wait_command(t, 0)
    print('JEDEC', hex(t.read32(BOX+12)), 'state', t.get_state(),
          'CFSR', hex(t.read32(0xe000ed28)), 'mailbox', t.read32(BOX))
    if t.read32(0xe000ed28) or t.read32(BOX) or t.read32(BOX+12) not in ids:
        raise RuntimeError('Service initialization failed')


def upload(t, slot, block):
    words = list(struct.unpack(f'<{STEP//4}I', block))
    for attempt in range(3):
        try:
            t.write_memory_block32(BUFFERS[slot], words)
            t.flush()
            return
        except TransferError:
            if attempt == 2:
                raise
            time.sleep(.2)


def submit(t, addr, block=None, slot=0):
    cmd = 1 if block is None else 2 + slot
    t.write32(BOX+4, addr)
    if block is not None:
        t.write32(BOX+48, (addr ^ cmd) ^ 0xffffffff)
        t.write32(BOX+8, zlib.crc32(block))
    t.write32(BOX, cmd)
    t.flush()


def wait_command(t, addr):
    deadline = time.monotonic() + 8
    while True:
        status = t.read32(BOX)
        if status == 0:
            break
        if status == 0xffffffff or time.monotonic() > deadline:
            raise RuntimeError(f'Flash error at {addr:#x}')
        time.sleep(.005)


def collect(t, addr):
    wait_command(t, addr)
    return struct.pack("<8I", *t.read_memory_block32(BOX+16, 8))


def command(t, addr):
    submit(t, addr)
    return collect(t, addr)


def scan_blocks(t):
    """Fetch independent 16 KiB hashes in batches, preserving resume granularity."""
    batch = STEP * SCAN_BLOCKS
    if SIZE % batch or HASHES + 32 * SCAN_BLOCKS > DATA:
        raise ValueError('Invalid scan geometry')
    for addr in range(0, SIZE, batch):
        t.write32(BOX+4, addr)
        t.write32(BOX, 4)
        t.flush()
        wait_command(t, addr)
        if t.read32(BOX+4) != (addr ^ 0xffffffff):
            raise RuntimeError(f'Incorrect scan address at {addr:#x}')
        words = t.read_memory_block32(HASHES, 8 * SCAN_BLOCKS)
        hashes = struct.pack(f'<{8 * SCAN_BLOCKS}I', *words)
        for index in range(SCAN_BLOCKS):
            yield addr + index * STEP, hashes[index*32:(index+1)*32]


def program_blocks(t, image, pending, *, double_buffer=True):
    # Preload only the inactive slot. Acknowledging the previous digest
    # always precedes publishing a new address, CRC or program command.
    slots = [None, None]
    active = None
    for index, addr in enumerate(reversed(pending), 1):
        chunk = image[addr:addr+STEP]
        if chunk in slots:
            slot = slots.index(chunk)
        else:
            slot = 1 - active[1] if active else 0
            try:
                upload(t, slot, chunk)
            except BaseException:
                # Do not reset the MCU in the middle of the preceding erase.
                if active:
                    verify_program(t, *active, len(pending))
                raise
            slots[slot] = chunk
        if active:
            verify_program(t, *active, len(pending))
        submit(t, addr, chunk, slot)
        active = (addr, slot, chunk, index)
        if not double_buffer:
            verify_program(t, *active, len(pending))
            active = None
    if active:
        verify_program(t, *active, len(pending))


def verify_program(t, addr, slot, chunk, index, total):
    if collect(t, addr) != digest(chunk):
        raise RuntimeError(f'Write failed at {addr:#x} in slot {slot}')
    if index == 1 or index % 64 == 0 or index == total:
        print(time.strftime('%T'), 'written and compared', index, '/', total)


def digest(data):
    return hashlib.sha256(data).digest()


def backup(t, path, reference):
    candidate = reference.read_bytes().ljust(SIZE, b'\xff') if reference else b''
    reused = 0
    with path.open('xb') as f:
        # With no reference, read one block at a time and copy it directly.
        checks = scan_blocks(t) if candidate else (
            (addr, command(t, addr)) for addr in range(0, SIZE, STEP))
        for addr, check in checks:
            data = candidate[addr:addr+STEP]
            if data and digest(data) == check:
                reused += 1
            else:
                if candidate and command(t, addr) != check:
                    raise RuntimeError(f'Flash changed while backing up {addr:#x}')
                data = struct.pack(f'<{STEP//4}I', *t.read_memory_block32(DATA, STEP//4))
            if digest(data) != check:
                raise RuntimeError(f'SWD checksum mismatch at {addr:#x}')
            f.write(data)
            if not addr:
                print('Header', data[:16])
            if (addr + STEP) % 1048576 == 0:
                print(time.strftime('%T'), (addr + STEP) >> 20, 'MiB')
        f.flush()
        os.fsync(f.fileno())
    print('Matching reference blocks:', reused, '/', SIZE//STEP)
    print(hashlib.sha256(path.read_bytes()).hexdigest(), path)


def verified_volume(directory):
    """Accept only the exact volume emitted by the offline pack/verify step."""
    data = (directory / 'assets.lfs').read_bytes()
    manifest = json.loads((directory / 'manifest.json').read_text())
    if len(data) != SIZE or digest(data).hex() != manifest['image']:
        raise ValueError(f'LittleFS volume does not match manifest in {directory}')
    return data


def plan(backup_path, directory):
    from gd32h77x_os.tools.firmware.import_wui1 import parse
    original = backup_path.read_bytes()
    image = (directory / 'assets.lfs').read_bytes()
    manifest = json.loads((directory / 'manifest.json').read_text())
    if (len(original) != SIZE or len(image) != SIZE
            or hashlib.sha256(original).hexdigest() != manifest['source']
            or hashlib.sha256(image).hexdigest() != manifest['image']
            or parse(original) != manifest['files']):
        raise ValueError('Backup or image does not match the WUI1 conversion manifest')
    return original, image


def deploy(t, original, image, resume=False, *, double_buffer=True):
    started = time.monotonic()
    # Place the block containing both superblocks last. A direct image is
    # authoritative, while migration and restore require an exact source.
    pending = []
    for addr, actual in scan_blocks(t):
        if (resume or original is None) and actual == digest(image[addr:addr+STEP]):
            continue
        if original is not None and actual != digest(original[addr:addr+STEP]):
            raise RuntimeError(f'Device differs from backup at {addr:#x}, aborting before erase')
        if original is None or original[addr:addr+STEP] != image[addr:addr+STEP]:
            pending.append(addr)
    checked = time.monotonic()
    print(f'Preflight passed in {checked-started:.2f}s, changed blocks: {len(pending)}')
    if not pending:
        print('Full flash SHA-256 already matches, no erase or program commands sent')
        return
    program_blocks(t, image, pending, double_buffer=double_buffer)
    programmed = time.monotonic()
    print(f'Program and compare: {programmed-checked:.2f}s, verifying {SIZE} bytes')
    for addr, actual in scan_blocks(t):
        if actual != digest(image[addr:addr+STEP]):
            raise RuntimeError(f'Final readback mismatch at {addr:#x}')
    end = time.monotonic()
    print(f'Full flash readback SHA-256 passed in {end-programmed:.2f}s, deploy total {end-started:.2f}s')


@contextmanager
def service(values, probe, *, write):
    ids = allowed_ids(values)
    code = build(write, values)
    with tempfile.TemporaryDirectory() as tmp, ExitStack() as cleanup:
        # pyOCD changes the process working directory while creating Session.
        cleanup.callback(os.chdir, Path.cwd())
        session = ConnectHelper.session_with_chosen_probe(
            unique_id=probe, target_override='cortex_m', connect_mode='attach',
            auto_unlock=False, dap_swj_use_dormant=True, resume_on_disconnect=False,
            project_dir=tmp, no_config=True, frequency=1000000, blocking=False)
        if session is None or session.probe.unique_id != probe:
            raise RuntimeError('Selected SWD probe disappeared or changed')
        with session:
            target = session.target
            try:
                start(target, code, ids)
                hz = default_frequency(session.probe)
                session.probe.set_clock(hz)
                session.probe.flush()
                print(f'SWD {hz} Hz, external NOR only')
                yield target
            finally:
                try:
                    session.probe.set_clock(1000000)
                finally:
                    target.reset(target.ResetType.SYSRESETREQ)
                    target.resume()


def flash_image(image, values, probe):
    if len(image) != SIZE:
        raise ValueError('Incorrect NOR image size')
    with service(values, probe, write=True) as target:
        deploy(target, None, image)


def main():
    # Keep the legacy migration/restore workflow separate from tos.py flash.
    from platform_flash_bridge import _board_flash_config, _choose_endpoint, _platform_config, _request
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backup', type=Path, help='New backup path or source for migration')
    parser.add_argument('-p', '--probe', default='')
    parser.add_argument('--resume', action='store_true')
    parser.add_argument('--single-buffer', action='store_true')
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--reference', type=Path, help='Reuse matching blocks in an existing image')
    action.add_argument('--write', type=Path, help='WUI1 conversion directory')
    action.add_argument('--restore', type=Path, help='Revert a WUI1 conversion')
    action.add_argument('--update', type=Path, help='Update from one verified volume directory to another')
    args = parser.parse_args()
    args.backup = args.backup.absolute()
    if args.reference:
        args.reference = args.reference.resolve(strict=True)
        if not args.reference.is_file():
            parser.error('Reference must be a file')
    using = {}
    for line in Path('.build/cache/using.config').read_text().splitlines():
        if line.startswith('CONFIG_') and '=' in line:
            key, value = line.split('=', 1)
            using[key] = value.strip('"')
    boards = str(SDK / 'boards')
    config = _board_flash_config(using, boards)
    values = _platform_config(using, boards)
    directory = args.write or args.restore or args.update
    if args.update:
        original, image = verified_volume(args.backup), verified_volume(args.update)
    elif directory:
        original, image = plan(args.backup, directory)
        if args.restore:
            original, image = image, original
    elif args.backup.exists() or args.resume:
        parser.error('Backup needs a new output path and cannot be resumed')
    _, probe = _choose_endpoint(config, *_request(config, args.probe), None, swd_only=True)
    with service(values, probe, write=bool(directory)) as target:
        if directory:
            deploy(target, original, image, args.resume, double_buffer=not args.single_buffer)
        else:
            backup(target, args.backup, args.reference)


if __name__ == '__main__':
    main()
