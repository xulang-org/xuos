/* Freestanding RFC 1951/1952 Gzip Inflater (Zero system headers, zero heap, stack-bounded).
 * Expects uint8_t, uint16_t, uint32_t, uint64_t to be defined by includer.
 */
#ifndef XUOS_ARCH_COMMON_INFLATE_RO_H
#define XUOS_ARCH_COMMON_INFLATE_RO_H

typedef struct {
    const uint8_t *in;
    uint32_t in_len;
    uint32_t in_pos;
    uint32_t bit_buf;
    uint32_t bit_cnt;
    uint8_t *out;
    uint32_t out_cap;
    uint32_t out_pos;
} GzBitStream;

typedef struct {
    uint16_t counts[16];
    uint16_t symbols[288];
    uint16_t lut[512]; /* Fast 9-bit LUT: bit15=1 -> valid, bits 0..8=sym, bits 9..13=len */
} GzHuffTree;

typedef struct {
    GzHuffTree lit;
    GzHuffTree dist;
    GzHuffTree clen_tree;
    uint8_t lens[320];
} GzInflateWork;

static inline uint32_t gz_ro_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void gz_ro_zero16(uint16_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) p[i] = 0U;
}

static inline uint32_t gz_ro_crc32_ieee(const uint8_t *data, uint32_t len) {
    static const uint32_t tbl[16] = {
        0x00000000U, 0x1DB71064U, 0x3B6E20C8U, 0x26D930ACU,
        0x76DC4190U, 0x6B6B51F4U, 0x4DB26158U, 0x5005713CU,
        0xEDB88320U, 0xF00F9344U, 0xD6D6A3E8U, 0xCB61B38CU,
        0x9B64C2B0U, 0x86D3D2D4U, 0xA00AE278U, 0xBDBDF21CU
    };
    uint32_t crc = 0xFFFFFFFFU;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        crc = (crc >> 4) ^ tbl[crc & 0x0FU];
        crc = (crc >> 4) ^ tbl[crc & 0x0FU];
    }
    return crc ^ 0xFFFFFFFFU;
}

static inline int gz_ro_is_header(const uint8_t *src, uint32_t src_len) {
    return src && src_len >= 18U && src[0] == 0x1FU && src[1] == 0x8BU && src[2] == 0x08U;
}

static inline uint32_t gz_ro_uncompressed_size(const uint8_t *src, uint32_t src_len) {
    if (!gz_ro_is_header(src, src_len)) return 0U;
    return gz_ro_u32(src + src_len - 4U);
}

static inline int gz_ro_fill_bits(GzBitStream *bs, uint32_t need) {
    while (bs->bit_cnt < need) {
        if (bs->in_pos >= bs->in_len) return -1;
        bs->bit_buf |= ((uint32_t)bs->in[bs->in_pos++]) << bs->bit_cnt;
        bs->bit_cnt += 8U;
    }
    return 0;
}

static inline uint32_t gz_ro_read_bits(GzBitStream *bs, uint32_t n, int *ok) {
    if (n == 0U) return 0U;
    if (gz_ro_fill_bits(bs, n) != 0) {
        *ok = 0;
        return 0U;
    }
    uint32_t v = bs->bit_buf & ((1U << n) - 1U);
    bs->bit_buf >>= n;
    bs->bit_cnt -= n;
    return v;
}

static inline uint32_t gz_ro_rev_bits(uint32_t v, uint32_t n) {
    uint32_t r = 0U;
    for (uint32_t i = 0; i < n; i++) {
        r = (r << 1) | (v & 1U);
        v >>= 1;
    }
    return r;
}

static inline int gz_ro_build_tree(GzHuffTree *t, const uint8_t *lens, uint32_t num_syms) {
    if (num_syms > 288U) return -1;
    gz_ro_zero16(t->counts, 16U);
    gz_ro_zero16(t->lut, 512U);

    for (uint32_t i = 0; i < num_syms; i++) {
        if (lens[i] > 15U) return -1;
        t->counts[lens[i]]++;
    }
    if (t->counts[0] == (uint16_t)num_syms) return 0;

    int left = 1;
    for (uint32_t len = 1U; len <= 15U; len++) {
        left <<= 1;
        left -= (int)t->counts[len];
        if (left < 0) return -1;
    }

    uint16_t offs[16];
    offs[1] = 0U;
    for (uint32_t len = 1U; len < 15U; len++) {
        offs[len + 1U] = (uint16_t)(offs[len] + t->counts[len]);
    }
    for (uint32_t sym = 0; sym < num_syms; sym++) {
        uint8_t l = lens[sym];
        if (l != 0U) {
            t->symbols[offs[l]++] = (uint16_t)sym;
        }
    }

    /* Fill 9-bit LUT for fast decode of codes <= 9 bits */
    uint32_t code = 0U;
    uint32_t idx = 0U;
    for (uint32_t len = 1U; len <= 9U; len++) {
        uint32_t cnt = t->counts[len];
        uint32_t step = 1U << len;
        for (uint32_t j = 0; j < cnt; j++) {
            uint16_t sym = t->symbols[idx++];
            uint32_t rev = gz_ro_rev_bits(code, len);
            uint16_t entry = (uint16_t)(0x8000U | (len << 9) | (sym & 0x1FFU));
            for (uint32_t slot = rev; slot < 512U; slot += step) {
                t->lut[slot] = entry;
            }
            code++;
        }
        code <<= 1;
    }
    return 0;
}

static inline int gz_ro_decode_sym(GzBitStream *bs, const GzHuffTree *t) {
    if (bs->bit_cnt < 9U) {
        while (bs->bit_cnt < 9U && bs->in_pos < bs->in_len) {
            bs->bit_buf |= ((uint32_t)bs->in[bs->in_pos++]) << bs->bit_cnt;
            bs->bit_cnt += 8U;
        }
    }
    if (bs->bit_cnt > 0U) {
        uint16_t fast = t->lut[bs->bit_buf & 511U];
        if ((fast & 0x8000U) != 0U) {
            uint32_t flen = (fast >> 9) & 0x0FU;
            if (bs->bit_cnt >= flen) {
                bs->bit_buf >>= flen;
                bs->bit_cnt -= flen;
                return (int)(fast & 0x1FFU);
            }
        }
    }

    int code = 0;
    int first = 0;
    int index = 0;
    for (uint32_t len = 1U; len <= 15U; len++) {
        if (bs->bit_cnt == 0U) {
            if (bs->in_pos >= bs->in_len) return -1;
            bs->bit_buf = (uint32_t)bs->in[bs->in_pos++];
            bs->bit_cnt = 8U;
        }
        code |= (int)(bs->bit_buf & 1U);
        bs->bit_buf >>= 1;
        bs->bit_cnt--;
        int cnt = (int)t->counts[len];
        if (code - cnt < first) {
            return (int)t->symbols[index + (code - first)];
        }
        index += cnt;
        first += cnt;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static inline int gz_ro_inflate_block_codes(GzBitStream *bs, const GzHuffTree *lit, const GzHuffTree *dist) {
    static const uint16_t len_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t len_ext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const uint8_t dist_ext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        int sym = gz_ro_decode_sym(bs, lit);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (bs->out_pos >= bs->out_cap) return -1;
            bs->out[bs->out_pos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            uint32_t lidx = (uint32_t)(sym - 257);
            if (lidx >= 29U) return -1;
            int ok = 1;
            uint32_t length = (uint32_t)len_base[lidx] + gz_ro_read_bits(bs, len_ext[lidx], &ok);
            if (!ok) return -1;
            int dsym = gz_ro_decode_sym(bs, dist);
            if (dsym < 0 || dsym >= 30) return -1;
            uint32_t dval = (uint32_t)dist_base[dsym] + gz_ro_read_bits(bs, dist_ext[dsym], &ok);
            if (!ok || dval == 0U || dval > bs->out_pos || bs->out_pos + length > bs->out_cap) {
                return -1;
            }
            for (uint32_t k = 0; k < length; k++) {
                bs->out[bs->out_pos] = bs->out[bs->out_pos - dval];
                bs->out_pos++;
            }
        }
    }
}

static inline int gz_ro_gzip_inflate_with_work(
    const uint8_t *src,
    uint32_t src_len,
    uint8_t *dst,
    uint32_t dst_cap,
    uint32_t *out_len,
    GzInflateWork *wk
) {
    static const uint8_t clen_order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    if (!gz_ro_is_header(src, src_len) || !dst || !wk) return -1;

    uint8_t flg = src[3];
    if ((flg & 0xE0U) != 0U) return -1;
    uint32_t pos = 10U;
    if ((flg & 0x04U) != 0U) {
        if (pos + 2U > src_len) return -1;
        uint16_t xlen = (uint16_t)src[pos] | ((uint16_t)src[pos + 1U] << 8);
        pos += 2U + (uint32_t)xlen;
    }
    if ((flg & 0x08U) != 0U) {
        while (pos < src_len && src[pos] != 0U) pos++;
        pos++;
    }
    if ((flg & 0x10U) != 0U) {
        while (pos < src_len && src[pos] != 0U) pos++;
        pos++;
    }
    if ((flg & 0x02U) != 0U) pos += 2U;
    if (pos + 8U > src_len) return -1;

    GzBitStream bs;
    bs.in = src;
    bs.in_len = src_len - 8U;
    bs.in_pos = pos;
    bs.bit_buf = 0U;
    bs.bit_cnt = 0U;
    bs.out = dst;
    bs.out_cap = dst_cap;
    bs.out_pos = 0U;

    uint32_t bfinal = 0U;
    while (bfinal == 0U) {
        int ok = 1;
        bfinal = gz_ro_read_bits(&bs, 1U, &ok);
        uint32_t btype = gz_ro_read_bits(&bs, 2U, &ok);
        if (!ok) return -1;

        if (btype == 0U) {
            bs.bit_buf = 0U;
            bs.bit_cnt = 0U;
            if (bs.in_pos + 4U > bs.in_len) return -1;
            uint16_t len = (uint16_t)bs.in[bs.in_pos] | ((uint16_t)bs.in[bs.in_pos + 1U] << 8);
            uint16_t nlen = (uint16_t)bs.in[bs.in_pos + 2U] | ((uint16_t)bs.in[bs.in_pos + 3U] << 8);
            bs.in_pos += 4U;
            if ((uint16_t)(len ^ 0xFFFFU) != nlen) return -1;
            if (bs.in_pos + (uint32_t)len > bs.in_len || bs.out_pos + (uint32_t)len > bs.out_cap) return -1;
            for (uint32_t i = 0; i < (uint32_t)len; i++) {
                bs.out[bs.out_pos++] = bs.in[bs.in_pos++];
            }
        } else if (btype == 1U) {
            uint32_t i = 0U;
            for (; i < 144U; i++) wk->lens[i] = 8U;
            for (; i < 256U; i++) wk->lens[i] = 9U;
            for (; i < 280U; i++) wk->lens[i] = 7U;
            for (; i < 288U; i++) wk->lens[i] = 8U;
            if (gz_ro_build_tree(&wk->lit, wk->lens, 288U) != 0) return -1;
            for (i = 0U; i < 32U; i++) wk->lens[i] = 5U;
            if (gz_ro_build_tree(&wk->dist, wk->lens, 32U) != 0) return -1;
            if (gz_ro_inflate_block_codes(&bs, &wk->lit, &wk->dist) != 0) return -1;
        } else if (btype == 2U) {
            uint32_t hlit = gz_ro_read_bits(&bs, 5U, &ok) + 257U;
            uint32_t hdist = gz_ro_read_bits(&bs, 5U, &ok) + 1U;
            uint32_t hclen = gz_ro_read_bits(&bs, 4U, &ok) + 4U;
            if (!ok || hlit > 286U || hdist > 30U || hlit + hdist > 320U) return -1;

            uint8_t clens[19];
            for (uint32_t i = 0; i < 19U; i++) clens[i] = 0U;
            for (uint32_t i = 0; i < hclen; i++) {
                clens[clen_order[i]] = (uint8_t)gz_ro_read_bits(&bs, 3U, &ok);
            }
            if (!ok || gz_ro_build_tree(&wk->clen_tree, clens, 19U) != 0) return -1;

            uint32_t tot = hlit + hdist;
            uint32_t n = 0U;
            while (n < tot) {
                int sym = gz_ro_decode_sym(&bs, &wk->clen_tree);
                if (sym < 0) return -1;
                if (sym < 16) {
                    wk->lens[n++] = (uint8_t)sym;
                } else {
                    uint8_t rep_val = 0U;
                    uint32_t rep_cnt = 0U;
                    if (sym == 16) {
                        if (n == 0U) return -1;
                        rep_val = wk->lens[n - 1U];
                        rep_cnt = 3U + gz_ro_read_bits(&bs, 2U, &ok);
                    } else if (sym == 17) {
                        rep_val = 0U;
                        rep_cnt = 3U + gz_ro_read_bits(&bs, 3U, &ok);
                    } else if (sym == 18) {
                        rep_val = 0U;
                        rep_cnt = 11U + gz_ro_read_bits(&bs, 7U, &ok);
                    } else {
                        return -1;
                    }
                    if (!ok || n + rep_cnt > tot) return -1;
                    while (rep_cnt-- > 0U) wk->lens[n++] = rep_val;
                }
            }
            if (wk->lens[256] == 0U) return -1;
            if (gz_ro_build_tree(&wk->lit, wk->lens, hlit) != 0) return -1;
            if (gz_ro_build_tree(&wk->dist, wk->lens + hlit, hdist) != 0) return -1;
            if (gz_ro_inflate_block_codes(&bs, &wk->lit, &wk->dist) != 0) return -1;
        } else {
            return -1;
        }
    }

    uint32_t want_crc = gz_ro_u32(src + src_len - 8U);
    uint32_t want_isize = gz_ro_u32(src + src_len - 4U);
    if (bs.out_pos != want_isize) return -1;
    if (gz_ro_crc32_ieee(dst, bs.out_pos) != want_crc) return -1;
    if (out_len) *out_len = bs.out_pos;
    return 0;
}

static inline int gz_ro_gzip_inflate(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t dst_cap, uint32_t *out_len) {
    GzInflateWork wk;
    return gz_ro_gzip_inflate_with_work(src, src_len, dst, dst_cap, out_len, &wk);
}

#endif
