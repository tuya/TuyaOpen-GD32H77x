"""Exercise transfer ordering and rejection paths without connecting to SWD."""
from unittest.mock import Mock, patch
import os
import unittest
import json
import struct
from pathlib import Path
from tempfile import TemporaryDirectory

import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gd32h77x_os.tools.download import spi_nor_swd as swd


class ScanTest(unittest.TestCase):
    def test_session_restores_working_directory_on_failure(self):
        cwd = Path.cwd()

        def failed_open(**kwargs):
            os.chdir(kwargs["project_dir"])
            raise RuntimeError("connection failed")

        with patch.object(swd, "allowed_ids", return_value=(0xc84019,)), \
                patch.object(swd, "build", return_value=b"test"), \
                patch.object(swd.ConnectHelper, "session_with_chosen_probe", side_effect=failed_open):
            with self.assertRaisesRegex(RuntimeError, "connection failed"):
                with swd.service({}, "probe", write=False):
                    self.fail("session should not start")
        self.assertEqual(Path.cwd(), cwd)

    def test_probe_speed(self):
        self.assertEqual(swd.default_frequency(Mock(description='Sipeed RV CMSIS-DAP')), 20000000)
        self.assertEqual(swd.default_frequency(Mock(description='Arm DAPLink CMSIS-DAP')), 4000000)
        self.assertEqual(swd.default_frequency(Mock(description='Other')), 4000000)

    def test_two_batches(self):
        t = Mock()
        t.read32.side_effect = [0, 0xffffffff, 4, 0, 0xfffffff7]
        t.read_memory_block32.side_effect = [list(range(16)), list(range(16, 32))]
        with patch.multiple(swd, SIZE=16, STEP=4, SCAN_BLOCKS=2):
            values = list(swd.scan_blocks(t))
        self.assertEqual(values, [(i*4, struct.pack('<8I', *range(i*8, i*8+8))) for i in range(4)])
        self.assertEqual(t.flush.call_count, 2)

    def test_wrong_scan_address(self):
        t = Mock()
        t.read32.side_effect = [0, 0]
        with self.assertRaisesRegex(RuntimeError, 'Incorrect scan address'):
            next(swd.scan_blocks(t))
        t.read_memory_block32.assert_not_called()

    def test_backup_rereads_only_changed_blocks(self):
        device = b'AAAABBBBCCCC'
        blocks = [(i, swd.digest(device[i:i+4])) for i in (0, 4, 8)]
        t = Mock()
        t.read_memory_block32.return_value = [0x42424242]
        with TemporaryDirectory() as tmp, patch.multiple(swd, SIZE=12, STEP=4), \
                patch.object(swd, 'scan_blocks', return_value=iter(blocks)), \
                patch.object(swd, 'command', return_value=blocks[1][1]) as read:
            src, out = Path(tmp)/'ref', Path(tmp)/'backup'
            src.write_bytes(b'AAAAxxxxCCCC')
            swd.backup(t, out, src)
            self.assertEqual(out.read_bytes(), device)
            read.assert_called_once_with(t, 4)


class TransferTest(unittest.TestCase):
    def setUp(self):
        self.original = bytes(12)
        self.image = b'head' + bytes(4) + b'data'
        self.device = bytearray(self.original)
        self.writes = []
        self.reused = []
        self.slots = {}
        self.active = None
        self.overlaps = 0
        self.fail_upload = False
        self.corrupt = False
        self.loaded = False

    def transfer(self, target, addr):
        self.assertIsNone(self.active)
        return swd.digest(self.device[addr:addr+4])

    def upload(self, target, slot, block):
        if self.active:
            self.assertNotEqual(slot, self.active[1])
            self.overlaps += 1
            if self.fail_upload:
                raise RuntimeError('staging failed')
        self.slots[slot] = block
        self.loaded = True

    def submit(self, target, addr, block, slot):
        self.assertIsNone(self.active)
        self.assertEqual(block, self.slots[slot])
        if not self.loaded:
            self.reused.append(addr)
        self.loaded = False
        self.active = (addr, slot)
        self.writes.append(addr)

    def collect(self, target, addr):
        a, slot = self.active
        self.assertEqual(addr, a)
        self.device[addr:addr+4] = self.slots[slot]
        self.active = None
        return bytes(32) if self.corrupt else self.transfer(target, addr)

    def scan(self, target):
        for addr in range(0, len(self.device), 4):
            yield addr, self.transfer(target, addr)

    def deploy(self, resume=False, double_buffer=True):
        with patch.multiple(swd, SIZE=12, STEP=4, scan_blocks=self.scan,
                            upload=self.upload, submit=self.submit, collect=self.collect):
            swd.deploy(None, self.original, self.image, resume, double_buffer=double_buffer)

    def test_direct_image_updates_differences_then_skips_equal_image(self):
        self.original = None
        self.deploy()
        self.assertEqual(self.writes, [8, 0])
        self.assertEqual(self.device, self.image)
        self.writes.clear()
        self.deploy()
        self.assertEqual(self.writes, [])

    def test_pipeline(self):
        self.image = b'headbodydata'
        self.deploy()
        self.assertEqual(self.writes, [8, 4, 0])
        self.assertEqual(self.overlaps, 2)
        self.assertEqual(self.device, self.image)

    def test_single(self):
        self.deploy(double_buffer=False)
        self.assertEqual(self.overlaps, 0)
        self.assertEqual(self.device, self.image)
        self.assertEqual(set(self.slots), {0})

    def test_upload_failure_waits_for_active(self):
        self.fail_upload = True
        with self.assertRaisesRegex(RuntimeError, 'staging failed'):
            self.deploy()
        self.assertIsNone(self.active)
        self.assertEqual(self.writes, [8])

    def test_bad_digest_stops_before_next_command(self):
        self.corrupt = True
        with self.assertRaisesRegex(RuntimeError, 'Write failed'):
            self.deploy()
        self.assertEqual(self.overlaps, 1)
        self.assertEqual(self.writes, [8])

    def test_bench_cannot_program(self):
        with self.assertRaises(ValueError):
            swd.build(True, benchmark=True)

    def test_update_volume(self):
        with TemporaryDirectory() as folder, patch.object(swd, 'SIZE', len(self.image)):
            path = Path(folder)
            (path / 'manifest.json').write_text(json.dumps({'image': swd.digest(self.image).hex()}))
            volume = path / 'assets.lfs'
            volume.write_bytes(self.image)
            self.assertEqual(swd.verified_volume(path), self.image)
            for invalid in (self.original, self.image[:-1]):
                volume.write_bytes(invalid)
                with self.assertRaises(ValueError):
                    swd.verified_volume(path)

    def test_superblock_last(self):
        self.deploy()
        self.assertEqual(self.device, self.image)
        self.assertEqual(self.writes, [8, 0])

    def test_reject_before_erase(self):
        self.device[-1] = 1
        with self.assertRaises(RuntimeError):
            self.deploy(True)
        self.assertFalse(self.writes)

    def test_repeated_blocks(self):
        self.image = b'head' + b'\xff' * 8
        self.deploy()
        self.assertEqual(self.device, self.image)
        self.assertEqual(self.reused, [4])

    def test_resume(self):
        self.device[8:] = self.image[8:]
        self.deploy(True)
        self.assertEqual(self.writes, [0])


if __name__ == '__main__':
    unittest.main()
