#!/usr/bin/env python3
"""Tests for slot-targeted GD32H77X OTA image creation."""

import importlib.util
import json
from pathlib import Path
import struct
import tempfile
import unittest
import zlib


PLATFORM = Path(__file__).resolve().parents[1]
SCRIPT = PLATFORM / "gd32h77x_os/tools/firmware/ota_image.py"
SPEC = importlib.util.spec_from_file_location("gd32h77x_ota_image", SCRIPT)
ota_image = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ota_image)


def _layout():
    return {
        "layout": {
            "layout_id": "gd32h77x_test_pingpong",
            "flash_image": {"start_address": 0x08000000},
            "partitions": {
                "primary": {"logical_base": 0x08010000, "size_bytes": 0x10000},
                "staging": {"logical_base": 0x080E0000, "size_bytes": 0x10000},
                "ecnvm_code": {"logical_base": 0x08200000, "size_bytes": 0x10000},
                "ecnvm_staging": {"logical_base": 0x08580000, "size_bytes": 0x10000},
            },
        }
    }


class OtaImageTests(unittest.TestCase):
    def test_a_and_b_packages_are_single_slot_and_crc_bound(self):
        cnvm = bytes(range(256)) * 8
        ecnvm = bytes(reversed(range(256))) * 8
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            layout = root / "resolved_layout.json"
            layout.write_text(json.dumps(_layout()), encoding="utf-8")
            ecnvm_path = root / "ecnvm.bin"
            ecnvm_path.write_bytes(ecnvm)
            for slot, base, target in (("a", 0x08010000, 0),
                                       ("b", 0x080E0000, 1)):
                firmware = root / f"firmware_{slot}.bin"
                firmware.write_bytes(b"\xFF" * (base - 0x08000000) + cnvm)
                output = root / f"ota_{slot}.bin"
                report = ota_image.create(layout, firmware, ecnvm_path, slot, output)
                data = output.read_bytes()
                header = struct.unpack_from("<III", data)
                self.assertEqual(header[0], ota_image.MAGIC)
                self.assertEqual(struct.unpack_from("<I", data, 12)[0], target)
                cnvm_offset, cnvm_size, ecnvm_offset, ecnvm_size = struct.unpack_from(
                    "<IIII", data, 20)
                self.assertEqual(cnvm_offset, 256)
                self.assertEqual(cnvm_size, len(cnvm))
                self.assertEqual(ecnvm_offset, ota_image._align(256 + len(cnvm), 32))
                self.assertEqual(ecnvm_size, len(ecnvm))
                self.assertEqual(data[cnvm_offset:cnvm_offset + cnvm_size], cnvm)
                self.assertEqual(data[ecnvm_offset:ecnvm_offset + ecnvm_size], ecnvm)
                self.assertEqual(report["sha256"],
                                 __import__("hashlib").sha256(data).hexdigest())
                self.assertEqual(struct.unpack_from("<I", data, 36)[0],
                                 zlib.crc32(cnvm) & 0xFFFFFFFF)
                self.assertEqual(struct.unpack_from("<I", data, 40)[0],
                                 zlib.crc32(ecnvm) & 0xFFFFFFFF)


if __name__ == "__main__":
    unittest.main()
