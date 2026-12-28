/* BlackDeck - baseline JPEG decoder, streaming, RGB565 output.
 *
 * Usage: jpeg_open() reads the headers and reports the image size;
 * jpeg_decode() then decodes the picture, optionally scaled down, handing the
 * pixels to a callback one block (MCU) at a time; jpeg_close() frees the
 * decoder. The input comes from a read callback, so the file never has to be
 * in memory, and the decoder keeps no image buffer of its own. An opened
 * stream can be decoded once. */
#ifndef JPEG_H
#define JPEG_H
#include "core/bd.h"

/* Results. JPEG_ERR_FORMAT: not a JPEG, or damaged. JPEG_ERR_PROGRESSIVE and
 * JPEG_ERR_UNSUPPORTED: a valid JPEG of a kind this decoder does not handle.
 * JPEG_ABORT: the output callback asked to stop. */
enum { JPEG_OK, JPEG_ERR_FORMAT, JPEG_ERR_PROGRESSIVE, JPEG_ERR_UNSUPPORTED, JPEG_ERR_MEM, JPEG_ABORT };

typedef struct jpeg jpeg_t;

/* Input callback: read up to n bytes of the file into buf. */
typedef int  (*jpeg_read_fn)(void *user, uint8_t *buf, int n);          /* bytes read, <=0 at end */

/* one MCU of pixels at (x,y) in the (scaled) image; return false to stop early.
 * px holds h rows of w RGB565 pixels, `stride` pixels apart. */
typedef bool (*jpeg_out_fn)(void *user, int x, int y, int w, int h, const uint16_t *px, int stride);

/* Open a stream: *w and *h receive the full image size. Returns NULL on
 * failure, with the reason (a JPEG_ERR_ value) in *err, which may be NULL. */
jpeg_t *jpeg_open(jpeg_read_fn rd, void *user, int *w, int *h, int *err);   /* parses headers */

/* Decode the image at 1/1, 1/2, 1/4 or 1/8 of its size (sizes round up).
 * Returns JPEG_OK, JPEG_ABORT or an error. */
int  jpeg_decode(jpeg_t *j, int shift, jpeg_out_fn out, void *ouser);       /* shift 0..3 = 1/1..1/8 */

/* Free the decoder. */
void jpeg_close(jpeg_t *j);
#endif
