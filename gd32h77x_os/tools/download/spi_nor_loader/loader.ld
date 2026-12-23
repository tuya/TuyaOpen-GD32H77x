ENTRY(entry)
SECTIONS {
    . = 0x240a0000;
    .text : { *(.entry) *(.text*) *(.rodata*) }
}
