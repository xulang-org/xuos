/* Freestanding Read-Only XuFS v3 + GPT XUOS_ROOT Reader (Zero system headers, zero 64-bit div).
 * Expects <stdint.h>-style uint8_t, uint16_t, uint32_t, uint64_t to be defined by the includer.
 */
#ifndef XUOS_ARCH_COMMON_XUFS_RO_H
#define XUOS_ARCH_COMMON_XUFS_RO_H

#define XUFS_RO_MAGIC      0x5346555830303330ULL /* "XUFS0030" LE */
#define XUFS_RO_VER        3U
#define XUFS_RO_SUPER_A    3U
#define XUFS_RO_SUPER_B    4U

typedef int (*XuFsRoReadFn)(void *ctx, uint64_t abs_lba, uint32_t count, uint8_t *dst);

typedef struct {
    XuFsRoReadFn read_fn;
    void *ctx;
    uint64_t part_lba;
    uint32_t total_sectors;
    uint32_t inode_start;
    uint32_t inode_sectors;
    uint32_t data_start;
    uint32_t file_count;
} XuFsRoVol;

static inline uint16_t xufs_ro_u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t xufs_ro_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t xufs_ro_u64(const uint8_t *p) {
    return (uint64_t)xufs_ro_u32(p) | ((uint64_t)xufs_ro_u32(p + 4) << 32);
}

static inline void xufs_ro_copy(uint8_t *dst, const uint8_t *src, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) dst[i] = src[i];
}

static inline void xufs_ro_zero(uint8_t *dst, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) dst[i] = 0;
}

static inline uint32_t xufs_ro_crc32c(const uint8_t *buf, uint32_t len) {
    static const uint32_t nib[16] = {
        0x00000000U, 0x105EC76FU, 0x20BD8EDEU, 0x30E349B1U,
        0x417B1DBCU, 0x5125DAD3U, 0x61C69362U, 0x7198540DU,
        0x82F63B78U, 0x92A8FC17U, 0xA24BB5A6U, 0xB21572C9U,
        0xC38D26C4U, 0xD3D3E1ABU, 0xE330A81AU, 0xF36E6F75U
    };
    if (len == 0U) return 0U;
    uint32_t crc = 0xFFFFFFFFU;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t b = buf[i];
        crc = (crc >> 4) ^ nib[(crc ^ (b & 0x0FU)) & 0x0FU];
        crc = (crc >> 4) ^ nib[(crc ^ ((b >> 4) & 0x0FU)) & 0x0FU];
    }
    return crc ^ 0xFFFFFFFFU;
}

/* XUOS_ROOT_GUID: 58554F53-524F-4F54-5041-525458554653 */
static inline int xufs_ro_is_root_guid(const uint8_t g[16]) {
    return xufs_ro_u32(g) == 0x58554F53U &&
           xufs_ro_u16(g + 4) == 0x524FU &&
           xufs_ro_u16(g + 6) == 0x4F54U &&
           g[8] == 0x50U && g[9] == 0x41U && g[10] == 0x52U && g[11] == 0x54U &&
           g[12] == 0x58U && g[13] == 0x55U && g[14] == 0x46U && g[15] == 0x53U;
}

static inline int xufs_ro_gpt_find_root(XuFsRoReadFn rd, void *ctx, uint64_t *out_first_lba, uint64_t *out_last_lba) {
    uint8_t hdr[512];
    if (!rd || rd(ctx, 1ULL, 1U, hdr) != 0) return -1;
    if (hdr[0] != 'E' || hdr[1] != 'F' || hdr[2] != 'I' || hdr[3] != ' ' ||
        hdr[4] != 'P' || hdr[5] != 'A' || hdr[6] != 'R' || hdr[7] != 'T') {
        return -1;
    }
    uint64_t part_lba = xufs_ro_u64(hdr + 72);
    uint32_t num_entries = xufs_ro_u32(hdr + 80);
    uint32_t ent_sz = xufs_ro_u32(hdr + 84);
    if (ent_sz != 128U || num_entries == 0U) return -1;
    if (num_entries > 128U) num_entries = 128U;
    uint32_t psecs = (num_entries + 3U) >> 2;
    for (uint32_t s = 0; s < psecs; s++) {
        uint8_t psec[512];
        if (rd(ctx, part_lba + (uint64_t)s, 1U, psec) != 0) return -1;
        for (uint32_t e = 0; e < 4U && (s * 4U + e) < num_entries; e++) {
            const uint8_t *pe = psec + e * 128U;
            if (xufs_ro_is_root_guid(pe)) {
                uint64_t fl = xufs_ro_u64(pe + 32);
                uint64_t ll = xufs_ro_u64(pe + 40);
                if (fl >= 34ULL && ll >= fl) {
                    if (out_first_lba) *out_first_lba = fl;
                    if (out_last_lba) *out_last_lba = ll;
                    return 0;
                }
            }
        }
    }
    return -1;
}

static inline int xufs_ro_mount(XuFsRoVol *v, XuFsRoReadFn rd, void *ctx, uint64_t part_lba) {
    if (!v || !rd) return -1;
    xufs_ro_zero((uint8_t *)v, (uint32_t)sizeof(*v));
    uint64_t best_gen = 0;
    int found = 0;
    uint8_t sb_best[64];
    xufs_ro_zero(sb_best, 64U);

    for (uint32_t idx = 0; idx < 2U; idx++) {
        uint32_t slot = (idx == 0U) ? XUFS_RO_SUPER_A : XUFS_RO_SUPER_B;
        uint8_t sec[512];
        if (rd(ctx, part_lba + (uint64_t)slot, 1U, sec) != 0) continue;
        uint64_t magic = xufs_ro_u64(sec + 0);
        uint64_t gen = xufs_ro_u64(sec + 8);
        uint32_t ver = xufs_ro_u32(sec + 16);
        uint32_t crc = xufs_ro_u32(sec + 60);
        if (magic != XUFS_RO_MAGIC || ver != XUFS_RO_VER) continue;
        if (xufs_ro_crc32c(sec, 60U) != crc) continue;
        if (!found || gen >= best_gen) {
            best_gen = gen;
            found = 1;
            xufs_ro_copy(sb_best, sec, 64U);
        }
    }
    if (!found) return -1;

    uint32_t tot = xufs_ro_u32(sb_best + 20);
    uint32_t ino_st = xufs_ro_u32(sb_best + 32);
    uint32_t ino_sc = xufs_ro_u32(sb_best + 36);
    uint32_t dat_st = xufs_ro_u32(sb_best + 40);
    uint32_t fcnt = xufs_ro_u32(sb_best + 48);
    if (tot < 64U || ino_sc == 0U || ino_st + ino_sc > tot || dat_st > tot) return -1;

    v->read_fn = rd;
    v->ctx = ctx;
    v->part_lba = part_lba;
    v->total_sectors = tot;
    v->inode_start = ino_st;
    v->inode_sectors = ino_sc;
    v->data_start = dat_st;
    v->file_count = fcnt;
    return 0;
}

static inline char xufs_ro_norm_ch(char c) {
    return (c == '\\') ? '/' : c;
}

static inline char xufs_ro_low_ch(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static inline int xufs_ro_path_match(const uint8_t inode_name[104], const char *query, int case_insensitive) {
    char qnorm[104];
    uint32_t qlen = 0U;
    uint32_t qi = 0U;
    while (query[qi] == '/' || query[qi] == '\\') qi++;
    qnorm[qlen++] = '/';
    while (query[qi] && qlen < 103U) {
        char c = xufs_ro_norm_ch(query[qi++]);
        if (c == '/' && qnorm[qlen - 1U] == '/') continue;
        qnorm[qlen++] = c;
    }
    qnorm[qlen] = 0;

    uint32_t ilen = 0U;
    while (ilen < 103U && inode_name[ilen] != 0U) ilen++;
    if (ilen != qlen) return 0;

    for (uint32_t i = 0; i < ilen; i++) {
        char a = xufs_ro_norm_ch((char)inode_name[i]);
        char b = qnorm[i];
        if (case_insensitive) {
            a = xufs_ro_low_ch(a);
            b = xufs_ro_low_ch(b);
        }
        if (a != b) return 0;
    }
    return 1;
}

static inline int xufs_ro_find_inode(const XuFsRoVol *v, const char *path, uint8_t out_inode[256]) {
    if (!v || !v->read_fn || !path) return -1;
    uint8_t sec[512];
    for (int ci = 0; ci < 2; ci++) {
        for (uint32_t s = 0; s < v->inode_sectors; s++) {
            if (v->read_fn(v->ctx, v->part_lba + (uint64_t)v->inode_start + (uint64_t)s, 1U, sec) != 0) {
                return -1;
            }
            for (uint32_t slot = 0; slot < 2U; slot++) {
                const uint8_t *ino = sec + slot * 256U;
                uint32_t used = xufs_ro_u32(ino + 0);
                uint32_t flags = xufs_ro_u32(ino + 16);
                if (used != 1U) continue;
                if ((flags & 4U) != 0U) continue; /* skip directories */
                if (xufs_ro_path_match(ino + 32, path, ci)) {
                    xufs_ro_copy(out_inode, ino, 256U);
                    return 0;
                }
            }
        }
    }
    return -1;
}

static inline int xufs_ro_stat(const XuFsRoVol *v, const char *path, uint32_t *out_size) {
    uint8_t ino[256];
    if (xufs_ro_find_inode(v, path, ino) != 0) return -1;
    if (out_size) *out_size = xufs_ro_u32(ino + 4);
    return 0;
}

static inline int xufs_ro_read_file(const XuFsRoVol *v, const char *path, uint8_t *dst, uint32_t max_bytes, uint32_t *out_size) {
    uint8_t ino[256];
    if (xufs_ro_find_inode(v, path, ino) != 0) return -1;

    uint32_t fsize = xufs_ro_u32(ino + 4);
    if (fsize > max_bytes) return -1;
    if (out_size) *out_size = fsize;
    if (fsize == 0U) return 0;

    uint32_t ext_cnt = xufs_ro_u32(ino + 24);
    uint32_t leg_start = xufs_ro_u32(ino + 8);
    uint32_t leg_secs = xufs_ro_u32(ino + 12);

    uint32_t rem = fsize;
    uint8_t *wp = dst;

    if (ext_cnt == 0U || ext_cnt > 15U) {
        if (leg_start < v->data_start || leg_secs == 0U) return -1;
        uint32_t done_sec = 0U;
        while (rem > 0U && done_sec < leg_secs) {
            if (rem >= 512U) {
                uint32_t full = rem >> 9;
                uint32_t left = leg_secs - done_sec;
                uint32_t batch = (full < left) ? full : left;
                if (batch > 32U) batch = 32U;
                if (v->read_fn(v->ctx, v->part_lba + (uint64_t)leg_start + (uint64_t)done_sec, batch, wp) != 0) {
                    return -1;
                }
                uint32_t bytes = batch << 9;
                wp += bytes;
                rem -= bytes;
                done_sec += batch;
            } else {
                uint8_t tail[512];
                if (v->read_fn(v->ctx, v->part_lba + (uint64_t)leg_start + (uint64_t)done_sec, 1U, tail) != 0) {
                    return -1;
                }
                xufs_ro_copy(wp, tail, rem);
                wp += rem;
                rem = 0U;
                done_sec++;
            }
        }
        return (rem == 0U) ? 0 : -1;
    }

    for (uint32_t ei = 0; ei < ext_cnt && rem > 0U; ei++) {
        uint32_t e_start = xufs_ro_u32(ino + 136U + ei * 8U);
        uint32_t e_secs = xufs_ro_u32(ino + 136U + ei * 8U + 4U);
        if (e_start < v->data_start || e_secs == 0U) return -1;
        uint32_t done_sec = 0U;
        while (rem > 0U && done_sec < e_secs) {
            if (rem >= 512U) {
                uint32_t full = rem >> 9;
                uint32_t left = e_secs - done_sec;
                uint32_t batch = (full < left) ? full : left;
                if (batch > 32U) batch = 32U;
                if (v->read_fn(v->ctx, v->part_lba + (uint64_t)e_start + (uint64_t)done_sec, batch, wp) != 0) {
                    return -1;
                }
                uint32_t bytes = batch << 9;
                wp += bytes;
                rem -= bytes;
                done_sec += batch;
            } else {
                uint8_t tail[512];
                if (v->read_fn(v->ctx, v->part_lba + (uint64_t)e_start + (uint64_t)done_sec, 1U, tail) != 0) {
                    return -1;
                }
                xufs_ro_copy(wp, tail, rem);
                wp += rem;
                rem = 0U;
                done_sec++;
            }
        }
    }
    return (rem == 0U) ? 0 : -1;
}

#endif
