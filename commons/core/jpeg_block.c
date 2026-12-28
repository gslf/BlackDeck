/* BlackDeck - JPEG decoder: one 8x8 block, from compressed bits to samples.
 *
 * The entropy-coded part of a JPEG is a bit stream of Huffman codes. For each
 * block it holds the DC coefficient (as a difference from the previous block
 * of the same component) and then run-length coded AC coefficients in zigzag
 * order. jpeg_block() reads one block, multiplies the coefficients by the
 * quantization table and runs the inverse DCT to get 8x8 samples, or fewer
 * when the picture is being scaled down.
 *
 * The decoder is written to survive damaged files: every table index is
 * checked and coefficients are clamped so the fixed-point IDCT cannot overflow. */
#include "core/jpeg_i.h"

#define COEF_MAX 2047                        /* dequantized coefficients are clamped to +/- this */

/* Position in the 8x8 block of the k-th coefficient of the stream. */
static const uint8_t zigzag[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21,
    28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61,
    54, 47, 55, 62, 63
};

/* ------------------------------------------------------------- bit reader */

/* Top up the bit buffer to more than 24 valid bits. In the compressed data a
 * 0xFF byte is always followed by 0x00 (a literal 0xFF) or by a marker; once a
 * marker has been met it is remembered in j->marker and the reader delivers
 * zero bits from then on. The end of the input counts as an EOI marker. */
static void fill(jpeg_t *j)
{
    while (j->nbits <= 24) {
        int c = 0;
        if (!j->marker) {
            c = jpeg_getbyte(j);
            if (c < 0) {
                j->marker = M_EOI;
                c = 0;
            } else if (c == 0xFF) {
                int d = jpeg_getbyte(j);
                while (d == 0xFF)             /* fill bytes before a marker */
                    d = jpeg_getbyte(j);
                if (d == 0) {
                    c = 0xFF;                 /* stuffed zero: a data byte of 0xFF */
                } else {
                    j->marker = d < 0 ? M_EOI : d;    /* feed zeros past a marker */
                    c = 0;
                }
            }
        }
        j->bits |= (uint32_t)c << (24 - j->nbits);
        j->nbits += 8;
    }
}

/* The next n bits (1..16) of the stream, without consuming them. */
static inline int peek(jpeg_t *j, int n)
{
    if (j->nbits < n)
        fill(j);
    return (int)(j->bits >> (32 - n));
}

/* Consume n bits. */
static inline void drop(jpeg_t *j, int n)
{
    j->bits <<= n;
    j->nbits -= n;
}

/* Read n bits (0..16) as an unsigned number. */
static inline int getbits(jpeg_t *j, int n)
{
    if (!n)
        return 0;
    int v = peek(j, n);
    drop(j, n);
    return v;
}

/* Turn the n-bit field v into the signed coefficient it encodes (the EXTEND
 * procedure of the standard): the lower half of the range stands for the
 * negative values. */
static inline int extend(int v, int n)
{
    return v < (1 << (n - 1)) ? v - (1 << n) + 1 : v;
}

/* ---------------------------------------------------------------- huffman */

/* See jpeg_i.h. Codes are assigned in increasing order, shortest first
 * (canonical Huffman code); the ones of up to JPEG_FAST_BITS bits are also
 * entered in the direct lookup table, once for every value of the bits that
 * may follow them. */
bool jpeg_huff_build(huff_t *h, const uint8_t *bits, const uint8_t *vals, int nvals)
{
    int code = 0, k = 0;                      /* next code to assign; number of symbols placed */
    memset(h, 0, sizeof *h);
    for (int l = 1; l <= 16; l++) {
        h->valoff[l] = k - code;
        for (int i = 0; i < bits[l - 1]; i++, code++, k++) {
            if (k >= nvals || k >= 256 || code >= (1 << l))
                return false;
            h->vals[k] = vals[k];
            if (l <= JPEG_FAST_BITS) {
                for (int f = 0; f < (1 << (JPEG_FAST_BITS - l)); f++)
                    h->fast[(code << (JPEG_FAST_BITS - l)) + f] = (uint16_t)((l << 8) | vals[k]);
            }
        }
        h->maxcode[l] = bits[l - 1] ? code - 1 : -1;
        code <<= 1;
    }
    h->ok = true;
    return true;
}

/* Decode one Huffman symbol from the bit stream. Returns the symbol (0..255),
 * or -1 with j->err set if the bits match no code. */
static int huff_decode(jpeg_t *j, const huff_t *h)
{
    int v = peek(j, 16);
    int e = h->fast[v >> (16 - JPEG_FAST_BITS)];
    if (e) {                                  /* short code: length and symbol straight from the table */
        drop(j, e >> 8);
        return e & 0xFF;
    }
    for (int l = JPEG_FAST_BITS + 1; l <= 16; l++) {
        int code = v >> (16 - l);
        if (code <= h->maxcode[l]) {
            int idx = h->valoff[l] + code;
            drop(j, l);
            if (idx < 0 || idx > 255)
                break;
            return h->vals[idx];
        }
    }
    j->err = JPEG_ERR_FORMAT;
    return -1;
}

/* ------------------------------------------------------------------- idct */
/* Integer inverse DCT, the classic two-pass fixed-point algorithm (as in the
 * MPEG reference decoder): rows first, then columns.
 * Wn = 2048 * sqrt(2) * cos(n * pi / 16). */
#define W1 2841
#define W2 2676
#define W3 2408
#define W5 1609
#define W6 1108
#define W7 565

/* 181/256 = 1/sqrt(2); unsigned multiply so damaged data can only wrap, never trap */
#define M181(v) ((int)(181u * (unsigned)(v) + 128u) >> 8)

/* First pass: transform one row of 8 coefficients in place. The results keep
 * 3 extra bits of precision for the second pass. */
static void idct_row(int *b)
{
    int x0, x1, x2, x3, x4, x5, x6, x7, x8;
    if (!(b[1] | b[2] | b[3] | b[4] | b[5] | b[6] | b[7])) {      /* DC only: a constant row */
        b[0] = b[1] = b[2] = b[3] = b[4] = b[5] = b[6] = b[7] = b[0] * 8;
        return;
    }
    x1 = b[4] * 2048;
    x2 = b[6];
    x3 = b[2];
    x4 = b[1];
    x5 = b[7];
    x6 = b[5];
    x7 = b[3];
    x0 = b[0] * 2048 + 128;                   /* + 128: rounding for the final >> 8 */
    /* odd part */
    x8 = W7 * (x4 + x5);
    x4 = x8 + (W1 - W7) * x4;
    x5 = x8 - (W1 + W7) * x5;
    x8 = W3 * (x6 + x7);
    x6 = x8 - (W3 - W5) * x6;
    x7 = x8 - (W3 + W5) * x7;
    /* even part */
    x8 = x0 + x1;
    x0 -= x1;
    x1 = W6 * (x3 + x2);
    x2 = x1 - (W2 + W6) * x2;
    x3 = x1 + (W2 - W6) * x3;
    /* butterflies */
    x1 = x4 + x6;
    x4 -= x6;
    x6 = x5 + x7;
    x5 -= x7;
    x7 = x8 + x3;
    x8 -= x3;
    x3 = x0 + x2;
    x0 -= x2;
    x2 = M181(x4 + x5);
    x4 = M181(x4 - x5);
    /* output */
    b[0] = (x7 + x1) >> 8;
    b[1] = (x3 + x2) >> 8;
    b[2] = (x0 + x4) >> 8;
    b[3] = (x8 + x6) >> 8;
    b[4] = (x8 - x6) >> 8;
    b[5] = (x0 - x4) >> 8;
    b[6] = (x3 - x2) >> 8;
    b[7] = (x7 - x1) >> 8;
}

/* Second pass: transform one column (b[0], b[8], ... b[56]) of the row-pass
 * results and store the 8 samples, level-shifted to 0..255, in out[0],
 * out[stride], ... */
static void idct_col(const int *b, uint8_t *out, int stride)
{
    int x0, x1, x2, x3, x4, x5, x6, x7, x8;
    if (!(b[8] | b[16] | b[24] | b[32] | b[40] | b[48] | b[56])) {    /* DC only: a constant column */
        uint8_t v = jpeg_clip8(((b[0] + 32) >> 6) + 128);
        for (int i = 0; i < 8; i++, out += stride)
            *out = v;
        return;
    }
    x1 = b[32] * 256;
    x2 = b[48];
    x3 = b[16];
    x4 = b[8];
    x5 = b[56];
    x6 = b[40];
    x7 = b[24];
    x0 = b[0] * 256 + 8192;                   /* + 8192: rounding for the final >> 14 */
    /* odd part */
    x8 = W7 * (x4 + x5) + 4;
    x4 = (x8 + (W1 - W7) * x4) >> 3;
    x5 = (x8 - (W1 + W7) * x5) >> 3;
    x8 = W3 * (x6 + x7) + 4;
    x6 = (x8 - (W3 - W5) * x6) >> 3;
    x7 = (x8 - (W3 + W5) * x7) >> 3;
    /* even part */
    x8 = x0 + x1;
    x0 -= x1;
    x1 = W6 * (x3 + x2) + 4;
    x2 = (x1 - (W2 + W6) * x2) >> 3;
    x3 = (x1 + (W2 - W6) * x3) >> 3;
    /* butterflies */
    x1 = x4 + x6;
    x4 -= x6;
    x6 = x5 + x7;
    x5 -= x7;
    x7 = x8 + x3;
    x8 -= x3;
    x3 = x0 + x2;
    x0 -= x2;
    x2 = M181(x4 + x5);
    x4 = M181(x4 - x5);
    /* output: + 128 turns the signed samples into 0..255 */
    *out = jpeg_clip8(((x7 + x1) >> 14) + 128);
    out += stride;
    *out = jpeg_clip8(((x3 + x2) >> 14) + 128);
    out += stride;
    *out = jpeg_clip8(((x0 + x4) >> 14) + 128);
    out += stride;
    *out = jpeg_clip8(((x8 + x6) >> 14) + 128);
    out += stride;
    *out = jpeg_clip8(((x8 - x6) >> 14) + 128);
    out += stride;
    *out = jpeg_clip8(((x0 - x4) >> 14) + 128);
    out += stride;
    *out = jpeg_clip8(((x3 - x2) >> 14) + 128);
    out += stride;
    *out = jpeg_clip8(((x7 - x1) >> 14) + 128);
}

/* ------------------------------------------------------------------ block */

/* decode one 8x8 block into out (bs x bs samples, bs = 8 >> shift).
 * shift 0 gives the full block; shift 1 and 2 decode it fully and average
 * 2x2 or 4x4 samples; shift 3 needs only the DC coefficient, the average of
 * the block, so the AC coefficients are read (to stay in step) and dropped. */
bool jpeg_block(jpeg_t *j, int ci, int shift, uint8_t *out, int stride)
{
    int blk[64];                              /* dequantized coefficients, in natural (row) order */
    const huff_t *dc = &j->ht[j->c[ci].td], *ac = &j->ht[2 + j->c[ci].ta];
    const uint16_t *q = j->qt[j->c[ci].tq];

    /* DC: a symbol giving the size in bits of the difference, then the difference */
    int t = huff_decode(j, dc);
    if (t < 0 || t > 15) {
        j->err = JPEG_ERR_FORMAT;
        return false;
    }
    int diff = t ? extend(getbits(j, t), t) : 0;
    /* corrupt streams may push coefficients far out of range: clamp so the
     * fixed-point IDCT below can never overflow */
    j->c[ci].pred = j->c[ci].pred + diff;
    if (j->c[ci].pred > 4095)
        j->c[ci].pred = 4095;
    if (j->c[ci].pred < -4096)
        j->c[ci].pred = -4096;
    int dcv = j->c[ci].pred * q[0];
    if (dcv > COEF_MAX)
        dcv = COEF_MAX;
    if (dcv < -COEF_MAX)
        dcv = -COEF_MAX;
    if (shift < 3) {
        memset(blk, 0, sizeof blk);
        blk[0] = dcv;
    }

    /* AC: each symbol is (run of zeros << 4) | size of the coefficient that follows */
    for (int k = 1; k < 64; ) {
        int rs = huff_decode(j, ac);
        if (rs < 0)
            return false;
        int r = rs >> 4, s = rs & 15;
        if (!s) {
            if (r < 15)                       /* end of block: the rest is zero */
                break;
            k += 16;                          /* ZRL: sixteen zeros */
            continue;
        }
        k += r;
        if (k > 63) {
            j->err = JPEG_ERR_FORMAT;
            return false;
        }
        int v = extend(getbits(j, s), s);
        if (shift < 3) {
            v *= q[k];
            blk[zigzag[k]] = v > COEF_MAX ? COEF_MAX : v < -COEF_MAX ? -COEF_MAX : v;
        }
        k++;
    }

    if (shift == 3) {                         /* 1/8: one sample, straight from the DC */
        out[0] = jpeg_clip8(((dcv + 4) >> 3) + 128);
        return true;
    }
    uint8_t px[64];                           /* full-size block, when it has to be averaged down */
    for (int i = 0; i < 8; i++)
        idct_row(blk + i * 8);
    if (shift == 0) {
        for (int i = 0; i < 8; i++)
            idct_col(blk + i, out + i, stride);
        return true;
    }
    for (int i = 0; i < 8; i++)
        idct_col(blk + i, px + i, 8);
    int n = 1 << shift, bs = 8 >> shift;      /* average n x n samples into each of the bs x bs outputs */
    for (int y = 0; y < bs; y++) {
        for (int x = 0; x < bs; x++) {
            int sum = 0;
            for (int yy = 0; yy < n; yy++) {
                for (int xx = 0; xx < n; xx++)
                    sum += px[(y * n + yy) * 8 + x * n + xx];
            }
            out[y * stride + x] = (uint8_t)(sum >> (2 * shift));
        }
    }
    return true;
}
