"""Extract a WUI1 package or a full Desk Buddy backup and build LittleFS."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile

TOOL = Path(__file__).resolve().parent / 'littlefs_image'
SIZE = 32 * 1024 * 1024
HEADER = struct.Struct('<4sII')
ITEM = struct.Struct('<24sIIHH')


def parse(data):
    magic, count, end = HEADER.unpack_from(data)
    pos = HEADER.size + count * ITEM.size
    if (magic != b'WUI1' or not count or not pos < end <= len(data) <= SIZE
            or len(data) not in (SIZE, end) or data[end:].strip(b'\xff')):
        raise ValueError('Invalid WUI1 header or unrecognized trailing data')
    seen = set()
    entries = []
    for i in range(count):
        raw, off, length, w, h = ITEM.unpack_from(data, HEADER.size + i * ITEM.size)
        name = raw.rstrip(b'\0').decode('ascii')
        if (not re.fullmatch(r'[A-Za-z0-9_-]+\.(gif|bin)', name) or name.lower() in seen
                or off != (pos + 3) & ~3 or not length or off + length > end):
            raise ValueError(f'Invalid WUI1 item {i}: {name!r}')
        seen.add(name.lower())
        pos = off + length
        blob = data[off:pos]
        folder = 'images'
        if name.endswith('.gif'):
            folder = 'animations'
            if (blob[:6] not in (b'GIF87a', b'GIF89a') or blob[-1:] != b';'
                    or blob[6:10] != struct.pack('<HH', w, h)):
                raise ValueError(f'Invalid GIF {name}')
        entries.append(dict(path=f'{folder}/{name}', offset=off, size=length, width=w,
                            height=h, sha256=sha256(blob).hexdigest()))
    if pos != end:
        raise ValueError('Incorrect WUI1 end offset')
    return entries


def pack(source, out):
    data = source.read_bytes()
    entries = parse(data)
    out.mkdir(parents=True, exist_ok=False)
    files = out / 'files'
    for item in entries:
        dest = files / item['path']
        dest.parent.mkdir(parents=True, exist_ok=True)
        off = item['offset']
        dest.write_bytes(data[off:off + item['size']])
    image = out / 'assets.lfs'
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(['cmake', '-S', TOOL, '-B', tmp], check=True)
        subprocess.run(['cmake', '--build', tmp], check=True)
        exe = Path(tmp) / 'littlefs_image'
        subprocess.run([exe, 'pack', files, image, str(SIZE)], check=True)
        subprocess.run([exe, 'verify', files, image], check=True)
    manifest = dict(source=sha256(data).hexdigest(), image=sha256(image.read_bytes()).hexdigest(),
                    files=entries)
    (out / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(len(entries), 'resources, SHA-256', manifest['image'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    pack(args.source, args.output)
