#!/usr/bin/env python3
"""Create and verify one portable GD32H77X ping-pong OTA union image."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib

MAGIC = 0x484F5441
SLOT_IMAGE_VERSION = 1
UNION_FORMAT_VERSION = 2
HEADER_SIZE = 256
SLOT_A = 0
SLOT_B = 1

PATCH_MAGIC = 0x50544F48
PATCH_VERSION = 1
PATCH_HEADER_SIZE = 64
PATCH_KIND_ECNVM_DELTA = 0
PATCH_KIND_CNVM_DELTA = 1
PATCH_KIND_EXPLICIT = 2
DEFAULT_MAX_PATCH_SIZE = 64 * 1024
DEFAULT_ECNVM_DELTA = 0x08580000 - 0x08200000
DEFAULT_CNVM_DELTA = 0x080E0000 - 0x08010000


def _align(value: int, alignment: int) -> int:
    return (value + alignment - 1) & ~(alignment - 1)


def _crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def _u32(data: bytes, offset: int) -> int:
    return struct.unpack_from("<I", data, offset)[0]


def _varint_encode(value: int) -> bytes:
    if value < 0:
        raise ValueError("varint cannot be negative")
    encoded = bytearray()
    while value >= 0x80:
        encoded.append((value & 0x7F) | 0x80)
        value >>= 7
    encoded.append(value)
    return bytes(encoded)


def _varint_decode(data: bytes, offset: int) -> tuple[int, int]:
    value = 0
    shift = 0
    for _ in range(5):
        if offset >= len(data):
            raise ValueError("truncated patch varint")
        byte = data[offset]
        offset += 1
        value |= (byte & 0x7F) << shift
        if value > 0xFFFFFFFF:
            raise ValueError("patch varint exceeds 32 bits")
        if (byte & 0x80) == 0:
            return value, offset
        shift += 7
    raise ValueError("patch varint is too long")


def _slot_header_valid(data: bytes, slot: int) -> None:
    if len(data) < HEADER_SIZE:
        raise ValueError("slot image is shorter than its header")
    if _u32(data, 0) != MAGIC or _u32(data, 4) != SLOT_IMAGE_VERSION:
        raise ValueError("slot image magic/version is invalid")
    if _u32(data, 8) != HEADER_SIZE or _u32(data, 12) != slot:
        raise ValueError("slot image target slot is invalid")
    if _crc32(data[:HEADER_SIZE - 4]) != _u32(data, HEADER_SIZE - 4):
        raise ValueError("slot image header CRC is invalid")
    if _u32(data, 44) != len(data):
        raise ValueError("slot image total size is invalid")


def _patch_header_base(base_size: int, target_size: int, record_count: int,
                       table_size: int, ecnvm_delta: int, cnvm_delta: int,
                       target: bytes) -> bytearray:
    header = bytearray(PATCH_HEADER_SIZE)
    struct.pack_into("<IIIIIIIII", header, 0, PATCH_MAGIC, PATCH_VERSION,
                     PATCH_HEADER_SIZE, record_count, table_size, base_size,
                     target_size, ecnvm_delta, cnvm_delta)
    struct.pack_into("<III", header, 36, _crc32(target),
                     _u32(target, 36), _u32(target, 40))
    struct.pack_into("<I", header, PATCH_HEADER_SIZE - 4,
                     _crc32(header[:PATCH_HEADER_SIZE - 4]))
    return header


def _patch_header_valid(table: bytes) -> None:
    if len(table) < PATCH_HEADER_SIZE:
        raise ValueError("patch table is shorter than its header")
    if (_u32(table, 0) != PATCH_MAGIC or
            _u32(table, 4) != PATCH_VERSION or
            _u32(table, 8) != PATCH_HEADER_SIZE):
        raise ValueError("patch table magic/version is invalid")
    record_count = _u32(table, 12)
    table_size = _u32(table, 16)
    if table_size != len(table):
        raise ValueError("patch table size is invalid")
    if _crc32(table[:PATCH_HEADER_SIZE - 4]) != _u32(
            table, PATCH_HEADER_SIZE - 4):
        raise ValueError("patch table header CRC is invalid")
    cursor = PATCH_HEADER_SIZE
    previous_offset = 0
    for index in range(record_count):
        gap_words, cursor = _varint_decode(table, cursor)
        if cursor >= len(table):
            raise ValueError("truncated patch record")
        kind = table[cursor]
        cursor += 1
        if index == 0:
            offset = gap_words * 4
        else:
            if gap_words == 0:
                raise ValueError("patch records must be strictly ordered")
            offset = previous_offset + gap_words * 4
        if kind == PATCH_KIND_EXPLICIT:
            if cursor + 4 > len(table):
                raise ValueError("truncated explicit patch value")
            cursor += 4
        elif kind not in (PATCH_KIND_ECNVM_DELTA, PATCH_KIND_CNVM_DELTA):
            raise ValueError(f"unknown patch kind {kind}")
        previous_offset = offset
    if cursor != len(table):
        raise ValueError("patch table has trailing data")


def apply_patch(base: bytes, table: bytes, chunk_size: int = 4096) -> bytes:
    """Apply a stream-oriented union patch and return the reconstructed image."""
    if chunk_size <= 0:
        raise ValueError("chunk size must be positive")
    _patch_header_valid(table)
    if _u32(table, 20) != len(base):
        raise ValueError("patch base size does not match input")
    target_size = _u32(table, 24)
    if target_size != len(base):
        raise ValueError("patch target size does not match padded input")
    ecnvm_delta = _u32(table, 28)
    cnvm_delta = _u32(table, 32)

    target = bytearray(base)
    cursor = PATCH_HEADER_SIZE
    count = _u32(table, 12)
    previous_offset = 0
    for index in range(count):
        gap_words, cursor = _varint_decode(table, cursor)
        offset = gap_words * 4 if index == 0 else previous_offset + gap_words * 4
        kind = table[cursor]
        cursor += 1
        if offset + 4 > len(target) or offset % 4:
            raise ValueError("patch offset is outside the target image")
        if kind == PATCH_KIND_EXPLICIT:
            value = _u32(table, cursor)
            cursor += 4
        else:
            value = _u32(target, offset)
            value = (value + (ecnvm_delta if kind == PATCH_KIND_ECNVM_DELTA
                              else cnvm_delta)) & 0xFFFFFFFF
        struct.pack_into("<I", target, offset, value)
        previous_offset = offset

    return bytes(target)


def create_union(base_path: Path, target_path: Path, output: Path,
                 image_version: int = 0,
                 max_patch_size: int = DEFAULT_MAX_PATCH_SIZE,
                 ecnvm_delta: int = DEFAULT_ECNVM_DELTA,
                 cnvm_delta: int = DEFAULT_CNVM_DELTA) -> dict:
    base = base_path.read_bytes()
    target = target_path.read_bytes()
    _slot_header_valid(base, SLOT_A)
    _slot_header_valid(target, SLOT_B)
    logical_base_size = len(base)
    logical_target_size = len(target)
    if logical_base_size != logical_target_size:
        raise ValueError("A/B slot images must have identical sizes")
    padded_size = _align(logical_base_size, 4)
    base += b"\xFF" * (padded_size - logical_base_size)
    target += b"\xFF" * (padded_size - logical_target_size)
    if max_patch_size <= 0 or max_patch_size > DEFAULT_MAX_PATCH_SIZE:
        raise ValueError("max patch size must be in (0, 65536]")

    base_layout = base[48:96].split(b"\0", 1)[0]
    target_layout = target[48:96].split(b"\0", 1)[0]
    if not base_layout or base_layout != target_layout:
        raise ValueError("A/B slot image layout ids differ")
    if _u32(base, 16) != _u32(target, 16):
        raise ValueError("A/B slot image versions differ")
    if image_version and _u32(target, 16) != image_version:
        raise ValueError("requested image version does not match slot image")

    if ecnvm_delta <= 0 or cnvm_delta <= 0:
        raise ValueError("relocation deltas must be positive")
    ecnvm_delta &= 0xFFFFFFFF
    cnvm_delta &= 0xFFFFFFFF

    records = bytearray()
    previous_offset = 0
    record_count = 0
    for offset in range(0, len(base), 4):
        base_word = _u32(base, offset)
        target_word = _u32(target, offset)
        if base_word == target_word:
            continue
        if ((base_word + ecnvm_delta) & 0xFFFFFFFF) == target_word:
            kind = PATCH_KIND_ECNVM_DELTA
            explicit = None
        elif ((base_word + cnvm_delta) & 0xFFFFFFFF) == target_word:
            kind = PATCH_KIND_CNVM_DELTA
            explicit = None
        else:
            kind = PATCH_KIND_EXPLICIT
            explicit = target_word
        gap_words = (offset - previous_offset) // 4 if record_count else offset // 4
        records.extend(_varint_encode(gap_words))
        records.append(kind)
        if explicit is not None:
            records.extend(struct.pack("<I", explicit))
        previous_offset = offset
        record_count += 1

    table_size = PATCH_HEADER_SIZE + len(records)
    if table_size > max_patch_size:
        raise ValueError(
            f"patch table {table_size} exceeds scratch limit {max_patch_size}")
    table = _patch_header_base(len(base), len(target), record_count, table_size,
                               ecnvm_delta, cnvm_delta, target) + records
    rebuilt = apply_patch(base, table)
    if rebuilt != target:
        for offset, (actual, expected) in enumerate(zip(rebuilt, target)):
            if actual != expected:
                raise ValueError(
                    f"A + patch != B at byte {offset}: "
                    f"0x{actual:02x} != 0x{expected:02x}")
        raise ValueError("A + patch != B (size mismatch)")

    patch_offset = HEADER_SIZE
    base_offset = _align(patch_offset + len(table), 32)
    total_size = base_offset + len(base)
    header = bytearray(HEADER_SIZE)
    struct.pack_into("<IIIIIIIIIIIII", header, 0,
                     MAGIC, UNION_FORMAT_VERSION, HEADER_SIZE,
                     SLOT_A, SLOT_B, image_version, patch_offset, len(table),
                     base_offset, len(base), _crc32(table), _crc32(base),
                     total_size)
    header[56:56 + len(base_layout)] = base_layout
    struct.pack_into("<I", header, HEADER_SIZE - 4,
                     _crc32(header[:HEADER_SIZE - 4]))
    union = header + table + b"\xFF" * (base_offset - patch_offset - len(table)) + base
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(union)
    return {
        "formatVersion": UNION_FORMAT_VERSION,
        "layoutId": base_layout.decode("ascii"),
        "imageVersion": image_version,
        "baseSlot": SLOT_A,
        "targetSlot": SLOT_B,
        "logicalBaseSize": logical_base_size,
        "logicalTargetSize": logical_target_size,
        "baseSize": len(base),
        "targetSize": len(target),
        "patchOffset": patch_offset,
        "patchSize": len(table),
        "patchRecordCount": record_count,
        "ecnvmDelta": f"0x{ecnvm_delta:08x}",
        "cnvmDelta": f"0x{cnvm_delta:08x}",
        "baseOffset": base_offset,
        "totalSize": len(union),
        "baseCrc32": f"0x{_crc32(base):08x}",
        "patchCrc32": f"0x{_crc32(table):08x}",
        "targetImageCrc32": f"0x{_crc32(target):08x}",
        "targetCnvmCrc32": f"0x{_u32(target, 36):08x}",
        "targetEcnvmCrc32": f"0x{_u32(target, 40):08x}",
        "sha256": hashlib.sha256(union).hexdigest(),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base-a", required=True, type=Path)
    parser.add_argument("--target-b", required=True, type=Path)
    parser.add_argument("--image-version", type=int, default=0)
    parser.add_argument("--max-patch-size", type=int,
                        default=DEFAULT_MAX_PATCH_SIZE)
    parser.add_argument("--ecnvm-delta", type=lambda value: int(value, 0),
                        default=DEFAULT_ECNVM_DELTA)
    parser.add_argument("--cnvm-delta", type=lambda value: int(value, 0),
                        default=DEFAULT_CNVM_DELTA)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    report = create_union(args.base_a, args.target_b, args.output,
                          args.image_version, args.max_patch_size,
                          args.ecnvm_delta, args.cnvm_delta)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + "\n",
                               encoding="utf-8")
    print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
