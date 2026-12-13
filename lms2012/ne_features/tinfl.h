/*
 * tinfl.h - Minimal pure-C RFC 1951 Raw Deflate Decompressor & IEEE CRC-32
 * For LEGO EV3 1.10NE Firmware (ARMv5 / GCC 4.3.3, zero external dependencies).
 */
#ifndef NE_TINFL_H
#define NE_TINFL_H

#include <stddef.h>
#include <stdint.h>

/* Compute standard IEEE 802.3 CRC-32 (polynomial 0xEDB88320). */
uint32_t ne_crc32(const uint8_t *data, size_t len);

/*
 * Decompress RFC 1951 raw deflate stream (no zlib/gzip wrapper).
 * Returns 0 on success and stores uncompressed byte count in *out_len.
 * Returns negative error code on invalid stream or output buffer overflow.
 */
int ne_inflate_raw(const uint8_t *src, size_t src_len,
                   uint8_t *dst, size_t dst_cap,
                   size_t *out_len);

#endif /* NE_TINFL_H */
