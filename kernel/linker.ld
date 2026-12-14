ENTRY(_start)

SECTIONS
{
    . = 0x100000;
    _kernel_start = .;
    .text : ALIGN(16) { *(.text._start) *(.text*) }
    .rodata : ALIGN(16) { *(.rodata*) }
    .data : ALIGN(16) { *(.data*) }
    . = ALIGN(16);
    __bss_start = .;
    .bss : ALIGN(16) { *(COMMON) *(.bss*) }
    . = ALIGN(4096);
    __bss_end = .;
    _kernel_end = .;
}
