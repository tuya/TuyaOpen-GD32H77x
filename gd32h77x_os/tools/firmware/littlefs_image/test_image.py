"""Host-only round trip and rejection tests. Pass the path to littlefs_image."""
from pathlib import Path
import subprocess
import sys
import tempfile

exe = str(Path(sys.argv[1]).resolve())


def run(*args, expect=True):
    proc = subprocess.run([exe, *args], capture_output=True, text=True)
    assert (proc.returncode == 0) if expect else (proc.returncode == 1), (args, proc.stderr)


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp) / "assets"
    output = Path(tmp) / "assets.lfs"
    (root / "empty").mkdir(parents=True)
    (root / "images").mkdir()
    (root / "zero").touch()
    data = root / "images" / "test.bin"
    data.write_bytes(bytes(range(256)) * 128)
    run("pack", root, root / "nested.bin", expect=False)
    run("pack", root, output, "8192", expect=False)
    run("pack", root, output, "8193", expect=False)
    assert not output.exists()
    run("pack", root, output, "1048576")
    assert output.stat().st_size == 1048576
    run("verify", root, output)
    run("check", output)
    invalid = Path(tmp) / "invalid.bin"
    invalid.write_bytes(bytes(1048576))
    run("check", invalid, expect=False)
    run("pack", root, output, expect=False)
    data.write_bytes(b"changed")
    run("verify", root, output, expect=False)
    data.unlink()
    run("verify", root, output, expect=False)
    print("LittleFS image tests passed")
