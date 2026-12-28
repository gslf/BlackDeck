/* decoder accuracy test: jpegtest in.jpg out.raw [shift] -> raw RGB565LE
 *   gcc -O2 -Wall -Icommons -Iflavours/tdeck -o /tmp/jpegtest sim/tests/jpegtest.c commons/core/jpeg.c commons/core/jpeg_block.c */
#include "core/jpeg.h"
static uint16_t *img; static int W, H;
static int rd(void *u, uint8_t *b, int n) { return (int)fread(b, 1, n, u); }
static bool out(void *u, int x, int y, int w, int h, const uint16_t *px, int stride)
{ for (int r = 0; r < h; r++) for (int c = 0; c < w; c++) if (x + c < W && y + r < H) img[(y + r) * W + x + c] = px[r * stride + c]; return true; }
int main(int argc, char **argv)
{
    FILE *f = fopen(argv[1], "rb"); int w, h, err, shift = argc > 3 ? atoi(argv[3]) : 0;
    if (!f) return 2;
    jpeg_t *j = jpeg_open(rd, f, &w, &h, &err);
    if (!j) { fprintf(stderr, "open err %d\n", err); return 1; }
    W = (w + (1 << shift) - 1) >> shift; H = (h + (1 << shift) - 1) >> shift;
    img = calloc(W * H, 2);
    int r = jpeg_decode(j, shift, out, NULL);
    jpeg_close(j);
    FILE *o = fopen(argv[2], "wb"); fwrite(img, 2, W * H, o); fclose(o);
    printf("%dx%d r=%d\n", W, H, r);
    return r;
}
