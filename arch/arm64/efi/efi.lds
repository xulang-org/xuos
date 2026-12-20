OUTPUT_FORMAT("elf64-littleaarch64")
OUTPUT_ARCH(aarch64)
ENTRY(_efi_start)

SECTIONS
{
    . = 0x0;
    _image_base = .;

    .pehdr : {
        /* DOS Header (64 bytes): "MZ" + e_lfanew=0x40 */
        SHORT(0x5A4D)
        LONG(0) LONG(0) LONG(0) LONG(0) LONG(0) LONG(0) LONG(0)
        LONG(0) LONG(0) LONG(0) LONG(0) LONG(0) LONG(0) LONG(0) SHORT(0)
        LONG(0x40)

        /* PE\0\0 + COFF File Header (24 bytes) */
        LONG(0x00004550)
        SHORT(0xAA64)                           /* IMAGE_FILE_MACHINE_ARM64 */
        SHORT(3)                                /* NumberOfSections */
        LONG(0) LONG(0) LONG(0)
        SHORT(0xF0)                             /* SizeOfOptionalHeader */
        SHORT(0x0206)                           /* Characteristics */

        /* PE32+ Optional Header (240 bytes = 0xF0) */
        SHORT(0x020B)                           /* PE32+ */
        BYTE(2) BYTE(0)
        LONG(_text_end - _text_start)
        LONG(_image_end - _reloc_start)
        LONG(0)
        LONG(_efi_start - _image_base)
        LONG(_text_start - _image_base)
        QUAD(0)
        LONG(0x1000) LONG(0x1000)
        SHORT(0) SHORT(0) SHORT(0) SHORT(0) SHORT(0) SHORT(0)
        LONG(0)
        LONG(_image_end - _image_base)
        LONG(0x1000)
        LONG(0)
        SHORT(10)                               /* Subsystem: EFI Application */
        SHORT(0)
        QUAD(0) QUAD(0) QUAD(0) QUAD(0)
        LONG(0)
        LONG(16)

        /* Data Directories 0..15 (dir 5 = Base Relocation Table) */
        QUAD(0) QUAD(0) QUAD(0) QUAD(0) QUAD(0)
        LONG(_reloc_start - _image_base) LONG(8)
        QUAD(0) QUAD(0) QUAD(0) QUAD(0) QUAD(0) QUAD(0) QUAD(0) QUAD(0) QUAD(0) QUAD(0)

        /* Section 1: .text */
        LONG(0x7865742E) LONG(0x00000074)
        LONG(_text_end - _text_start)
        LONG(_text_start - _image_base)
        LONG(_text_end - _text_start)
        LONG(_text_start - _image_base)
        LONG(0) LONG(0) SHORT(0) SHORT(0)
        LONG(0x60000020)

        /* Section 2: .reloc */
        LONG(0x6C65722E) LONG(0x0000636F)
        LONG(_reloc_end - _reloc_start)
        LONG(_reloc_start - _image_base)
        LONG(_reloc_end - _reloc_start)
        LONG(_reloc_start - _image_base)
        LONG(0) LONG(0) SHORT(0) SHORT(0)
        LONG(0x42000040)

        /* Section 3: .data */
        LONG(0x7461642E) LONG(0x00000061)
        LONG(_image_end - _data_start)
        LONG(_data_start - _image_base)
        LONG(_image_end - _data_start)
        LONG(_data_start - _image_base)
        LONG(0) LONG(0) SHORT(0) SHORT(0)
        LONG(0xC0000040)

        . = ALIGN(0x1000);
    } =0

    _text_start = .;
    .text : {
        KEEP(*(.text.entry))
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(0x1000);
    }
    _text_end = .;

    _reloc_start = .;
    .reloc : {
        KEEP(*(.reloc))
        . = ALIGN(0x1000);
    } =0
    _reloc_end = .;

    _data_start = .;
    .data : {
        *(.data.rel.ro .data.rel.ro.*)
        *(.data .data.*)
        *(.got .got.plt)
        . = ALIGN(8);
        __rela_start = .;
        KEEP(*(.rela.dyn))
        KEEP(*(.rela.data*))
        KEEP(*(.rela.got*))
        __rela_end = .;
        . = ALIGN(16);
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(16);
        __bss_end = .;
        . = ALIGN(0x1000);
    } =0
    _image_end = .;

    /DISCARD/ : {
        *(.rela*)
        *(.dynamic)
        *(.dynsym)
        *(.dynstr)
        *(.hash)
        *(.gnu.hash)
        *(.interp)
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
