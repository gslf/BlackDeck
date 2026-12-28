/* BlackDeck - Meshtastic module: protobuf encoding, the subset the protocol needs.
 *
 * Reader: mt_pb_next() walks the fields of a message one at a time; nested messages are read by
 * pointing a second reader at a length-delimited field. Writer: the mt_pbw_*() functions append
 * fields to a fixed buffer and remember an overflow instead of failing one by one; a nested message
 * is written in place between mt_pbw_open() and mt_pbw_close().
 *
 * A field starts with a varint key = field number << 3 | wire type (MT_WT_*). */
#include "mesh/meshtastic/mt_i.h"

#define PB_VARINT_MAX 10                     /* a 64-bit varint takes at most 10 bytes */
#define PB_LEN_1BYTE  0x7F                   /* longest content whose length fits a 1-byte varint */
#define PB_LEN_2BYTE  0x3FFF                 /* ... and a 2-byte varint */

/* Read a varint. False if the message ends inside it or it is longer than 10 bytes. */
bool mt_pb_varint(mt_pbr_t *r, uint64_t *out)
{
    uint64_t v = 0;
    for (int i = 0; i < PB_VARINT_MAX; i++) {
        if (r->p >= r->end)
            return false;
        uint8_t b = *r->p++;
        v |= (uint64_t)(b & 0x7F) << (7 * i);
        if (!(b & 0x80)) {                   /* top bit clear: last byte */
            *out = v;
            return true;
        }
    }
    return false;
}

/* Read the next field into *f.
 * Returns 1: a field was read, 0: clean end of the message, -1: malformed. */
int mt_pb_next(mt_pbr_t *r, mt_pbf_t *f)
{
    uint64_t key;
    if (r->p >= r->end)
        return 0;
    if (!mt_pb_varint(r, &key) || key >> 32)
        return -1;
    f->field = (uint32_t)(key >> 3);
    f->wt = (int)(key & 7);
    f->val = 0;
    f->data = NULL;
    f->len = 0;
    if (!f->field)
        return -1;
    size_t left = (size_t)(r->end - r->p);
    switch (f->wt) {
    case MT_WT_VARINT:
        return mt_pb_varint(r, &f->val) ? 1 : -1;
    case MT_WT_FIXED64:
        if (left < 8)
            return -1;
        f->val = (uint64_t)mt_get32(r->p) | (uint64_t)mt_get32(r->p + 4) << 32;
        r->p += 8;
        return 1;
    case MT_WT_BYTES: {
        uint64_t n;
        if (!mt_pb_varint(r, &n))
            return -1;
        if (n > (uint64_t)(r->end - r->p))
            return -1;
        f->data = r->p;
        f->len = (uint32_t)n;
        r->p += n;
        return 1;
    }
    case MT_WT_FIXED32:
        if (left < 4)
            return -1;
        f->val = mt_get32(r->p);
        r->p += 4;
        return 1;
    default:
        return -1;                           /* groups and reserved wire types */
    }
}

/* Append one raw byte, or note the overflow. */
void mt_pbw_byte(mt_pbw_t *w, uint8_t b)
{
    if (w->n < w->cap)
        w->p[w->n++] = b;
    else
        w->ovf = true;
}

/* Append a raw varint (no key). */
void mt_pbw_varint(mt_pbw_t *w, uint64_t v)
{
    while (v >= 0x80) {
        mt_pbw_byte(w, (uint8_t)(v | 0x80));
        v >>= 7;
    }
    mt_pbw_byte(w, (uint8_t)v);
}

/* Append a varint field (uint32, bool, enum; a negative int32 is passed sign-extended to 64 bits). */
void mt_pbw_u(mt_pbw_t *w, uint32_t field, uint64_t v)
{
    mt_pbw_varint(w, (uint64_t)field << 3);
    mt_pbw_varint(w, v);
}

/* Append a fixed32 field. */
void mt_pbw_f32(mt_pbw_t *w, uint32_t field, uint32_t v)
{
    mt_pbw_varint(w, (uint64_t)field << 3 | MT_WT_FIXED32);
    for (int i = 0; i < 4; i++)
        mt_pbw_byte(w, (uint8_t)(v >> (8 * i)));
}

/* Append a float field (fixed32 holding the IEEE 754 bits). */
void mt_pbw_float(mt_pbw_t *w, uint32_t field, float v)
{
    uint32_t u;
    memcpy(&u, &v, 4);
    mt_pbw_f32(w, field, u);
}

/* Append a length-delimited field (bytes, string, nested message). */
void mt_pbw_bytes(mt_pbw_t *w, uint32_t field, const void *d, size_t n)
{
    mt_pbw_varint(w, (uint64_t)field << 3 | MT_WT_BYTES);
    mt_pbw_varint(w, n);
    for (size_t i = 0; i < n; i++)
        mt_pbw_byte(w, ((const uint8_t *)d)[i]);
}

/* Append a string field; an empty string is left out, as proto3 does. */
void mt_pbw_str(mt_pbw_t *w, uint32_t field, const char *s)
{
    if (s && s[0])
        mt_pbw_bytes(w, field, s, strlen(s));
}

/* Start a nested message in field `field`: writes the key and one byte for the length, to be
 * filled in by mt_pbw_close(). Returns the mark to pass to it. */
int mt_pbw_open(mt_pbw_t *w, uint32_t field)
{
    mt_pbw_varint(w, (uint64_t)field << 3 | MT_WT_BYTES);
    int mark = w->n;
    mt_pbw_byte(w, 0);
    return mark;
}

/* Finish the nested message started at `mark`: store its length, moving the content up by one
 * byte when the length needs a 2-byte varint. Longer content (16 KiB) counts as an overflow. */
void mt_pbw_close(mt_pbw_t *w, int mark)
{
    if (w->ovf)
        return;
    int len = w->n - mark - 1;
    if (len <= PB_LEN_1BYTE) {
        w->p[mark] = (uint8_t)len;
        return;
    }
    if (len > PB_LEN_2BYTE || w->n >= w->cap) {
        w->ovf = true;
        return;
    }
    memmove(w->p + mark + 2, w->p + mark + 1, (size_t)len);
    w->p[mark] = (uint8_t)(len | 0x80);
    w->p[mark + 1] = (uint8_t)(len >> 7);
    w->n++;
}
