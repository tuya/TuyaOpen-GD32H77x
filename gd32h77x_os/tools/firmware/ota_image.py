#!/usr/bin/env python3
"""Create one slot-targeted GD32H77X ping-pong OTA image."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import zlib

MAGIC = 0x484F5441
FORMAT_VERSION = 1
HEADER_SIZE = 256
SLOT_A = 0
SLOT_B = 1


def _align(value: int, alignment: int) -> int:
    return (value + alignment - 1) & ~(alignment - 1)


def _u32(value: int) -> bytes:
    return struct.pack("<I", value & 0xFFFFFFFF)


def slot_payloads(resolved_layout: Path, firmware_bin: Path, ecnvm_bin: Path,
                  slot: str):
    resolved = json.loads(resolved_layout.read_text(encoding="utf-8"))
    layout = resolved["layout"]
    slot_id = SLOT_A if slot.lower() == "a" else SLOT_B
    if slot_id == SLOT_A:
        cnvm_partition = layout["partitions"]["primary"]
        ecnvm_partition = layout["partitions"]["ecnvm_code"]
    else:
        cnvm_partition = layout["partitions"]["staging"]
        ecnvm_partition = layout["partitions"]["ecnvm_staging"]

    full = firmware_bin.read_bytes()
    boot_base = int(layout["flash_image"]["start_address"])
    cnvm_base = int(cnvm_partition["logical_base"])
    if cnvm_base < boot_base:
        raise ValueError("CNVM slot starts before firmware image")
    cnvm_offset_in_bin = cnvm_base - boot_base
    cnvm = full[cnvm_offset_in_bin:] if cnvm_offset_in_bin < len(full) else b""
    if not cnvm:
        raise ValueError("firmware BIN has no CNVM slot payload")
    if len(cnvm) > int(cnvm_partition["size_bytes"]):
        raise ValueError("CNVM slot payload exceeds partition")
    ecnvm = ecnvm_bin.read_bytes()
    if not ecnvm:
        raise ValueError("ECNVM payload is empty")
    if len(ecnvm) > int(ecnvm_partition["size_bytes"]):
        raise ValueError("ECNVM slot payload exceeds partition")
    return layout, slot_id, cnvm, ecnvm


def create(resolved_layout: Path, firmware_bin: Path, ecnvm_bin: Path,
           slot: str, output: Path, image_version: int = 0) -> dict:
    layout, slot_id, cnvm, ecnvm = slot_payloads(
        resolved_layout, firmware_bin, ecnvm_bin, slot)

    cnvm_offset = HEADER_SIZE
    ecnvm_offset = _align(cnvm_offset + len(cnvm), 32)
    total_size = ecnvm_offset + len(ecnvm)
    layout_id = layout["layout_id"].encode("ascii")
    if len(layout_id) >= 48:
        raise ValueError("layout_id must fit in 47 ASCII bytes")

    header = bytearray(HEADER_SIZE)
    struct.pack_into("<III", header, 0, MAGIC, FORMAT_VERSION, HEADER_SIZE)
    struct.pack_into("<I", header, 12, slot_id)
    struct.pack_into("<I", header, 16, image_version)
    struct.pack_into("<I", header, 20, cnvm_offset)
    struct.pack_into("<I", header, 24, len(cnvm))
    struct.pack_into("<I", header, 28, ecnvm_offset)
    struct.pack_into("<I", header, 32, len(ecnvm))
    struct.pack_into("<I", header, 36, zlib.crc32(cnvm) & 0xFFFFFFFF)
    struct.pack_into("<I", header, 40, zlib.crc32(ecnvm) & 0xFFFFFFFF)
    struct.pack_into("<I", header, 44, total_size)
    header[48:48 + len(layout_id)] = layout_id
    struct.pack_into("<I", header, HEADER_SIZE - 4,
                     zlib.crc32(header[:HEADER_SIZE - 4]) & 0xFFFFFFFF)

    payload = bytearray(total_size)
    payload[:HEADER_SIZE] = header
    payload[cnvm_offset:cnvm_offset + len(cnvm)] = cnvm
    payload[ecnvm_offset:ecnvm_offset + len(ecnvm)] = ecnvm
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(payload)
    return {
        "slot": slot.lower(),
        "targetSlot": slot_id,
        "layoutId": layout["layout_id"],
        "cnvmOffset": cnvm_offset,
        "cnvmSize": len(cnvm),
        "cnvmCrc32": "0x{:08x}".format(zlib.crc32(cnvm) & 0xFFFFFFFF),
        "ecnvmOffset": ecnvm_offset,
        "ecnvmSize": len(ecnvm),
        "ecnvmCrc32": "0x{:08x}".format(zlib.crc32(ecnvm) & 0xFFFFFFFF),
        "totalSize": total_size,
        "sha256": __import__("hashlib").sha256(payload).hexdigest(),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--resolved-layout", required=True, type=Path)
    parser.add_argument("--firmware-bin", required=True, type=Path)
    parser.add_argument("--ecnvm-bin", required=True, type=Path)
    parser.add_argument("--slot", required=True, choices=("a", "b"))
    parser.add_argument("--image-version", type=int, default=0)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--raw-cnvm-output", type=Path)
    parser.add_argument("--raw-ecnvm-output", type=Path)
    args = parser.parse_args()
    report = create(args.resolved_layout, args.firmware_bin, args.ecnvm_bin,
                    args.slot, args.output, args.image_version)
    if args.raw_cnvm_output or args.raw_ecnvm_output:
        _layout, _slot, cnvm, ecnvm = slot_payloads(
            args.resolved_layout, args.firmware_bin, args.ecnvm_bin, args.slot)
        if args.raw_cnvm_output:
            args.raw_cnvm_output.parent.mkdir(parents=True, exist_ok=True)
            args.raw_cnvm_output.write_bytes(cnvm)
        if args.raw_ecnvm_output:
            args.raw_ecnvm_output.parent.mkdir(parents=True, exist_ok=True)
            args.raw_ecnvm_output.write_bytes(ecnvm)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
