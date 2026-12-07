#!/usr/bin/env python3
"""Generate the factory OTA metadata payload for a QIO baseline image."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import zlib

MAGIC = 0x5459414F
FORMAT_VERSION = 1
RECORD_SIZE = 128
SLOT_A = 0
SLOT_NONE = 0xFF
STATE_IDLE = 0


def _crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def _slot_payloads(layout: dict, firmware_bin: bytes, ecnvm: bytes):
    boot_base = int(layout["flash_image"]["start_address"])
    primary = layout["partitions"]["primary"]
    ecnvm_partition = layout["partitions"]["ecnvm_code"]
    primary_base = int(primary["logical_base"])
    if primary_base < boot_base:
        raise ValueError("primary partition starts before boot image")
    offset = primary_base - boot_base
    cnvm = firmware_bin[offset:] if offset < len(firmware_bin) else b""
    if not cnvm:
        raise ValueError("firmware image has no primary CNVM payload")
    if len(cnvm) > int(primary["size_bytes"]):
        raise ValueError("primary CNVM payload exceeds its partition")
    if not ecnvm:
        raise ValueError("ECNVM payload is empty")
    if len(ecnvm) > int(ecnvm_partition["size_bytes"]):
        raise ValueError("ECNVM payload exceeds ecnvm_code partition")
    return cnvm, ecnvm


def create_metadata(resolved_layout: Path, firmware_bin: Path, ecnvm_bin: Path,
                    output: Path, image_version: int = 0) -> dict:
    resolved = json.loads(Path(resolved_layout).read_text(encoding="utf-8"))
    layout = resolved["layout"]
    metadata_partition = layout["partitions"].get("metadata")
    if not isinstance(metadata_partition, dict):
        raise ValueError("resolved layout has no metadata partition")
    metadata_size = int(metadata_partition["size_bytes"])
    erase_bytes = int(metadata_partition["erase_bytes"])
    if metadata_size < RECORD_SIZE or erase_bytes <= 0 or metadata_size % erase_bytes:
        raise ValueError("metadata partition geometry is invalid")

    cnvm, ecnvm = _slot_payloads(
        layout, Path(firmware_bin).read_bytes(), Path(ecnvm_bin).read_bytes())
    record = bytearray(RECORD_SIZE)
    struct.pack_into(
        "<IIIBBBBI", record, 0,
        MAGIC, FORMAT_VERSION, 1, SLOT_A, SLOT_NONE, STATE_IDLE, 0,
        len(cnvm))
    struct.pack_into("<III", record, 20, len(ecnvm), _crc32(cnvm), _crc32(ecnvm))
    struct.pack_into("<I", record, 32, image_version & 0xFFFFFFFF)
    # reserved[22] remains zero; seal the final CRC over the first 124 bytes.
    struct.pack_into("<I", record, RECORD_SIZE - 4, _crc32(record[:RECORD_SIZE - 4]))

    payload = bytes(record) + b"\xFF" * (metadata_size - RECORD_SIZE)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(payload)
    return {
        "partition": "metadata",
        "role": "ota_metadata",
        "address": int(metadata_partition["logical_base"]),
        "size_bytes": metadata_size,
        "erase_bytes": erase_bytes,
        "sequence": 1,
        "active_slot": SLOT_A,
        "pending_slot": SLOT_NONE,
        "state": STATE_IDLE,
        "cnvm_size": len(cnvm),
        "ecnvm_size": len(ecnvm),
        "cnvm_crc32": _crc32(cnvm),
        "ecnvm_crc32": _crc32(ecnvm),
        "image_version": image_version & 0xFFFFFFFF,
        "sha256": __import__("hashlib").sha256(payload).hexdigest(),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--resolved-layout", required=True, type=Path)
    parser.add_argument("--firmware-bin", required=True, type=Path)
    parser.add_argument("--ecnvm-bin", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--image-version", type=int, default=0)
    args = parser.parse_args()
    result = create_metadata(args.resolved_layout, args.firmware_bin,
                             args.ecnvm_bin, args.output, args.image_version)
    print(json.dumps(result, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
