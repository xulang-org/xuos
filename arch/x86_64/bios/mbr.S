/* XUOS x86_64 Protective MBR Boot Sector (<= 440 bytes) for GPT disks.
 * Loads Stage 2 from GPT BIOS_BOOT partition (LBA 34..97, 32 KiB) to 0x0000:0x8000
 * via BIOS INT 13h Extended Read (AH=42h) and transfers control with DL = boot drive.
 */
.code16
.section .text
.globl _start
_start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7C00, %sp
    sti

    movb %dl, boot_drive
    movw $3, %cx

.Lretry:
    pushw %cx
    movb $0x42, %ah
    movb boot_drive, %dl
    movw $dap, %si
    int  $0x13
    popw %cx
    jnc  .Lok
    xorw %ax, %ax
    movb boot_drive, %dl
    int  $0x13
    loop .Lretry

    movw $err_msg, %si
.Lerr_loop:
    lodsb
    testb %al, %al
    jz   .Lhalt
    movb $0x0E, %ah
    xorw %bx, %bx
    int  $0x10
    jmp  .Lerr_loop

.Lhalt:
    cli
    hlt
    jmp  .Lhalt

.Lok:
    movb boot_drive, %dl
    ljmp $0x0000, $0x8000

boot_drive:
    .byte 0x80

.align 4
dap:
    .byte 16
    .byte 0
    .word 48
    .word 0x8000
    .word 0x0000
    .long 34
    .long 0

err_msg:
    .asciz "XUOS MBR ERR\r\n"
