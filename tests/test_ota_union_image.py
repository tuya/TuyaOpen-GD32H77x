#!/usr/bin/env python3
"""Tests for the single-file A-base/B-target union OTA format."""

import importlib.util
import json
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

PLATFORM = Path(__file__).resolve().parents[1]
SCRIPT = PLATFORM / "gd32h77x_os/tools/firmware/ota_union_image.py"
SPEC = importlib.util.spec_from_file_location("gd32h77x_ota_union_image", SCRIPT)
union_image = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(union_image)

HEADER_SIZE = 256
ECNVM_DELTA = 0x00380000
CNVM_DELTA = 0x000D0000


def _align(value, alignment):
    return (value + alignment - 1) & ~(alignment - 1)


def _slot_image(slot, cnvm, ecnvm, version=2):
    cnvm_offset = HEADER_SIZE
    ecnvm_offset = _align(cnvm_offset + len(cnvm), 32)
    total_size = ecnvm_offset + len(ecnvm)
    data = bytearray(total_size)
    struct.pack_into("<III", data, 0, union_image.MAGIC,
                     union_image.SLOT_IMAGE_VERSION, HEADER_SIZE)
    struct.pack_into("<I", data, 12, slot)
    struct.pack_into("<I", data, 16, version)
    struct.pack_into("<I", data, 20, cnvm_offset)
    struct.pack_into("<I", data, 24, len(cnvm))
    struct.pack_into("<I", data, 28, ecnvm_offset)
    struct.pack_into("<I", data, 32, len(ecnvm))
    struct.pack_into("<I", data, 36, zlib.crc32(cnvm) & 0xFFFFFFFF)
    struct.pack_into("<I", data, 40, zlib.crc32(ecnvm) & 0xFFFFFFFF)
    struct.pack_into("<I", data, 44, total_size)
    data[48:48 + len(b"gd32h77x_test_pingpong")] = b"gd32h77x_test_pingpong"
    struct.pack_into("<I", data, HEADER_SIZE - 4,
                     zlib.crc32(data[:HEADER_SIZE - 4]) & 0xFFFFFFFF)
    data[cnvm_offset:cnvm_offset + len(cnvm)] = cnvm
    data[ecnvm_offset:ecnvm_offset + len(ecnvm)] = ecnvm
    return bytes(data)


class OtaUnionImageTests(unittest.TestCase):
    def test_union_reconstructs_target_exactly(self):
        cnvm = bytearray(bytes(range(256)) * 24)
        ecnvm = bytearray(bytes(reversed(range(256))) * 48)
        struct.pack_into("<I", cnvm, 4, 0x08011234)
        struct.pack_into("<I", ecnvm, 8, 0x08205678)
        struct.pack_into("<I", ecnvm, 4092, 0x0820ABCD)
        struct.pack_into("<I", ecnvm, len(ecnvm) - 4, 0x08201234)
        base = bytearray(_slot_image(union_image.SLOT_A, cnvm, ecnvm))

        struct.pack_into("<I", cnvm, 4, 0x08011234 + CNVM_DELTA)
        struct.pack_into("<I", ecnvm, 8, 0x08205678 + ECNVM_DELTA)
        struct.pack_into("<I", ecnvm, 4092, 0x0820ABCD + ECNVM_DELTA)
        struct.pack_into("<I", ecnvm, len(ecnvm) - 4, 0x08201234 + ECNVM_DELTA)
        cnvm[64:68] = b"EXPL"
        target = _slot_image(union_image.SLOT_B, cnvm, ecnvm)

        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base_path = root / "a.bin"
            target_path = root / "b.bin"
            output = root / "ug.bin"
            report_path = root / "report.json"
            base_path.write_bytes(base)
            target_path.write_bytes(target)
            report = union_image.create_union(base_path, target_path, output)
            report_path.write_text(json.dumps(report), encoding="utf-8")
            union = output.read_bytes()
            self.assertEqual(report["formatVersion"], 2)
            self.assertEqual(struct.unpack_from("<I", union, 4)[0], 2)
            patch_size = struct.unpack_from("<I", union, 28)[0]
            base_offset = struct.unpack_from("<I", union, 32)[0]
            table = union[HEADER_SIZE:HEADER_SIZE + patch_size]
            self.assertEqual(union_image.apply_patch(base, table), target)
            self.assertEqual(union[base_offset:], base)
            self.assertLessEqual(patch_size, 64 * 1024)
            self.assertGreaterEqual(report["patchRecordCount"], 8)
            self.assertEqual(report["sha256"],
                             __import__("hashlib").sha256(union).hexdigest())

    def test_non_word_sized_image_is_padded_without_losing_tail(self):
        cnvm = bytearray(b"\x11" * 4876)
        ecnvm = bytearray(b"\x22" * 85406)
        base = _slot_image(union_image.SLOT_A, cnvm, ecnvm)
        self.assertEqual(len(base) % 4, 2)
        target = _slot_image(union_image.SLOT_B, cnvm, ecnvm)
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base_path = root / "a.bin"
            target_path = root / "b.bin"
            output = root / "ug.bin"
            base_path.write_bytes(base)
            target_path.write_bytes(target)
            report = union_image.create_union(base_path, target_path, output)
            union = output.read_bytes()
            patch_size = struct.unpack_from("<I", union, 28)[0]
            base_offset = struct.unpack_from("<I", union, 32)[0]
            table = union[HEADER_SIZE:HEADER_SIZE + patch_size]
            padded_target = target + b"\xFF" * (report["targetSize"] - len(target))
            self.assertEqual(union_image.apply_patch(union[base_offset:], table),
                             padded_target)
            self.assertEqual(report["logicalTargetSize"], len(target))
            self.assertEqual(report["targetSize"] % 4, 0)

    def test_patch_limit_is_enforced(self):
        cnvm = bytearray(32 * 1024)
        ecnvm = bytearray(64 * 1024)
        base = _slot_image(union_image.SLOT_A, cnvm, ecnvm)
        target_payload = bytearray(ecnvm)
        for offset in range(0, len(target_payload), 8):
            struct.pack_into("<I", target_payload, offset, offset ^ 0xA5A5A5A5)
        target = _slot_image(union_image.SLOT_B, cnvm, target_payload)
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base_path = root / "a.bin"
            target_path = root / "b.bin"
            base_path.write_bytes(base)
            target_path.write_bytes(target)
            with self.assertRaisesRegex(ValueError, "exceeds scratch limit"):
                union_image.create_union(
                    base_path, target_path, root / "ug.bin",
                    max_patch_size=4096)

    def test_patch_at_start_and_end_round_trip(self):
        cnvm = bytearray(b"\x11" * 256)
        ecnvm = bytearray(b"\x22" * 256)
        base = _slot_image(union_image.SLOT_A, cnvm, ecnvm)
        target_data = bytearray(base)
        struct.pack_into("<I", target_data, 0,
                         struct.unpack_from("<I", base, 0)[0] ^ 0x01020304)
        struct.pack_into("<I", target_data, len(base) - 4,
                         struct.unpack_from("<I", base, len(base) - 4)[0] ^ 0xAABBCCDD)
        # Rebuild a valid target header around the deliberate header change.
        target_data[:HEADER_SIZE] = bytearray(HEADER_SIZE)
        struct.pack_into("<III", target_data, 0, union_image.MAGIC,
                         union_image.SLOT_IMAGE_VERSION, HEADER_SIZE)
        struct.pack_into("<I", target_data, 12, union_image.SLOT_B)
        struct.pack_into("<I", target_data, 24, len(cnvm))
        struct.pack_into("<I", target_data, 32, len(ecnvm))
        struct.pack_into("<I", target_data, 28, HEADER_SIZE + len(cnvm))
        struct.pack_into("<I", target_data, 36, zlib.crc32(cnvm) & 0xFFFFFFFF)
        struct.pack_into("<I", target_data, 40, zlib.crc32(bytes(target_data[-256:])) & 0xFFFFFFFF)
        struct.pack_into("<I", target_data, 44, len(target_data))
        layout = b"gd32h77x_test_pingpong"
        target_data[48:48 + len(layout)] = layout
        struct.pack_into("<I", target_data, HEADER_SIZE - 4,
                         zlib.crc32(target_data[:HEADER_SIZE - 4]) & 0xFFFFFFFF)

        # Build a standalone table whose first record is at offset zero and
        # whose last record touches the final word.
        records = bytearray()
        records += union_image._varint_encode(0) + bytes(
            [union_image.PATCH_KIND_EXPLICIT]) + struct.pack("<I", 0x01020304)
        last_offset = len(base) - 4
        gap_words = (last_offset - 0) // 4
        records += union_image._varint_encode(gap_words) + bytes(
            [union_image.PATCH_KIND_EXPLICIT]) + struct.pack(
                "<I", struct.unpack_from("<I", base, last_offset)[0] ^ 0xAABBCCDD)
        table_size = union_image.PATCH_HEADER_SIZE + len(records)
        table = union_image._patch_header_base(
            len(base), len(target_data), 2, table_size, ECNVM_DELTA,
            CNVM_DELTA, bytes(target_data)) + records
        rebuilt = union_image.apply_patch(base, table)
        self.assertEqual(struct.unpack_from("<I", rebuilt, 0)[0], 0x01020304)
        self.assertEqual(rebuilt[-4:], target_data[-4:])


if __name__ == "__main__":
    unittest.main()
