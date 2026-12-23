"""Host tests for the WUI1 reader. No hardware or pyOCD needed."""
import unittest

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gd32h77x_os.tools.firmware.import_wui1 import HEADER, ITEM, parse


def package(name=b'home.gif', offset=48, payload=b'GIF89a\x01\0\x02\0;'):
    return (HEADER.pack(b'WUI1', 1, 48 + len(payload))
            + ITEM.pack(name, offset, len(payload), 1, 2) + payload)


class AssetsTest(unittest.TestCase):
    def test_paths(self):
        self.assertEqual(parse(package())[0]['path'], 'animations/home.gif')
        self.assertEqual(parse(package(b'null_photo.bin'))[0]['path'], 'images/null_photo.bin')

    def test_malformed(self):
        for data in [package(b'../bad.gif'), package(b'a/b.gif'), package(offset=47),
                     package(offset=49), package()[:-1], package(payload=b'bad'),
                     package().replace(b'WUI1', b'WUI2'), package() + b'x']:
            with self.subTest(data=data), self.assertRaises(ValueError):
                parse(data)

    def test_duplicate(self):
        data = (HEADER.pack(b'WUI1', 2, 92)
                + ITEM.pack(b'a.bin', 84, 4, 1, 2)
                + ITEM.pack(b'A.bin', 88, 4, 1, 2) + bytes(8))
        with self.assertRaises(ValueError):
            parse(data)


if __name__ == '__main__':
    unittest.main()
