"""Pack a directory as a raw LittleFS image for an external SPI NOR."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

TOOL = Path(__file__).resolve().parent / "littlefs_image"
# The three current SPI NOR profiles share the same geometry.
CAPACITY = 32 * 1024 * 1024


def build_tool(build):
    subprocess.run(["cmake", "-S", TOOL, "-B", build, "-G", "Ninja"],
                   stdout=subprocess.DEVNULL, check=True)
    subprocess.run(["cmake", "--build", build], stdout=subprocess.DEVNULL, check=True)
    return build / ("littlefs_image.exe" if os.name == "nt" else "littlefs_image")


def check_image(data):
    with tempfile.TemporaryDirectory() as tmp:
        build = Path(tmp)
        image = build / "volume.bin"
        image.write_bytes(data)
        subprocess.run([build_tool(build), "check", image], check=True, timeout=30)


def pack(source, dest):
    source = source.resolve(strict=True)
    dest = dest.absolute()
    if not source.is_dir() or not any(f.is_file() for f in source.rglob("*")):
        raise ValueError("Expected a non-empty asset directory")
    if dest.is_symlink() or dest.resolve().is_relative_to(source):
        raise ValueError("Output must be outside the asset tree and not a symlink")
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as folder:
        build = Path(folder)
        exe = build_tool(build)
        image = build / "volume.bin"
        subprocess.run([exe, "pack", source, image, str(CAPACITY)], check=True)
        subprocess.run([exe, "verify", source, image], check=True)
        digest = hashlib.sha256(image.read_bytes()).hexdigest()
        image.replace(dest)
        print(f"{dest}  SHA-256 {digest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    pack(args.input, args.output)
