# Read-only SPI NOR probe

Build this standalone diagnostic for a board with SPI NOR enabled in its
platform configuration. The platform starts the driver before the application.
From the TuyaOpen root with the SDK environment active, select a compatible
board and build. For example:

```sh
cd platform/GD32H77X/tuyaos/tests/spi_nor_probe
tos.py config set BOARD_CHOICE_GD32H77X=y BOARD_CHOICE_GD32H77EI_DESK_BUDDY=y CHIP_CHOICE=GD32H77EIW ENABLE_WIRED=n ENABLE_WIFI=n ENABLE_BLUETOOTH=n
tos.py build
```

Each boot reads the entire chip in 4 KiB blocks without mounting, erasing or
programming the volume. Check the serial log or inspect `nor_probe` via SWD.
A complete scan requires `result == 0` and `checked == capacity > 0`.
The record includes the JEDEC ID and the first 16 bytes. A zero
`last_used_end` means all bytes read as 0xFF. Otherwise it is the end offset
of the last non-blank block. Blank space may still belong to a partition.
