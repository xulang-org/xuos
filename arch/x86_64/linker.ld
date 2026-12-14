ENTRY(_boot32)

PHDRS
{
    text   PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data   PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0x01200000;

    .text : ALIGN(4096)
    {
        _text_start = .;
        KEEP(*(.multiboot))
        *(.text.boot)
        *(.text .text.*)
        . = ALIGN(4096);
        _text_end = .;
    } :text

    . = ALIGN(4096);
    .rodata : ALIGN(4096)
    {
        _rodata_start = .;
        *(.rodata.boot)
        *(.rodata .rodata.*)
        . = ALIGN(8);
        _extable_start = .;
        KEEP(*(.ex_table))
        _extable_end = .;
        . = ALIGN(4096);
        _rodata_end = .;
    } :rodata

    . = ALIGN(4096);
    .data : ALIGN(4096)
    {
        _data_start = .;
        *(.data.boot)
        *(.data .data.*)
    } :data

    .bss (NOLOAD) : ALIGN(4096)
    {
        _bss_start = .;
        *(.bss.boot)
        *(.bss .bss.*)
        *(COMMON)
    } :data

    . = ALIGN(4096);
    _kernel_end = .;
    ASSERT(_kernel_end <= 0x02000000, "Kernel image exceeds 14 MiB kernel window [0x01200000, 0x02000000)")

    /DISCARD/ :
    {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
