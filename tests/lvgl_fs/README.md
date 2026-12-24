# LVGL FS playback statistics over SWD

Build and flash the matching TuyaOpen `examples/graphics/lvgl_fs` firmware.
Run from the TuyaOpen root with pyOCD installed and `arm-none-eabi-nm` on PATH.

```sh
python platform/GD32H77X/tests/lvgl_fs/read_stats.py --probe "$probe" > /tmp/lvgl_fs.csv
```

Set `probe` to the SWD probe ID. Pass `--elf` to override the default firmware ELF.
The script attaches without resetting by default. Use `--reset` only to restart
playback and discard previous windows. Wait for at least one completed window.
Paths are read from the device catalog, so the host needs no copy of the GIFs.
The CSV lists recent completed windows. Timing is measured in millisecond ticks,
even for counters scaled to microseconds. The per-frame averages include only
decoded frames and the I/O wait counter covers prefetch waits only.
