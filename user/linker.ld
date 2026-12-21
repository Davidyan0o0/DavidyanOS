OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(_start)
SECTIONS
{
    . = 0x00400000 + SIZEOF_HEADERS;
    .text : { *(.start) *(.text*) *(.rodata*) }
    . = ALIGN(4096);
    .data : { *(.data*) }
    .bss (NOLOAD) : { *(.bss*) *(COMMON) }
    ASSERT(. <= 0x007FB000, "User image overlaps guard or stack")
    /DISCARD/ : { *(.comment*) *(.eh_frame*) *(.note*) }
}
