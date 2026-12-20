/* XUOS x86_64 Legacy BIOS Stage 2 Bootloader (C32 freestanding, zero system headers).
 * Parses GPT -> finds GPT XUOS_ROOT (XuFS v3) -> reads /boot/BOOT.CFG ->
 * loads ELF32/ELF64 kernel at PA 0x01200000 -> passes Multiboot1 E820/cmdline/VBE ->
 * jumps to kernel entry in 32-bit Protected Mode (EAX=0x2BADB002, EBX=mbi).
 */

typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
typedef int int32_t;

extern int bios_int13_read(uint32_t lba_lo, uint32_t lba_hi, uint16_t count, uint16_t dst_seg, uint16_t dst_off);
extern uint16_t bios_vbe_call(uint16_t ax, uint16_t bx, uint16_t cx, uint16_t es_val, uint16_t di_val);
extern void bios_jump_multiboot(uint32_t entry, uint32_t magic, uint32_t mbi_addr);

extern uint32_t g_e820_bytes;
extern uint32_t g_mem_upper_kb;

#define DISK_BOUNCE_SEG   0x2000U
#define DISK_BOUNCE_PA    0x00020000U
#define MBI_PA            0x00010000U
#define CMDLINE_PA        0x00010200U
#define VBE_CTRL_SEG      0x1100U
#define VBE_CTRL_PA       0x00011000U
#define VBE_MODE_SEG      0x1120U
#define VBE_MODE_PA       0x00011200U
#define E820_MMAP_PA      0x00012000U
#define ELF_STAGE_PA      0x02000000U

#include "../../common/xufs_ro.h"

static inline void out8(uint16_t port, uint8_t val) {
    __asm__ __volatile__("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t in8(uint16_t port) {
    uint8_t val;
    __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static void com1_init(void) {
    out8(0x3F8 + 1, 0x00);
    out8(0x3F8 + 3, 0x80);
    out8(0x3F8 + 0, 0x01);
    out8(0x3F8 + 1, 0x00);
    out8(0x3F8 + 3, 0x03);
    out8(0x3F8 + 2, 0xC7);
    out8(0x3F8 + 4, 0x0B);
}

static void com1_putc(char ch) {
    if (ch == '\n') com1_putc('\r');
    while ((in8(0x3F8 + 5) & 0x20U) == 0U) { }
    out8(0x3F8, (uint8_t)ch);
}

static void com1_puts(const char *s) {
    while (*s) {
        com1_putc(*s++);
    }
}

static void com1_put_hex(uint32_t v) {
    static const char hex[] = "0123456789abcdef";
    com1_puts("0x");
    for (int i = 28; i >= 0; i -= 4) {
        com1_putc(hex[(v >> i) & 0xFU]);
    }
}

static void com1_put_dec(uint32_t v) {
    char tmp[16];
    int n = 0;
    if (v == 0U) {
        com1_putc('0');
        return;
    }
    while (v > 0U && n < 12) {
        tmp[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    while (n > 0) com1_putc(tmp[--n]);
}

static void mem_zero(void *dst, uint32_t n) {
    uint8_t *p = (uint8_t *)dst;
    for (uint32_t i = 0; i < n; i++) p[i] = 0;
}

static void mem_copy(void *dst, const void *src, uint32_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0; i < n; i++) d[i] = s[i];
}

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int read_sectors(uint32_t lba_lo, uint32_t lba_hi, uint32_t count, uint8_t *dst) {
    uint32_t done = 0;
    while (done < count) {
        uint32_t batch = count - done;
        if (batch > 32U) batch = 32U;
        uint32_t lo = lba_lo + done;
        uint32_t hi = lba_hi + (lo < lba_lo ? 1U : 0U);
        if (bios_int13_read(lo, hi, (uint16_t)batch, DISK_BOUNCE_SEG, 0) != 0) {
            return -1;
        }
        mem_copy(dst + done * 512U, (const void *)(uint32_t)DISK_BOUNCE_PA, batch * 512U);
        done += batch;
    }
    return 0;
}

static int bios_xufs_read(void *ctx, uint64_t abs_lba, uint32_t count, uint8_t *dst) {
    (void)ctx;
    return read_sectors((uint32_t)abs_lba, (uint32_t)(abs_lba >> 32), count, dst);
}

static int str_eq_prefix(const char *s, const char *p) {
    while (*p) {
        if (*s++ != *p++) return 0;
    }
    return 1;
}

static void copy_cstr(char *dst, const char *src, int cap) {
    int i = 0;
    while (i + 1 < cap && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static int has_token_ui(const char *s) {
    const char *p = s;
    char prev = ' ';
    while (*p) {
        if (prev == ' ' && p[0] == 'u' && p[1] == 'i' && (p[2] == 0 || p[2] == ' ')) {
            return 1;
        }
        prev = *p++;
    }
    return 0;
}

static void parse_boot_cfg(const uint8_t *buf, uint32_t len, char *out_kern, char *out_args) {
    uint32_t i = 0;
    while (i < len) {
        uint32_t start = i;
        while (i < len && buf[i] != '\n' && buf[i] != '\r') i++;
        uint32_t end = i;
        while (i < len && (buf[i] == '\n' || buf[i] == '\r')) i++;
        if (end <= start) continue;

        char line[160];
        uint32_t llen = end - start;
        if (llen > 159U) llen = 159U;
        for (uint32_t k = 0; k < llen; k++) line[k] = (char)buf[start + k];
        line[llen] = 0;

        if (str_eq_prefix(line, "kernel=")) {
            copy_cstr(out_kern, line + 7, 64);
        } else if (str_eq_prefix(line, "bootargs=")) {
            copy_cstr(out_args, line + 9, 128);
        }
    }
}

static int try_set_vbe_1280x800(uint32_t *out_addr, uint32_t *out_pitch, uint32_t *out_w, uint32_t *out_h) {
    uint8_t *ctrl = (uint8_t *)(uint32_t)VBE_CTRL_PA;
    mem_zero(ctrl, 512);
    ctrl[0] = 'V'; ctrl[1] = 'B'; ctrl[2] = 'E'; ctrl[3] = '2';
    if (bios_vbe_call(0x4F00U, 0, 0, VBE_CTRL_SEG, 0) != 0x004FU) return -1;
    if (ctrl[0] != 'V' || ctrl[1] != 'E' || ctrl[2] != 'S' || ctrl[3] != 'A') return -1;

    uint16_t m_off = rd_u16(ctrl + 14);
    uint16_t m_seg = rd_u16(ctrl + 16);
    const uint16_t *modes = (const uint16_t *)(((uint32_t)m_seg << 4) + (uint32_t)m_off);
    uint8_t *mi = (uint8_t *)(uint32_t)VBE_MODE_PA;

    for (int idx = 0; idx < 256; idx++) {
        uint16_t mode = modes[idx];
        if (mode == 0xFFFFU) break;
        mem_zero(mi, 256);
        if (bios_vbe_call(0x4F01U, 0, mode, VBE_MODE_SEG, 0) != 0x004FU) continue;
        uint16_t attr = rd_u16(mi + 0);
        uint16_t pitch = rd_u16(mi + 16);
        uint16_t w = rd_u16(mi + 18);
        uint16_t h = rd_u16(mi + 20);
        uint8_t bpp = mi[25];
        uint8_t mm = mi[27];
        uint32_t fb = rd_u32(mi + 40);
        if ((attr & 0x91U) == 0x91U && w == 1280U && h == 800U && bpp == 32U && (mm == 6U || mm == 4U) && fb != 0U) {
            if (bios_vbe_call(0x4F02U, (uint16_t)(mode | 0x4000U), 0, 0, 0) == 0x004FU) {
                *out_addr = fb;
                *out_pitch = (uint32_t)pitch;
                *out_w = (uint32_t)w;
                *out_h = (uint32_t)h;
                return 0;
            }
        }
    }
    return -1;
}

typedef struct __attribute__((packed)) {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
} Elf32Ehdr;

typedef struct __attribute__((packed)) {
    uint32_t p_type;
    uint32_t p_offset;
    uint32_t p_vaddr;
    uint32_t p_paddr;
    uint32_t p_filesz;
    uint32_t p_memsz;
    uint32_t p_flags;
    uint32_t p_align;
} Elf32Phdr;

typedef struct __attribute__((packed)) {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
} Elf64Ehdr;

typedef struct __attribute__((packed)) {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
} Elf64Phdr;

static uint32_t load_kernel_elf(const uint8_t *elf, uint32_t elf_sz) {
    if (elf_sz < 64U || elf[0] != 0x7F || elf[1] != 'E' || elf[2] != 'L' || elf[3] != 'F') {
        return 0U;
    }
    if (elf[4] == 1 && rd_u16(elf + 18) == 3U) {
        const Elf32Ehdr *eh = (const Elf32Ehdr *)elf;
        uint32_t esz = (uint32_t)eh->e_phentsize;
        if (eh->e_phnum == 0U || eh->e_phnum > 16U || esz < 32U || eh->e_phoff + (uint32_t)eh->e_phnum * esz > elf_sz) {
            return 0U;
        }
        for (uint16_t i = 0; i < eh->e_phnum; i++) {
            const Elf32Phdr *ph = (const Elf32Phdr *)(elf + eh->e_phoff + (uint32_t)i * esz);
            if (ph->p_type != 1U || ph->p_memsz == 0U) continue;
            if (ph->p_offset + ph->p_filesz > elf_sz || ph->p_filesz > ph->p_memsz) return 0U;
            uint32_t dst = ph->p_paddr ? ph->p_paddr : ph->p_vaddr;
            mem_copy((void *)dst, elf + ph->p_offset, ph->p_filesz);
            if (ph->p_memsz > ph->p_filesz) {
                mem_zero((void *)(dst + ph->p_filesz), ph->p_memsz - ph->p_filesz);
            }
        }
        return eh->e_entry;
    }
    if (elf[4] == 2 && rd_u16(elf + 18) == 62U) {
        const Elf64Ehdr *eh = (const Elf64Ehdr *)elf;
        uint32_t esz = (uint32_t)eh->e_phentsize;
        if (eh->e_phnum == 0U || eh->e_phnum > 16U || esz < 56U || eh->e_phoff + (uint32_t)eh->e_phnum * esz > elf_sz) {
            return 0U;
        }
        for (uint16_t i = 0; i < eh->e_phnum; i++) {
            const Elf64Phdr *ph = (const Elf64Phdr *)(elf + (uint32_t)eh->e_phoff + (uint32_t)i * esz);
            if (ph->p_type != 1U || ph->p_memsz == 0U) continue;
            if (ph->p_offset + ph->p_filesz > elf_sz || ph->p_filesz > ph->p_memsz) return 0U;
            uint32_t dst = (uint32_t)(ph->p_paddr ? ph->p_paddr : ph->p_vaddr);
            uint32_t fsz = (uint32_t)ph->p_filesz;
            uint32_t msz = (uint32_t)ph->p_memsz;
            mem_copy((void *)dst, elf + (uint32_t)ph->p_offset, fsz);
            if (msz > fsz) {
                mem_zero((void *)(dst + fsz), msz - fsz);
            }
        }
        return (uint32_t)eh->e_entry;
    }
    return 0U;
}

void stage2_main(void) {
    com1_init();
    com1_puts("[BIOS] XUOS Legacy BIOS GPT Stage2\n");

    uint64_t root_first = 0ULL, root_last = 0ULL;
    if (xufs_ro_gpt_find_root(bios_xufs_read, (void *)0, &root_first, &root_last) != 0) {
        com1_puts("[BIOS] FATAL: GPT XUOS_ROOT partition not found\n");
        return;
    }

    XuFsRoVol root_fs;
    if (xufs_ro_mount(&root_fs, bios_xufs_read, (void *)0, root_first) != 0) {
        com1_puts("[BIOS] FATAL: invalid XuFS v3 root\n");
        return;
    }
    com1_puts("[BIOS] Mounted XuFS v3 root lba=");
    com1_put_dec((uint32_t)root_first);
    com1_puts("\n");

    char kernel_path[64];
    char boot_args[128];
    copy_cstr(kernel_path, "/boot/OS.ELF", sizeof(kernel_path));
    copy_cstr(boot_args, "root=gpt", sizeof(boot_args));

    uint8_t cfg_buf[512];
    uint32_t cfg_sz = 0U;
    if (xufs_ro_read_file(&root_fs, "/boot/BOOT.CFG", cfg_buf, sizeof(cfg_buf), &cfg_sz) == 0 && cfg_sz > 0U) {
        parse_boot_cfg(cfg_buf, cfg_sz, kernel_path, boot_args);
        com1_puts("[BIOS] Loaded BOOT.CFG kernel=");
        com1_puts(kernel_path);
        com1_puts(" args=");
        com1_puts(boot_args);
        com1_puts("\n");
    }

    uint32_t elf_sz = 0U;
    if (xufs_ro_read_file(&root_fs, kernel_path, (uint8_t *)(uint32_t)ELF_STAGE_PA, 16U * 1024U * 1024U, &elf_sz) != 0) {
        com1_puts("[BIOS] FATAL: failed reading kernel ELF from XuFS\n");
        return;
    }

    uint32_t entry = load_kernel_elf((const uint8_t *)(uint32_t)ELF_STAGE_PA, elf_sz);
    if (entry == 0U) {
        com1_puts("[BIOS] FATAL: invalid kernel ELF\n");
        return;
    }

    uint8_t *mbi = (uint8_t *)(uint32_t)MBI_PA;
    mem_zero(mbi, 128U);
    char *cmd_dst = (char *)(uint32_t)CMDLINE_PA;
    copy_cstr(cmd_dst, boot_args, 256);

    uint32_t mb_flags = 0x00000005U; /* MEM_INFO | CMDLINE */
    if (g_e820_bytes > 0U) {
        mb_flags |= 0x00000040U;     /* MEM_MAP */
    }
    *(uint32_t *)(mbi + 4) = 640U;
    *(uint32_t *)(mbi + 8) = g_mem_upper_kb;
    *(uint32_t *)(mbi + 16) = (uint32_t)CMDLINE_PA;
    *(uint32_t *)(mbi + 44) = g_e820_bytes;
    *(uint32_t *)(mbi + 48) = (uint32_t)E820_MMAP_PA;

    if (has_token_ui(boot_args)) {
        uint32_t fb_addr = 0U, fb_pitch = 0U, fb_w = 0U, fb_h = 0U;
        if (try_set_vbe_1280x800(&fb_addr, &fb_pitch, &fb_w, &fb_h) == 0) {
            mb_flags |= 0x00001000U;
            *(uint64_t *)(mbi + 88) = (uint64_t)fb_addr;
            *(uint32_t *)(mbi + 96) = fb_pitch;
            *(uint32_t *)(mbi + 100) = fb_w;
            *(uint32_t *)(mbi + 104) = fb_h;
            mbi[108] = 32U;
            mbi[109] = 1U;
        }
    }
    *(uint32_t *)(mbi + 0) = mb_flags;

    com1_puts("[BIOS] Booting kernel entry=");
    com1_put_hex(entry);
    com1_puts(" mbi=");
    com1_put_hex(MBI_PA);
    com1_puts("\n");

    bios_jump_multiboot(entry, 0x2BADB002U, MBI_PA);
}
