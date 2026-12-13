/*
 * tinfl.c - Minimal pure-C RFC 1951 Raw Deflate Decompressor & IEEE CRC-32
 * Clean, portable C99/C89-compatible implementation for ARMv5 (GCC 4.3.3).
 */
#include "tinfl.h"
#include <string.h>

uint32_t ne_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFU;
    size_t i;
    int bit;
    for (i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (bit = 0; bit < 8; bit++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

/* --- RFC 1951 Raw Deflate Inflate --- */

#define MAX_BITS     15
#define MAX_LCODES   286
#define MAX_DCODES   30
#define MAX_CODES    (MAX_LCODES + MAX_DCODES)

typedef struct {
    uint16_t count[MAX_BITS + 1];
    uint16_t symbol[MAX_LCODES];
} HuffTable;

typedef struct {
    const uint8_t *src;
    size_t src_len;
    size_t src_pos;
    uint32_t bit_buf;
    int bit_cnt;

    uint8_t *dst;
    size_t dst_cap;
    size_t dst_pos;
} InfState;

static int get_bits(InfState *s, int n, uint32_t *out)
{
    while (s->bit_cnt < n) {
        if (s->src_pos >= s->src_len) {
            return -1;
        }
        s->bit_buf |= ((uint32_t)s->src[s->src_pos++]) << s->bit_cnt;
        s->bit_cnt += 8;
    }
    *out = s->bit_buf & ((1U << n) - 1U);
    s->bit_buf >>= n;
    s->bit_cnt -= n;
    return 0;
}

static int build_huff(HuffTable *h, const uint8_t *lengths, int n)
{
    uint16_t offs[MAX_BITS + 1];
    int i, left;

    for (i = 0; i <= MAX_BITS; i++) {
        h->count[i] = 0;
    }
    for (i = 0; i < n; i++) {
        if (lengths[i] > MAX_BITS) {
            return -2;
        }
        h->count[lengths[i]]++;
    }
    if (h->count[0] == (uint16_t)n) {
        return 0; /* All zero lengths (unused table) */
    }

    left = 1;
    for (i = 1; i <= MAX_BITS; i++) {
        left <<= 1;
        left -= (int)h->count[i];
        if (left < 0) {
            return -3; /* Over-subscribed */
        }
    }

    offs[1] = 0;
    for (i = 1; i < MAX_BITS; i++) {
        offs[i + 1] = (uint16_t)(offs[i] + h->count[i]);
    }
    for (i = 0; i < n; i++) {
        if (lengths[i] != 0) {
            h->symbol[offs[lengths[i]]++] = (uint16_t)i;
        }
    }
    return 0;
}

static int decode_sym(InfState *s, const HuffTable *h, int *sym_out)
{
    int len;
    int code = 0;
    int first = 0;
    int index = 0;

    for (len = 1; len <= MAX_BITS; len++) {
        uint32_t bit;
        int count;
        if (s->bit_cnt == 0) {
            if (s->src_pos >= s->src_len) {
                return -4;
            }
            s->bit_buf = s->src[s->src_pos++];
            s->bit_cnt = 8;
        }
        bit = s->bit_buf & 1U;
        s->bit_buf >>= 1;
        s->bit_cnt--;

        code |= (int)bit;
        count = (int)h->count[len];
        if (code - count < first) {
            *sym_out = (int)h->symbol[index + (code - first)];
            return 0;
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -5;
}

static int decode_codes(InfState *s, const HuffTable *lencode, const HuffTable *distcode)
{
    static const uint16_t len_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t len_extra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const uint8_t dist_extra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        int sym;
        int err = decode_sym(s, lencode, &sym);
        if (err < 0) {
            return err;
        }
        if (sym < 256) {
            if (s->dst_pos >= s->dst_cap) {
                return -10;
            }
            s->dst[s->dst_pos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0; /* End of block */
        } else {
            int lidx = sym - 257;
            uint32_t extra = 0;
            uint32_t length, dist;
            int dsym;
            size_t i;

            if (lidx < 0 || lidx >= 29) {
                return -11;
            }
            if (len_extra[lidx] > 0 && get_bits(s, len_extra[lidx], &extra) < 0) {
                return -12;
            }
            length = (uint32_t)len_base[lidx] + extra;

            err = decode_sym(s, distcode, &dsym);
            if (err < 0 || dsym < 0 || dsym >= 30) {
                return -13;
            }
            extra = 0;
            if (dist_extra[dsym] > 0 && get_bits(s, dist_extra[dsym], &extra) < 0) {
                return -14;
            }
            dist = (uint32_t)dist_base[dsym] + extra;

            if (dist == 0 || dist > s->dst_pos) {
                return -15;
            }
            if (s->dst_pos + length > s->dst_cap) {
                return -16;
            }
            for (i = 0; i < length; i++) {
                s->dst[s->dst_pos] = s->dst[s->dst_pos - dist];
                s->dst_pos++;
            }
        }
    }
}

static int inflate_stored(InfState *s)
{
    uint16_t len, nlen;

    /* Discard remaining bits in current byte */
    s->bit_buf = 0;
    s->bit_cnt = 0;

    if (s->src_pos + 4 > s->src_len) {
        return -20;
    }
    len = (uint16_t)(s->src[s->src_pos] | ((uint16_t)s->src[s->src_pos + 1] << 8));
    nlen = (uint16_t)(s->src[s->src_pos + 2] | ((uint16_t)s->src[s->src_pos + 3] << 8));
    s->src_pos += 4;

    if ((uint16_t)(~len) != nlen) {
        return -21;
    }
    if (s->src_pos + len > s->src_len) {
        return -22;
    }
    if (s->dst_pos + len > s->dst_cap) {
        return -23;
    }
    memcpy(s->dst + s->dst_pos, s->src + s->src_pos, len);
    s->src_pos += len;
    s->dst_pos += len;
    return 0;
}

static int inflate_fixed(InfState *s)
{
    uint8_t lengths[288];
    HuffTable lencode, distcode;
    int i;

    for (i = 0; i < 144; i++) lengths[i] = 8;
    for (; i < 256; i++) lengths[i] = 9;
    for (; i < 280; i++) lengths[i] = 7;
    for (; i < 288; i++) lengths[i] = 8;
    build_huff(&lencode, lengths, 288);

    for (i = 0; i < 30; i++) lengths[i] = 5;
    build_huff(&distcode, lengths, 30);

    return decode_codes(s, &lencode, &distcode);
}

static int inflate_dynamic(InfState *s)
{
    static const uint8_t order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    uint32_t hlit, hdist, hclen;
    uint8_t lengths[MAX_CODES];
    HuffTable code_huff, lencode, distcode;
    uint32_t i, nlen, ndist;
    int err;

    if (get_bits(s, 5, &hlit) < 0 ||
        get_bits(s, 5, &hdist) < 0 ||
        get_bits(s, 4, &hclen) < 0) {
        return -30;
    }
    nlen = hlit + 257;
    ndist = hdist + 1;
    hclen += 4;
    if (nlen > MAX_LCODES || ndist > MAX_DCODES) {
        return -31;
    }

    memset(lengths, 0, 19);
    for (i = 0; i < hclen; i++) {
        uint32_t v;
        if (get_bits(s, 3, &v) < 0) {
            return -32;
        }
        lengths[order[i]] = (uint8_t)v;
    }
    err = build_huff(&code_huff, lengths, 19);
    if (err < 0) {
        return err;
    }

    i = 0;
    while (i < nlen + ndist) {
        int sym;
        err = decode_sym(s, &code_huff, &sym);
        if (err < 0) {
            return err;
        }
        if (sym < 16) {
            lengths[i++] = (uint8_t)sym;
        } else {
            uint8_t repeat_val = 0;
            uint32_t rep = 0;
            if (sym == 16) {
                if (i == 0 || get_bits(s, 2, &rep) < 0) {
                    return -33;
                }
                repeat_val = lengths[i - 1];
                rep += 3;
            } else if (sym == 17) {
                if (get_bits(s, 3, &rep) < 0) {
                    return -34;
                }
                rep += 3;
            } else if (sym == 18) {
                if (get_bits(s, 7, &rep) < 0) {
                    return -35;
                }
                rep += 11;
            } else {
                return -36;
            }
            if (i + rep > nlen + ndist) {
                return -37;
            }
            while (rep--) {
                lengths[i++] = repeat_val;
            }
        }
    }

    if (lengths[256] == 0) {
        return -38; /* Missing end-of-block symbol */
    }
    err = build_huff(&lencode, lengths, (int)nlen);
    if (err < 0) {
        return err;
    }
    err = build_huff(&distcode, lengths + nlen, (int)ndist);
    if (err < 0) {
        return err;
    }

    return decode_codes(s, &lencode, &distcode);
}

int ne_inflate_raw(const uint8_t *src, size_t src_len,
                   uint8_t *dst, size_t dst_cap,
                   size_t *out_len)
{
    InfState s;
    uint32_t bfinal = 0;

    s.src = src;
    s.src_len = src_len;
    s.src_pos = 0;
    s.bit_buf = 0;
    s.bit_cnt = 0;
    s.dst = dst;
    s.dst_cap = dst_cap;
    s.dst_pos = 0;

    do {
        uint32_t btype = 0;
        int err;
        if (get_bits(&s, 1, &bfinal) < 0 || get_bits(&s, 2, &btype) < 0) {
            return -1;
        }
        if (btype == 0) {
            err = inflate_stored(&s);
        } else if (btype == 1) {
            err = inflate_fixed(&s);
        } else if (btype == 2) {
            err = inflate_dynamic(&s);
        } else {
            return -2;
        }
        if (err < 0) {
            return err;
        }
    } while (!bfinal);

    if (out_len) {
        *out_len = s.dst_pos;
    }
    return 0;
}
