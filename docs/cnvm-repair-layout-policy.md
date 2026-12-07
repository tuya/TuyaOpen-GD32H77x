# CNVM Repair Source and Layout Policy

## Purpose

GD32H77X devices may expose a CNVM hardware self-repair source in ECNVM.  A
layout is unsafe when a writable ECNVM partition overlaps that source, because
a cold boot can copy stale ECNVM data into CNVM before application code runs.

The platform must not select this policy by board name or chip name.  It is a
pure layout/config decision:

```text
no cnvm_repair_source field             -> no restriction
source configured, no partition overlap -> no restriction
source configured, partition overlap    -> repair must be disabled
```

## Layout Field

The chip or board layout override may declare:

```json
{
  "cnvm_repair_source": {
    "base": "0x08700000",
    "size": "0x00020000"
  }
}
```

Rules:

- `base` and `size` are positive, 4 KiB-aligned integers.
- The range must fit inside one ECNVM device.
- The resolver compares the range with every partition that has an ECNVM
  segment.
- If any partition overlaps, `cnvm_repair` must be `disabled`.
- The normalized layout records:

```json
{
  "cnvm_repair_source": {
    "base": 141557760,
    "size": 131072,
    "overlaps": ["ecnvm_staging"],
    "required_disabled": true
  }
}
```

## Generated Macros

The resolver emits:

```c
#define GD32H77X_LAYOUT_CNVM_REPAIR_DISABLED 1U
#define GD32H77X_LAYOUT_CNVM_REPAIR_REQUIRED_DISABLED 1U
#define GD32H77X_LAYOUT_CNVM_REPAIR_SOURCE_BASE UINT32_C(0x08700000)
#define GD32H77X_LAYOUT_CNVM_REPAIR_SOURCE_SIZE UINT32_C(0x00020000)
```

Platform code consumes only these macros.  It must not contain board-name or
chip-name conditionals.

## Platform Startup

`gd32h77x_option_bytes_ensure_safe()` is called before OTA and application
startup.

- If the layout does not require repair disabled, it returns `SAFE`.
- If EFT/MDF are already safe, it returns `SAFE`.
- Otherwise it writes `OBREPCTL_MDF = 0xFE10FF3A` through NVMC and verifies MDF.
- If the old `SYSRSTREPDIS=1` and `DIEEN=0`, it returns `RESET_REQUIRED`; the
  platform performs a system reset so EFT reloads safely.
- If the old system-reset path is unsafe, it returns `POWER_CYCLE_REQUIRED` and
  the platform halts instead of entering the application.

The application does not implement option-byte migration.

## Flash Tooling

### DFU

Standard DfuSe cannot write NVMC option bytes.  DFU therefore performs:

```text
erase cnvm_repair_source
verify source is 0xFF
program ECNVM code
program CNVM boot + primary
program metadata
external RESET or power-cycle
platform migrates option bytes and resets
application starts
```

The H77 ROM does not reliably reset the MCU after DfuSe leave.  A host USB
reset can leave the CPU in Lockup even though the boot table and option bytes
are valid.  Production must therefore provide an external RESET signal or a
controlled power cycle after DFU programming.  DFU auto-reset must remain
disabled by default.

The pre-erase is required even when the source range is inside the unused B
staging slot.  After platform migration, hardware repair is disabled and the B
slot can be used for OTA normally.

### SWD

SWD uses the same layout-derived source range.  It erases the range with the
ECNVM vendor algorithm, verifies all bytes are `0xFF`, then programs the normal
QIO payload.  Platform startup performs the option-byte migration after reset.

### UART

The current UART ROM ISP implementation programs CNVM and explicit OSPI NOR
payloads only.  It does not implement ECNVM code, ECNVM staging, or ECNVM
maintenance-range erase.  Therefore UART cannot flash a complete QIO image for
layouts that execute from ECNVM.  It must fail closed before opening the device
and direct production to SWD or DFU; it must not silently skip ECNVM or the
repair-source step.

## Production Requirement

Production must either:

1. fully erase CNVM and ECNVM before DFU, or
2. use the DFU/SWD repair-source pre-erase step described above.

The production check must read back `0x08700000..0x08720000` as all `0xFF`
before the first reset that runs platform code.

## Forbidden Patterns

```c
if (board == GD32H77EI_DESK_BUDDY) { ... }
if (chip == GD32H77EIW) { ... }
```

These are forbidden.  The only inputs are the layout field, partition overlap,
and generated macros.
