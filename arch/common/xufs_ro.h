/* Freestanding Read-Only XuFS v4 + GPT XUOS_ROOT Reader (Zero system headers, zero 64-bit div).
 * Expects <stdint.h>-style uint8_t, uint16_t, uint32_t, uint64_t to be defined by the includer.
 */
#ifndef XUOS_ARCH_COMMON_XUFS_RO_H
#define XUOS_ARCH_COMMON_XUFS_RO_H

#define XUFS_RO_MAGIC      0x5346555830303430ULL /* "XUFS0040" LE */
#define XUFS_RO_EXT_MAGIC  0x3034303058534658ULL /* "XFSX0040" LE */
#define XUFS_RO_IND_MAGIC  0x58494E44U           /* "XIND" LE */
#define XUFS_RO_FL_IND     16U
#define XUFS_RO_VER        4U
#define XUFS_RO_SUPER_A    3U
#define XUFS_RO_SUPER_B    4U

typedef int (*XuFsRoReadFn)(void *ctx, uint64_t abs_lba, uint32_t count, uint8_t *dst);

typedef struct {
    XuFsRoReadFn read_fn;
    void *ctx;
    uint64_t part_lba;
    uint64_t total_sectors64;
    uint32_t total_sectors;
    uint32_t inode_start;
    uint32_t inode_sectors;
    uint32_t data_start;
    uint32_t file_count;
    uint8_t cluster_shift;
    uint8_t pad[3];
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
    uint8_t sb_best[128];
    xufs_ro_zero(sb_best, 128U);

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
            xufs_ro_copy(sb_best, sec, 128U);
        }
    }
    if (!found) return -1;

    uint32_t tot = xufs_ro_u32(sb_best + 20);
    uint32_t ino_st = xufs_ro_u32(sb_best + 32);
    uint32_t ino_sc = xufs_ro_u32(sb_best + 36);
    uint32_t dat_st = xufs_ro_u32(sb_best + 40);
    uint32_t fcnt = xufs_ro_u32(sb_best + 48);
    uint8_t cshift = 0U;
    uint64_t tot_sec64 = (uint64_t)tot;
    if (xufs_ro_u64(sb_best + 64) == XUFS_RO_EXT_MAGIC &&
        xufs_ro_crc32c(sb_best + 64, 60U) == xufs_ro_u32(sb_best + 124)) {
        uint8_t cand_sh = sb_best[92];
        if (cand_sh > 15U) return -1;
        cshift = cand_sh;
        uint64_t ext_tot = xufs_ro_u64(sb_best + 72);
        if (ext_tot >= 64ULL) tot_sec64 = ext_tot;
    }
    if (tot < 64U || ino_sc == 0U || (uint64_t)ino_st + (uint64_t)ino_sc > tot_sec64 || dat_st > tot) return -1;

    v->read_fn = rd;
    v->ctx = ctx;
    v->part_lba = part_lba;
    v->total_sectors64 = tot_sec64;
    v->total_sectors = tot;
    v->inode_start = ino_st;
    v->inode_sectors = ino_sc;
    v->data_start = dat_st;
    v->file_count = fcnt;
    v->cluster_shift = cshift;
    return 0;
}

static inline char xufs_ro_norm_ch(char c) {
    return (c == '\\') ? '/' : c;
}

static inline char xufs_ro_low_ch(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static inline int xufs_ro_comp_match(const uint8_t *inode_name, uint32_t iname_len,
                                     const char *comp, uint32_t comp_len, int case_insensitive) {
    if (iname_len != comp_len || iname_len == 0U || iname_len > 95U) return 0;
    for (uint32_t i = 0; i < comp_len; i++) {
        char a = (char)inode_name[i];
        char b = comp[i];
        if (case_insensitive) {
            a = xufs_ro_low_ch(a);
            b = xufs_ro_low_ch(b);
        }
        if (a != b) return 0;
    }
    return 1;
}

static inline int xufs_ro_find_child(const XuFsRoVol *v, uint32_t parent_ino,
                                     const char *comp, uint32_t comp_len,
                                     int want_dir, uint32_t *out_idx, uint8_t out_inode[256]) {
    uint8_t sec[512];
    for (int ci = 0; ci < 2; ci++) {
        for (uint32_t s = 0; s < v->inode_sectors; s++) {
            if (v->read_fn(v->ctx, v->part_lba + (uint64_t)v->inode_start + (uint64_t)s, 1U, sec) != 0) {
                return -1;
            }
            for (uint32_t slot = 0; slot < 2U; slot++) {
                const uint8_t *ino = sec + slot * 256U;
                uint32_t used = xufs_ro_u32(ino + 0);
                if (used != 1U) continue;
                uint32_t pin = xufs_ro_u32(ino + 32);
                if (pin != parent_ino) continue;
                uint32_t flags = xufs_ro_u32(ino + 16);
                int is_dir = ((flags & 4U) != 0U);
                if (is_dir != want_dir) continue;
                uint32_t nlen = (uint32_t)xufs_ro_u16(ino + 36);
                if (xufs_ro_comp_match(ino + 40, nlen, comp, comp_len, ci)) {
                    if (out_idx) *out_idx = (s << 1) | slot;
                    if (out_inode) xufs_ro_copy(out_inode, ino, 256U);
                    return 0;
                }
            }
        }
    }
    return -1;
}

static inline int xufs_ro_find_inode(const XuFsRoVol *v, const char *path, uint8_t out_inode[256]) {
    if (!v || !v->read_fn || !path) return -1;
    uint32_t cur_parent = 0U;
    uint32_t pos = 0U;
    while (path[pos] == '/' || path[pos] == '\\') pos++;
    if (path[pos] == 0) return -1;

    while (path[pos] != 0) {
        char comp[96];
        uint32_t clen = 0U;
        while (path[pos] != 0 && path[pos] != '/' && path[pos] != '\\') {
            if (clen >= 95U) return -1;
            comp[clen++] = path[pos++];
        }
        comp[clen] = 0;
        while (path[pos] == '/' || path[pos] == '\\') pos++;
        if (clen == 1U && comp[0] == '.') continue;
        int is_last = (path[pos] == 0);
        uint32_t child_idx = 0U;
        if (xufs_ro_find_child(v, cur_parent, comp, clen, is_last ? 0 : 1, &child_idx, is_last ? out_inode : (uint8_t *)0) != 0) {
            return -1;
        }
        if (is_last) return 0;
        cur_parent = child_idx;
    }
    return -1;
}

static inline int xufs_ro_stat(const XuFsRoVol *v, const char *path, uint32_t *out_size) {
    uint8_t ino[256];
    if (xufs_ro_find_inode(v, path, ino) != 0) return -1;
    if (out_size) *out_size = xufs_ro_u32(ino + 4);
    return 0;
}

static inline int xufs_ro_read_extent(const XuFsRoVol *v, uint32_t e_start, uint32_t e_units,
                                      uint8_t **io_wp, uint32_t *io_rem) {
    if (e_start == 0U || e_units == 0U) return -1;
    if (e_start < v->data_start || e_start >= v->total_sectors) return -1;
    uint64_t lba_base = v->part_lba + ((uint64_t)e_start << v->cluster_shift);
    uint64_t max_secs = (uint64_t)e_units << v->cluster_shift;
    uint64_t done_sec = 0ULL;
    while (*io_rem > 0U && done_sec < max_secs) {
        if (*io_rem >= 512U) {
            uint32_t full = *io_rem >> 9;
            uint64_t left64 = max_secs - done_sec;
            uint32_t batch = (left64 < (uint64_t)full) ? (uint32_t)left64 : full;
            if (batch > 32U) batch = 32U;
            if (v->read_fn(v->ctx, lba_base + done_sec, batch, *io_wp) != 0) {
                return -1;
            }
            uint32_t bytes = batch << 9;
            *io_wp += bytes;
            *io_rem -= bytes;
            done_sec += (uint64_t)batch;
        } else {
            uint8_t tail[512];
            if (v->read_fn(v->ctx, lba_base + done_sec, 1U, tail) != 0) {
                return -1;
            }
            xufs_ro_copy(*io_wp, tail, *io_rem);
            *io_wp += *io_rem;
            *io_rem = 0U;
            done_sec += 1ULL;
        }
    }
    return 0;
}

static inline int xufs_ro_read_file(const XuFsRoVol *v, const char *path, uint8_t *dst, uint32_t max_bytes, uint32_t *out_size) {
    uint8_t ino[256];
    if (xufs_ro_find_inode(v, path, ino) != 0) return -1;

    uint64_t fsize64 = (uint64_t)xufs_ro_u32(ino + 4) | ((uint64_t)xufs_ro_u16(ino + 38) << 32);
    if (fsize64 > (uint64_t)max_bytes) return -1;
    uint32_t fsize = (uint32_t)fsize64;
    if (out_size) *out_size = fsize;
    if (fsize == 0U) return 0;

    uint32_t flags = xufs_ro_u32(ino + 16);
    uint32_t ext_cnt = xufs_ro_u32(ino + 24);
    uint32_t leg_start = xufs_ro_u32(ino + 8);
    uint32_t leg_secs = xufs_ro_u32(ino + 12);
    int has_ind = ((flags & XUFS_RO_FL_IND) != 0U);

    uint32_t rem = fsize;
    uint8_t *wp = dst;

    if (ext_cnt == 0U || (!has_ind && ext_cnt > 15U) || (has_ind && (ext_cnt <= 15U || ext_cnt > 76U))) {
        if (xufs_ro_read_extent(v, leg_start, leg_secs, &wp, &rem) != 0) return -1;
        return (rem == 0U) ? 0 : -1;
    }

    uint32_t dir_cnt = has_ind ? 14U : ext_cnt;
    for (uint32_t ei = 0; ei < dir_cnt && rem > 0U; ei++) {
        uint32_t e_start = xufs_ro_u32(ino + 136U + ei * 8U);
        uint32_t e_secs = xufs_ro_u32(ino + 136U + ei * 8U + 4U);
        if (xufs_ro_read_extent(v, e_start, e_secs, &wp, &rem) != 0) return -1;
    }
    if (has_ind && rem > 0U) {
        uint32_t ind_unit = xufs_ro_u32(ino + 136U + 14U * 8U);
        if (ind_unit < v->data_start || ind_unit >= v->total_sectors) return -1;
        uint8_t isec[512];
        if (v->read_fn(v->ctx, v->part_lba + ((uint64_t)ind_unit << v->cluster_shift), 1U, isec) != 0) return -1;
        if (xufs_ro_u32(isec + 0) != XUFS_RO_IND_MAGIC) return -1;
        if (xufs_ro_crc32c(isec, 508U) != xufs_ro_u32(isec + 508)) return -1;
        uint32_t ind_cnt = xufs_ro_u32(isec + 4);
        if (ind_cnt != ext_cnt - 14U || ind_cnt > 62U) return -1;
        for (uint32_t ji = 0; ji < ind_cnt && rem > 0U; ji++) {
            uint32_t e_start = xufs_ro_u32(isec + 8U + ji * 8U);
            uint32_t e_secs = xufs_ro_u32(isec + 8U + ji * 8U + 4U);
            if (xufs_ro_read_extent(v, e_start, e_secs, &wp, &rem) != 0) return -1;
        }
    }
    return (rem == 0U) ? 0 : -1;
}

#endif
