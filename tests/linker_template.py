"""Render the shared GD32H77X linker template for host-side build tests."""

from __future__ import annotations

from pathlib import Path


PLATFORM = Path(__file__).resolve().parents[1]
TEMPLATE = PLATFORM / "gd32h77x_os/components/startup/gd32h77x_linker.ld.in"


def render(layout: dict, output: Path,
           ecnvm_enabled: bool | None = None) -> Path:
    if ecnvm_enabled is None:
        ecnvm_enabled = "ecnvm_code" in layout["layout"]["partitions"]
    text = TEMPLATE.read_text(encoding="utf-8")
    if ecnvm_enabled:
        cnvm_text = ""
        ecnvm_sections = (
            ".ecnvm_text : { *(.text*) *(.rodata*) } > ECNVM\n"
            "    ASSERT(SIZEOF(.ecnvm_text) > 0, "
            '"ECNVM linker region declared but ECNVM text is empty")')
    else:
        cnvm_text = "*(.text*) *(.rodata*)"
        ecnvm_sections = ""
    flash_image = layout.get("layout", {}).get("flash_image", {})
    direct_vector = flash_image.get("vector_partition") == "boot"
    single_image = bool(flash_image.get("single_image", False))
    if direct_vector:
        app_flash_memory = "" if single_image else (
            "MEMORY { APP_FLASH (rx) : ORIGIN = ORIGIN(BOOT), "
            "LENGTH = LENGTH(BOOT) + LENGTH(CNVM) }")
        app_flash_region = "APP_FLASH"
        boot_table = "/DISCARD/ : { *(.boot_table) }"
        boot_table_assert = ""
        bootloader = "/DISCARD/ : { *(.bootloader.text) *(.bootloader.rodata) }"
    else:
        app_flash_memory = ""
        app_flash_region = "CNVM"
        boot_table = ".boot_table : { KEEP(*(.boot_table)) } > BOOT"
        bootloader = ".bootloader : { KEEP(*(.bootloader.text)) KEEP(*(.bootloader.rodata)) } > BOOT"
        boot_table_assert = (
            'ASSERT(SIZEOF(.boot_table) == 8, '
            '"boot table must contain SP and reset entry")')
    text = text.replace("@GD32H77X_LINKER_MEMORY_INCLUDE@", "gd32h77x_memory.ldinc")
    text = text.replace("@APP_FLASH_MEMORY@", app_flash_memory)
    text = text.replace("@APP_FLASH_REGION@", app_flash_region)
    text = text.replace("@BOOTLOADER_SECTION@", bootloader)
    text = text.replace("@BOOT_TABLE_SECTION@", boot_table)
    text = text.replace("@BOOT_TABLE_ASSERT@", boot_table_assert)
    text = text.replace("@CNVM_TEXT_INPUTS@", cnvm_text)
    text = text.replace("@ECNVM_OUTPUT_SECTIONS@", ecnvm_sections)
    output.write_text(text, encoding="utf-8")
    return output
