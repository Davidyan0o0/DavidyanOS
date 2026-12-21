ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{

    . = 0x100000;
    _kernel_start = .;


    .text :
    {
        KEEP(*(.text.entry))
        *(.text*)
    } :text
    ASSERT(_start == 0x100000, "Loader must jump to the kernel entry")

    . = ALIGN(0x1000);


    .rodata :
    {
        *(.rodata*)
    } :rodata

    . = ALIGN(0x1000);


    .data :
    {
        _data_start = .;
        *(.data*)
    } :data


    .bss (NOLOAD) :
    {
        _bss_start = .;
        *(COMMON)
        *(.bss*)
        _bss_end = .;
    } :data


    . = ALIGN(0x1000);
    _kernel_end = .;
    _heap_end = _kernel_end + 64K;
    _stack_top = 0x90000;
    ASSERT(_heap_end <= 0x380000, "Reserve bootstrap memory for frame maps and page tables")

}
