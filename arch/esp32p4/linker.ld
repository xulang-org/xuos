ENTRY(_start)

/* ESP32-P4 rev 3.x with the ESP-IDF 64 KiB flash-page bootloader. The
 * application SRAM range starts after the 256 KiB L2 cache reservation. */
MEMORY {
    sram (rwx) : ORIGIN = 0x4ff40000, LENGTH = 0x6dfc0
    irom (rx)  : ORIGIN = 0x40000020, LENGTH = 0x300000 - 0x20
    drom (r)   : ORIGIN = 0x40300020, LENGTH = 0x200000 - 0x20
}

PHDRS {
    flash_text PT_LOAD FLAGS(5);
    flash_desc PT_LOAD FLAGS(4);
    ram_code PT_LOAD FLAGS(5);
    ram_data PT_LOAD FLAGS(6);
}

SECTIONS {
    .flash.appdesc : { KEEP(*(.rodata_desc)) } > drom :flash_desc
    .flash.rodata : {
        . = ALIGN(16);
        *(.rodata .rodata.* .srodata .srodata.* .dram1.lattice .dram1.lattice.*)
    } > drom :flash_desc
    .iram.boot : {
        KEEP(*(.iram.boot))
        *xuos_lattice_span_s.o(.iram1.text .iram1.text.*)
    } > sram :ram_code
    .flash.text : { *(.text .text.* .iram1.text .iram1.text.*) } > irom :flash_text
    .data : {
        . = ALIGN(16);
        __global_pointer$ = . + 0x800;
        *(.data .data.* .sdata .sdata.*)
    } > sram :ram_data
    .bss (NOLOAD) : {
        . = ALIGN(16);
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(16);
        __bss_end = .;
    } > sram :ram_data
    .boot_stack (NOLOAD) : {
        . = ALIGN(16);
        . += 40K;
        __cpu0_boot_stack_top = .;
        __stack_top = .;
        . = ALIGN(16);
        . += 4K;
        __cpu1_boot_stack_top = .;
        . = ALIGN(16);
        . += 8K;
        __isr_stack_top_cpu0 = .;
        . = ALIGN(16);
        . += 8K;
        __isr_stack_top_cpu1 = .;
    } > sram :ram_data
}

ASSERT(SIZEOF(.flash.appdesc) == 256, "ESP application descriptor must be 256 bytes")
