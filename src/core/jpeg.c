/* BlackDeck - small baseline JPEG decoder (written for this firmware).
 * Huffman, 8-bit, grayscale or YCbCr with 1x1/2x1/1x2/2x2 luma sampling,
 * restart markers, default MJPEG Huffman tables, 1/2 1/4 1/8 downscaling.
 * Streams MCU by MCU: ~9 KB of state, no frame buffer of its own.
 *
 * This file is the outer layer: it parses the header segments (jpeg_open)
 * and walks the image one MCU at a time, converting each to RGB565 for the
 * caller (jpeg_decode). An MCU ("minimum coded unit") is the smallest group
 * of blocks holding all the components: 8x8 pixels without chroma
 * subsampling, up to 16x16 with it. Decoding the individual 8x8 blocks is in
 * jpeg_block.c; the picture viewer and the MJPEG video player are the users. */
#include "core/jpeg_i.h"

#define MAX_HEADER_SEGMENTS 512              /* give up on files with more marker segments before the scan */
#define MCU_MAX_SIDE 16                      /* an MCU is at most 16x16 pixels */

/* standard tables (ITU T.81 Annex K) for MJPEG streams that omit DHT.
 * Index 0 = luminance, 1 = chrominance. *_bits: number of codes of each
 * length 1..16; *_vals: the symbols in code order. */
static const uint8_t std_dc_bits[2][16] = {
    { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 }, { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 } };
static const uint8_t std_ac_bits[2][16] = {
    { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d }, { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 } };
static const uint8_t std_ac_vals[2][162] = { {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71,
    0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
    0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
    0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83,
    0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
    0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
    0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa
}, {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22,
    0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
    0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36,
    0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
    0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
    0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
    0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
    0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
    0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa
} };

/* ------------------------------------------------------------------ input */

/* Read a big-endian 16-bit number; -1 at the end of the data. */
static int get16(jpeg_t *j)
{
    int a = jpeg_getbyte(j), b = jpeg_getbyte(j);
    return (a < 0 || b < 0) ? -1 : (a << 8) | b;
}

/* Skip n bytes of input (or what is left of it). */
static void skip(jpeg_t *j, int n)
{
    while (n-- > 0 && jpeg_getbyte(j) >= 0) {}
}

/* ---------------------------------------------------------------- headers */
/* Each read_xxx() parses the payload of one marker segment, `len` bytes long
 * (the length field itself not counted), and returns false if it is malformed
 * or not supported; j->err may then say which. */

/* DQT: one or more quantization tables, 64 values each, 8 or 16 bits wide. */
static bool read_dqt(jpeg_t *j, int len)
{
    while (len > 0) {
        int pq = jpeg_getbyte(j);             /* precision (high nibble) and table number (low nibble) */
        if (pq < 0 || (pq & 15) > 3)
            return false;
        int prec = pq >> 4, t = pq & 15;
        for (int i = 0; i < 64; i++) {
            int v = prec ? get16(j) : jpeg_getbyte(j);
            if (v < 0)
                return false;
            j->qt[t][i] = (uint16_t)v;        /* kept in zigzag order */
        }
        j->qt_ok[t] = true;
        len -= 65 + (prec ? 64 : 0);
    }
    return len == 0;
}

/* DHT: one or more Huffman tables: 16 code-length counts, then the symbols. */
static bool read_dht(jpeg_t *j, int len)
{
    while (len > 0) {
        uint8_t bits[16], vals[256];
        int tc = jpeg_getbyte(j), n = 0;      /* class (0 = DC, 1 = AC) << 4 | table number; symbol count */
        if (tc < 0 || (tc >> 4) > 1 || (tc & 15) > 1)
            return false;
        for (int i = 0; i < 16; i++) {
            int b = jpeg_getbyte(j);
            if (b < 0)
                return false;
            bits[i] = (uint8_t)b;
            n += b;
        }
        if (n > 256)
            return false;
        for (int i = 0; i < n; i++) {
            int b = jpeg_getbyte(j);
            if (b < 0)
                return false;
            vals[i] = (uint8_t)b;
        }
        if (!jpeg_huff_build(&j->ht[(tc >> 4) * 2 + (tc & 15)], bits, vals, n))
            return false;
        len -= 17 + n;
    }
    return len == 0;
}

/* SOF0/SOF1, the frame header: sample precision, image size and, for each
 * component, its id, sampling factors and quantization table. */
static bool read_sof(jpeg_t *j, int len)
{
    if (jpeg_getbyte(j) != 8) {               /* only 8 bits per sample */
        j->err = JPEG_ERR_UNSUPPORTED;
        return false;
    }
    j->h = get16(j);
    j->w = get16(j);
    j->ncomp = jpeg_getbyte(j);
    if (j->w <= 0 || j->h <= 0 || (j->ncomp != 1 && j->ncomp != 3) || len != 6 + 3 * j->ncomp) {
        j->err = j->ncomp == 4 ? JPEG_ERR_UNSUPPORTED : JPEG_ERR_FORMAT;      /* 4 components: CMYK */
        return false;
    }
    for (int i = 0; i < j->ncomp; i++) {
        int id = jpeg_getbyte(j), hv = jpeg_getbyte(j), tq = jpeg_getbyte(j);
        if (id < 0 || hv < 0 || tq < 0 || tq > 3)
            return false;
        j->c[i].id = (uint8_t)id;
        j->c[i].h = (uint8_t)(hv >> 4);
        j->c[i].v = (uint8_t)(hv & 15);
        j->c[i].tq = (uint8_t)tq;
    }
    if (j->ncomp == 1)                        /* a single component is never subsampled */
        j->c[0].h = j->c[0].v = 1;
    j->hmax = j->c[0].h;                      /* luma defines the MCU */
    j->vmax = j->c[0].v;
    if (j->hmax < 1 || j->hmax > 2 || j->vmax < 1 || j->vmax > 2) {
        j->err = JPEG_ERR_UNSUPPORTED;
        return false;
    }
    for (int i = 1; i < j->ncomp; i++) {      /* chroma may be subsampled, never finer than luma */
        if (j->c[i].h < 1 || j->c[i].h > j->hmax || j->c[i].v < 1 || j->c[i].v > j->vmax) {
            j->err = JPEG_ERR_UNSUPPORTED;
            return false;
        }
    }
    return true;
}

/* SOS, the scan header: which Huffman tables each component uses. Only a
 * single scan with all the components, in frame order, is accepted. Tables
 * the file did not define are filled in with the standard ones. */
static bool read_sos(jpeg_t *j, int len)
{
    int n = jpeg_getbyte(j);
    if (n != j->ncomp || len != 4 + 2 * n) {
        j->err = JPEG_ERR_UNSUPPORTED;
        return false;
    }
    for (int i = 0; i < n; i++) {
        int id = jpeg_getbyte(j), t = jpeg_getbyte(j);    /* t: DC table << 4 | AC table */
        if (id != j->c[i].id || t < 0 || (t >> 4) > 1 || (t & 15) > 1) {
            j->err = JPEG_ERR_UNSUPPORTED;
            return false;
        }
        j->c[i].td = (uint8_t)(t >> 4);
        j->c[i].ta = (uint8_t)(t & 15);
        if (!j->qt_ok[j->c[i].tq])
            return false;
        if (!j->ht[j->c[i].td].ok) {
            static const uint8_t dcv[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
            jpeg_huff_build(&j->ht[j->c[i].td], std_dc_bits[j->c[i].td], dcv, 12);
        }
        if (!j->ht[2 + j->c[i].ta].ok)
            jpeg_huff_build(&j->ht[2 + j->c[i].ta], std_ac_bits[j->c[i].ta], std_ac_vals[j->c[i].ta], 162);
    }
    skip(j, 3);                               /* spectral selection and approximation: fixed in baseline */
    return true;
}

/* Create a decoder and read the stream up to the start of the compressed data.
 * On success *w and *h hold the image size and the decoder is ready for
 * jpeg_decode(). On failure returns NULL and stores the reason in *err (if
 * not NULL). */
jpeg_t *jpeg_open(jpeg_read_fn rd, void *user, int *w, int *h, int *err)
{
    jpeg_t *j = calloc(1, sizeof *j);
    int e = JPEG_ERR_MEM;                     /* what to report if we fail from here */
    bool sof = false;                         /* a frame header has been read */
    if (!j)
        goto fail;
    j->rd = rd;
    j->user = user;
    e = JPEG_ERR_FORMAT;
    if (jpeg_getbyte(j) != 0xFF || jpeg_getbyte(j) != M_SOI)
        goto fail;
    for (int guard = 0; guard < MAX_HEADER_SEGMENTS; guard++) {
        /* find the next marker: 0xFF (possibly repeated) and a non-zero byte */
        int c = jpeg_getbyte(j);
        if (c < 0)
            goto fail;
        if (c != 0xFF)
            continue;
        while (c == 0xFF)
            c = jpeg_getbyte(j);
        if (c <= 0)
            continue;
        if (c == M_SOI || (c >= M_RST0 && c <= M_RST7) || c == M_TEM)     /* markers without a payload */
            continue;
        if (c == M_EOI)
            goto fail;
        int len = get16(j) - 2;               /* payload length: the field counts itself */
        if (len < 0)
            goto fail;
        bool ok = true;
        if (c == M_DQT) {
            ok = read_dqt(j, len);
        } else if (c == M_DHT) {
            ok = read_dht(j, len);
        } else if (c == M_SOF0 || c == M_SOF1) {
            ok = !sof && read_sof(j, len);
            sof = ok;
        } else if (c == M_SOF2 || (c >= 0xC5 && c <= M_SOF15 && c != M_JPG && c != M_DAC)) {
            /* the other frame types: progressive, lossless, arithmetic coding */
            e = c == M_SOF2 ? JPEG_ERR_PROGRESSIVE : JPEG_ERR_UNSUPPORTED;
            goto fail;
        } else if (c == M_DRI) {
            if (len != 2)
                goto fail;
            j->restart = get16(j);
        } else if (c == M_SOS) {
            if (!sof || !read_sos(j, len)) {
                if (j->err)
                    e = j->err;
                goto fail;
            }
            *w = j->w;
            *h = j->h;
            if (err)
                *err = JPEG_OK;
            return j;
        } else {
            skip(j, len);                     /* APPn, COM and anything else we do not need */
        }
        if (!ok) {
            if (j->err)
                e = j->err;
            goto fail;
        }
    }
fail:
    free(j);
    if (err)
        *err = e;
    return NULL;
}

/* ----------------------------------------------------------------- decode */

/* Handle a restart point: every `restart` MCUs the stream holds an RSTn
 * marker, after which the bit stream starts on a byte boundary and the DC
 * predictors start from zero again. */
static void restart(jpeg_t *j)
{
    j->bits = 0;
    j->nbits = 0;
    if (!j->marker) {                         /* the reader has not reached the RSTn yet */
        int c;
        while ((c = jpeg_getbyte(j)) >= 0) {
            if (c != 0xFF)
                continue;
            do
                c = jpeg_getbyte(j);
            while (c == 0xFF);
            if (c > 0) {
                j->marker = c;
                break;
            }
            if (c < 0)
                break;
        }
        if (c < 0)
            j->marker = M_EOI;
    }
    if (j->marker >= M_RST0 && j->marker <= M_RST7)
        j->marker = 0;                        /* consumed: data follows. Any other marker stays (end of data) */
    for (int i = 0; i < 3; i++)
        j->c[i].pred = 0;
}

/* Decode the whole image, scaled by 1 / 2^shift (shift is clamped to 0..3).
 * For every MCU, `out` is called with its pixels in RGB565 and its position
 * in the scaled image; MCUs on the right and bottom edges are clipped to the
 * image size. Returns JPEG_OK, JPEG_ABORT if `out` returned false, or the
 * error that stopped the decoding (the MCUs before it have been delivered). */
int jpeg_decode(jpeg_t *j, int shift, jpeg_out_fn out, void *ouser)
{
    uint8_t pl[3][MCU_MAX_SIDE * MCU_MAX_SIDE];   /* per-component samples of one MCU */
    uint16_t px[MCU_MAX_SIDE * MCU_MAX_SIDE];     /* the MCU converted to RGB565 */
    if (shift < 0)
        shift = 0;
    if (shift > 3)
        shift = 3;
    int bs = 8 >> shift;                                  /* side of a decoded block, in samples */
    int mw = bs * j->hmax, mh = bs * j->vmax;             /* size of a decoded MCU, in pixels */
    int mcux = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);  /* MCUs across and down, rounded up */
    int mcuy = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
    int ow = (j->w + (1 << shift) - 1) >> shift;          /* size of the scaled image, rounded up */
    int oh = (j->h + (1 << shift) - 1) >> shift;
    int count = 0;                                        /* MCUs decoded so far */
    int plane_w[3], sx[3], sy[3];
    for (int i = 0; i < j->ncomp; i++) {
        plane_w[i] = bs * j->c[i].h;          /* row stride of the component plane */
        sx[i] = j->c[i].h < j->hmax;          /* 1 if the component is subsampled 2:1 across / down: */
        sy[i] = j->c[i].v < j->vmax;          /* the shift from pixel to sample coordinates */
    }
    for (int my = 0; my < mcuy; my++) {
        for (int mx = 0; mx < mcux; mx++) {
            if (j->restart && count && count % j->restart == 0)
                restart(j);
            count++;

            /* the blocks of an MCU: for each component, v rows of h blocks */
            for (int i = 0; i < j->ncomp; i++) {
                for (int v = 0; v < j->c[i].v; v++) {
                    for (int h = 0; h < j->c[i].h; h++) {
                        if (!jpeg_block(j, i, shift, pl[i] + v * bs * plane_w[i] + h * bs, plane_w[i]))
                            return j->err ? j->err : JPEG_ERR_FORMAT;
                    }
                }
            }

            int x0 = mx * mw, y0 = my * mh;                       /* position in the scaled image */
            int cw = MIN(mw, ow - x0), ch = MIN(mh, oh - y0);     /* part of the MCU inside the image */
            if (cw <= 0 || ch <= 0)
                continue;
            for (int y = 0; y < ch; y++) {
                for (int x = 0; x < cw; x++) {
                    int Y = pl[0][y * mw + x], r = Y, g = Y, b = Y;
                    if (j->ncomp == 3) {
                        /* YCbCr -> RGB (JFIF / BT.601), coefficients scaled by 256:
                         * 1.402, 0.344, 0.714, 1.772 */
                        int u = pl[1][(y >> sy[1]) * plane_w[1] + (x >> sx[1])] - 128;
                        int v = pl[2][(y >> sy[2]) * plane_w[2] + (x >> sx[2])] - 128;
                        r = jpeg_clip8(Y + ((v * 359) >> 8));
                        g = jpeg_clip8(Y - ((u * 88 + v * 183) >> 8));
                        b = jpeg_clip8(Y + ((u * 454) >> 8));
                    }
                    px[y * mw + x] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
                }
            }
            if (!out(ouser, x0, y0, cw, ch, px, mw))
                return JPEG_ABORT;
        }
    }
    return JPEG_OK;
}

/* Free a decoder returned by jpeg_open(). */
void jpeg_close(jpeg_t *j)
{
    free(j);
}
