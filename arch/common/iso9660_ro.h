/* Freestanding Read-Only ISO9660 Reader (Zero system headers, zero heap).
 * Expects uint8_t, uint16_t, uint32_t, uint64_t to be defined by includer.
 */
#ifndef XUOS_ARCH_COMMON_ISO9660_RO_H
#define XUOS_ARCH_COMMON_ISO9660_RO_H

typedef int (*IsoRoRead2048Fn)(void *ctx, uint32_t lba2048, uint32_t count, uint8_t *dst);

typedef struct {
    IsoRoRead2048Fn read_fn;
    void *ctx;
    uint32_t root_lba;
    uint32_t root_size;
} IsoRoVol;

static inline uint32_t iso_ro_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline char iso_ro_up(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static inline void iso_ro_copy(uint8_t *dst, const uint8_t *src, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) dst[i] = src[i];
}

static inline int iso_ro_ident_eq(const uint8_t *ident, uint32_t ilen, const char *seg, uint32_t slen) {
    if (ilen == 0U || slen == 0U) return 0;
    if (ilen == 1U && (ident[0] == 0U || ident[0] == 1U)) return 0;
    uint32_t trim = ilen;
    for (uint32_t i = 0; i < ilen; i++) {
        if (ident[i] == ';') {
            trim = i;
            break;
        }
    }
    if (trim != slen) return 0;
    for (uint32_t i = 0; i < trim; i++) {
        if (iso_ro_up((char)ident[i]) != iso_ro_up(seg[i])) return 0;
    }
    return 1;
}

static inline int iso_ro_mount(IsoRoVol *v, IsoRoRead2048Fn rd, void *ctx) {
    if (!v || !rd) return -1;
    uint8_t pvd[2048];
    for (uint32_t sec = 16U; sec < 32U; sec++) {
        if (rd(ctx, sec, 1U, pvd) != 0) return -1;
        if (pvd[1] != 'C' || pvd[2] != 'D' || pvd[3] != '0' || pvd[4] != '0' || pvd[5] != '1') {
            return -1;
        }
        if (pvd[0] == 255U) return -1;
        if (pvd[0] == 1U && pvd[6] == 1U) {
            uint32_t rlba = iso_ro_u32_le(pvd + 156U + 2U);
            uint32_t rsz = iso_ro_u32_le(pvd + 156U + 10U);
            if (rlba == 0U || rsz == 0U) return -1;
            v->read_fn = rd;
            v->ctx = ctx;
            v->root_lba = rlba;
            v->root_size = rsz;
            return 0;
        }
    }
    return -1;
}

static inline int iso_ro_find_in_dir(
    const IsoRoVol *v,
    uint32_t dir_lba,
    uint32_t dir_size,
    const char *seg,
    uint32_t slen,
    uint32_t *out_lba,
    uint32_t *out_size,
    uint8_t *out_flags
) {
    uint8_t sec[2048];
    uint32_t nsecs = (dir_size + 2047U) >> 11;
    if (nsecs == 0U) nsecs = 1U;
    if (nsecs > 32U) nsecs = 32U;

    for (uint32_t s = 0; s < nsecs; s++) {
        if (v->read_fn(v->ctx, dir_lba + s, 1U, sec) != 0) return -1;
        uint32_t off = 0U;
        while (off < 2048U) {
            uint32_t rlen = sec[off];
            if (rlen == 0U) break;
            if (off + rlen > 2048U || rlen < 34U) break;
            uint32_t ilen = sec[off + 32U];
            if (33U + ilen <= rlen && iso_ro_ident_eq(sec + off + 33U, ilen, seg, slen)) {
                *out_lba = iso_ro_u32_le(sec + off + 2U);
                *out_size = iso_ro_u32_le(sec + off + 10U);
                *out_flags = sec[off + 25U];
                return 0;
            }
            off += rlen;
        }
    }
    return -1;
}

static inline int iso_ro_stat(const IsoRoVol *v, const char *path, uint32_t *out_lba, uint32_t *out_size) {
    if (!v || !v->read_fn || !path) return -1;
    uint32_t cur_lba = v->root_lba;
    uint32_t cur_sz = v->root_size;
    const char *p = path;
    while (*p == '/' || *p == '\\') p++;
    if (*p == 0) return -1;

    while (*p) {
        const char *seg = p;
        uint32_t slen = 0U;
        while (*p && *p != '/' && *p != '\\') {
            p++;
            slen++;
        }
        while (*p == '/' || *p == '\\') p++;
        uint32_t clba = 0U, csz = 0U;
        uint8_t cflags = 0U;
        if (iso_ro_find_in_dir(v, cur_lba, cur_sz, seg, slen, &clba, &csz, &cflags) != 0) {
            return -1;
        }
        if (*p) {
            if ((cflags & 0x02U) == 0U) return -1;
            cur_lba = clba;
            cur_sz = csz;
        } else {
            if ((cflags & 0x02U) != 0U) return -1;
            if (out_lba) *out_lba = clba;
            if (out_size) *out_size = csz;
            return 0;
        }
    }
    return -1;
}

static inline int iso_ro_read_file(const IsoRoVol *v, const char *path, uint8_t *dst, uint32_t max_bytes, uint32_t *out_size) {
    uint32_t flba = 0U, fsz = 0U;
    if (iso_ro_stat(v, path, &flba, &fsz) != 0) return -1;
    if (fsz > max_bytes) return -1;
    if (out_size) *out_size = fsz;
    if (fsz == 0U) return 0;

    uint32_t rem = fsz;
    uint32_t sec = 0U;
    uint8_t *wp = dst;
    while (rem > 0U) {
        if (rem >= 2048U) {
            uint32_t batch = rem >> 11;
            if (batch > 32U) batch = 32U;
            if (v->read_fn(v->ctx, flba + sec, batch, wp) != 0) return -1;
            uint32_t bytes = batch << 11;
            wp += bytes;
            rem -= bytes;
            sec += batch;
        } else {
            uint8_t tail[2048];
            if (v->read_fn(v->ctx, flba + sec, 1U, tail) != 0) return -1;
            iso_ro_copy(wp, tail, rem);
            wp += rem;
            rem = 0U;
            sec++;
        }
    }
    return 0;
}

#endif
