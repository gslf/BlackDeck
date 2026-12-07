/* BlackDeck - JPEG decoder internals, shared by jpeg.c and jpeg_block.c.
 *
 * jpeg.c       reads the headers and drives the decoding, MCU by MCU
 * jpeg_block.c decodes one 8x8 block: bit reader, Huffman, dequantize, IDCT */
#ifndef JPEG_I_H
#define JPEG_I_H
#include "core/jpeg.h"

#define JPEG_FAST_BITS 9                     /* codes up to this long are decoded with one table lookup */

/* JPEG markers (the byte that follows 0xFF) */
enum {
    M_TEM  = 0x01,                           /* temporary use, no payload */
    M_SOF0 = 0xC0,                           /* start of frame: baseline */
    M_SOF1 = 0xC1,                           /* extended sequential (same decoding at 8 bits) */
    M_SOF2 = 0xC2,                           /* progressive: not supported */
    M_DHT  = 0xC4,                           /* Huffman tables */
    M_JPG  = 0xC8,                           /* reserved */
    M_DAC  = 0xCC,                           /* arithmetic coding conditioning */
    M_SOF15 = 0xCF,                          /* last of the start-of-frame range */
    M_RST0 = 0xD0,                           /* restart markers RST0..RST7 */
    M_RST7 = 0xD7,
    M_SOI  = 0xD8,                           /* start of image */
    M_EOI  = 0xD9,                           /* end of image */
    M_SOS  = 0xDA,                           /* start of scan: compressed data follows */
    M_DQT  = 0xDB,                           /* quantization tables */
    M_DRI  = 0xDD,                           /* restart interval */
};

/* A Huffman table in decoding form. Codes of 10..16 bits are found through
 * maxcode/valoff (indexed by code length): a code of length l is valid if it
 * is <= maxcode[l], and its symbol is vals[valoff[l] + code]. */
typedef struct {
    uint16_t fast[1 << JPEG_FAST_BITS];      /* (len << 8) | symbol, 0 = slow path */
    int32_t maxcode[18];
    int32_t valoff[18];
    uint8_t vals[256];                       /* symbols in order of increasing code */
    bool ok;                                 /* the table has been defined */
} huff_t;

/* Decoder state. */
struct jpeg {
    jpeg_read_fn rd;                         /* input callback and its argument */
    void *user;
    uint8_t io[2048];                        /* input buffer: io_len bytes, io_pos consumed */
    int io_pos, io_len;
    uint32_t bits;                           /* bit reader: the next bits, starting from the top bit */
    int nbits;                               /* how many bits of `bits` are valid */
    /* Marker met in the compressed data, 0 = none. Once set, the bit reader
     * supplies zero bits; a restart marker is cleared again at the restart point. */
    int marker;
    int w, h, ncomp;                         /* image size; 1 (grayscale) or 3 (YCbCr) components */
    int hmax, vmax;                          /* luma sampling factors: an MCU is 8*hmax x 8*vmax pixels */
    int restart;                             /* restart interval in MCUs, 0 = none */
    struct {
        uint8_t id;                          /* component id from the frame header */
        uint8_t h, v;                        /* sampling factors: blocks per MCU, across and down */
        uint8_t tq, td, ta;                  /* quantization, DC Huffman and AC Huffman table numbers */
        int pred;                            /* DC predictor: DC value of the previous block */
    } c[3];
    uint16_t qt[4][64];                      /* quantization tables, in zigzag order */
    bool qt_ok[4];
    huff_t ht[4];                            /* 0,1 = DC  2,3 = AC */
    int err;                                 /* first error met (a JPEG_ERR_ value), 0 = none */
};

/* Next byte of the input, refilling the buffer as needed; -1 at the end of the data. */
static inline int jpeg_getbyte(jpeg_t *j)
{
    if (j->io_pos >= j->io_len) {
        j->io_len = j->rd(j->user, j->io, sizeof j->io);
        j->io_pos = 0;
        if (j->io_len <= 0) {
            j->io_len = 0;
            return -1;
        }
    }
    return j->io[j->io_pos++];
}

/* Clamp to 0..255. */
static inline uint8_t jpeg_clip8(int v)
{
    return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
}

/* Build the decoding tables of h from a DHT definition: bits[i] = number of
 * codes of length i+1, vals = the nvals symbols in code order. False if the
 * definition is not a valid prefix code. */
bool jpeg_huff_build(huff_t *h, const uint8_t *bits, const uint8_t *vals, int nvals);

/* Decode the next 8x8 block of component ci from the bit stream into `out`
 * (rows `stride` bytes apart), scaled down by 2^shift: 8 >> shift samples per
 * side. False on a damaged stream, with j->err set. */
bool jpeg_block(jpeg_t *j, int ci, int shift, uint8_t *out, int stride);

#endif
