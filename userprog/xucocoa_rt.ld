ENTRY(xucocoa_rt_entry_unused)

PHDRS
{
    rodata PT_LOAD FLAGS(4);
    text   PT_LOAD FLAGS(5);
    data   PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0x0000008001000000;

    .rodata : ALIGN(4096)
    {
        KEEP(*(.xucocoa_hdr))
        *(.rodata .rodata.*)
    } :rodata

    . = ALIGN(4096);
    .text : ALIGN(4096)
    {
        *(.text .text.*)
    } :text

    . = ALIGN(4096);
    .data : ALIGN(4096)
    {
        *(.data .data.*)
    } :data

    .bss (NOLOAD) : ALIGN(4096)
    {
        *(.bss .bss.*)
        *(COMMON)
    } :data

    /DISCARD/ :
    {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
