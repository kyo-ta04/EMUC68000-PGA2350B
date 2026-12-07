/*
 * com_verify.h - R2.8 .COM header verification (pure part, no
 * pico-sdk dependency; host-testable under plain gcc).
 *
 * COM file = 16-byte header + payload:
 *   +0  magic 'M68K'
 *   +4  payload length, BE32
 *   +8  payload BSD sum, BE16 (16-bit rotate-right + add per byte)
 *   +10 version = 1
 *   +11 reserved = 0 (ignored here)
 *   +12 load address, BE32 (only 0 accepted today)
 *
 * The checks run in the same order as firmware-cmdmode/mkcom.py:
 * short -> magic -> version -> length agreement -> payload sum ->
 * load address -> reset vectors (payload >= 8 bytes, SSP even and
 * 0 < SSP <= 0x40000, PC even and PC < payload length; SSP/PC are
 * the payload's first two BE32 words).
 *
 * Design: redesign-r28-shell-design-2026-12-08.md section 4.
 */
#ifndef COM_VERIFY_H
#define COM_VERIFY_H

#include <stdint.h>

#define COM_HEADER_LEN 16u
#define COM_VERSION 1u
#define COM_SSP_MAX 0x40000u

/* BSD sum over n bytes: rotate right 1 (16-bit), add byte. */
static inline uint16_t com_bsd_sum(const uint8_t *p, uint32_t n)
{
    uint32_t s = 0;
    uint32_t i;
    for (i = 0; i < n; i++) {
        s = ((s >> 1) | ((s & 1u) << 15)) & 0xFFFFu;
        s = (s + p[i]) & 0xFFFFu;
    }
    return (uint16_t)s;
}

static inline uint32_t com_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/*
 * Verify a COM file image f[0..len).
 * Returns 0 when the file is a loadable COM; otherwise:
 *   -1 too short (len < 16, or f == NULL)
 *   -2 bad magic
 *   -3 bad version
 *   -4 length mismatch (len != 16 + declared payload length)
 *   -5 payload BSD sum mismatch
 *   -6 load address nonzero
 *   -7 reset-vector check failed
 * On success *payload_len_out (when non-NULL) receives the payload
 * length; on failure it is set to 0.
 */
static inline int com_verify(const uint8_t *f, uint32_t len,
                             uint32_t *payload_len_out)
{
    uint32_t plen, load, ssp, pc;
    uint16_t psum;

    if (payload_len_out != NULL)
        *payload_len_out = 0;
    if (f == NULL || len < COM_HEADER_LEN)
        return -1;
    if (f[0] != 'M' || f[1] != '6' || f[2] != '8' || f[3] != 'K')
        return -2;
    if (f[10] != COM_VERSION)
        return -3;
    plen = com_be32(f + 4);
    if (plen != len - COM_HEADER_LEN)
        return -4;
    psum = (uint16_t)(((uint16_t)f[8] << 8) | (uint16_t)f[9]);
    if (com_bsd_sum(f + COM_HEADER_LEN, plen) != psum)
        return -5;
    load = com_be32(f + 12);
    if (load != 0)
        return -6;
    if (plen < 8u)
        return -7;
    ssp = com_be32(f + COM_HEADER_LEN);
    pc = com_be32(f + COM_HEADER_LEN + 4);
    if (ssp == 0 || ssp > COM_SSP_MAX || (ssp & 1u) != 0)
        return -7;
    if ((pc & 1u) != 0 || pc >= plen)
        return -7;
    if (payload_len_out != NULL)
        *payload_len_out = plen;
    return 0;
}

#endif /* COM_VERIFY_H */
