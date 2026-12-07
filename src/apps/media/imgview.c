/* BlackDeck - image viewer: baseline JPEG and BMP, fit / zoom / pan,
 * previous / next image in the same folder.
 *
 * Nothing is kept in memory: every change of zoom or position decodes the
 * file again straight into the framebuffer. The decoders can shrink by a
 * power of two (`shift`); zoom 0 shows the whole image, by decoding at the
 * smallest power-of-two size that still covers the screen and shrinking the
 * rest of the way while copying (img_blit_cb). Each further zoom step halves
 * the reduction, down to 1:1. */
#include "apps/apps.h"
#include "core/jpeg.h"

#define ONE_16_16       65536u               /* 1.0 in 16.16 fixed point */
#define MAX_SHIFT       3                    /* the decoders shrink by 1, 2, 4 or 8 */
#define PAN_X           80                   /* pixels moved by an arrow key when zoomed in */
#define PAN_Y           60
#define BLACK           RGB(0, 0, 0)

/* Size of a dimension decoded with `shift`, rounded up. */
static int shifted(int v, int shift)
{
    return (v + (1 << shift) - 1) >> shift;
}

/* Smallest screen coordinate whose source position (coordinate * inv, 16.16) is at or after v. */
static int scaled_ceil(int v, uint32_t inv)
{
    return (int)((((uint64_t)v << 16) + inv - 1) / inv);
}

/* Copies a decoded block through the nearest-neighbour downscale of the "fit" view: for every
 * screen pixel that falls in the block, the source pixel under it. */
static bool blit_scaled(const img_pos_t *p, int x, int y, int w, int h, const uint16_t *px, int stride)
{
    uint32_t inv = p->inv;
    /* the screen rectangle (before the offset) covered by the block */
    int ax = scaled_ceil(x, inv), bx = scaled_ceil(x + w, inv);
    int ay = scaled_ceil(y, inv), by = scaled_ceil(y + h, inv);
    if (ay + p->oy >= LCD_H)
        return false;
    for (int d = ay; d < by; d++) {
        int yy = d + p->oy, sy = (int)(((uint64_t)d * inv) >> 16) - y;
        if (yy < 0 || yy >= LCD_H)
            continue;
        sy = CLAMP(sy, 0, h - 1);
        for (int c = ax; c < bx; c++) {
            int xx = c + p->ox, sx = (int)(((uint64_t)c * inv) >> 16) - x;
            if (xx < 0 || xx >= LCD_W)
                continue;
            gfx_fb[yy * LCD_W + xx] = px[sy * stride + CLAMP(sx, 0, w - 1)];
        }
    }
    gfx_dirty(ax + p->ox, ay + p->oy, bx - ax, by - ay);
    return true;
}

/* jpeg_out_fn: copy an MCU into the framebuffer at an offset, clipped.
 * user is an img_pos_t; (x, y, w, h) is the block in image pixels, px its RGB565 pixels with
 * `stride` pixels per row. Returns false to stop the decoder: nothing below is visible. */
bool img_blit_cb(void *user, int x, int y, int w, int h, const uint16_t *px, int stride)
{
    const img_pos_t *p = user;
    if (p->inv > ONE_16_16)                       /* nearest-neighbour downscale (fit to screen) */
        return blit_scaled(p, x, y, w, h, px, stride);
    int dx = x + p->ox, dy = y + p->oy;
    if (dy >= LCD_H)
        return false;                             /* everything below is off screen: stop decoding */
    if (dy + h <= 0 || dx >= LCD_W || dx + w <= 0)
        return true;
    int x0 = MAX(dx, 0), x1 = MIN(dx + w, LCD_W), y0 = MAX(dy, 0), y1 = MIN(dy + h, LCD_H);
    for (int r = y0; r < y1; r++) {
        memcpy(gfx_fb + r * LCD_W + x0, px + (r - dy) * stride + (x0 - dx),
               (size_t)(x1 - x0) * sizeof(uint16_t));
    }
    gfx_dirty(x0, y0, x1 - x0, y1 - y0);
    return true;
}

/* jpeg_read_fn: reads from the FILE passed as user. */
static int file_rd(void *user, uint8_t *buf, int n)
{
    return (int)fread(buf, 1, (size_t)n, user);
}

/* True if the file name has an extension this viewer opens. */
static bool is_image(const char *name)
{
    const char *e = fs_ext(name);
    return !strcmp(e, "jpg") || !strcmp(e, "jpeg") || !strcmp(e, "bmp");
}

/* ---- BMP ---------------------------------------------------------------- */
#define BMP_FILE_HDR    14                   /* BITMAPFILEHEADER */
#define BMP_INFO_HDR    40                   /* BITMAPINFOHEADER, the smallest header accepted */
#define BMP_W_MAX       8192
#define BMP_H_MAX       16384
#define BI_RGB          0                    /* compression: none */
#define BI_BITFIELDS    3                    /* compression: none, channel masks follow the header */
#define MASK_RED_565    0xF800u

typedef struct {
    int w, h, bpp, top_down;                 /* pixels; bits per pixel; rows stored top to bottom */
    uint32_t off, row;                       /* file offset of the pixels; bytes per row (padded to 4) */
    uint8_t pal[256][3];                     /* palette of 8 bit images, as R, G, B */
    bool is565;                              /* 16 bit pixels are RGB565 (else RGB555) */
} bmp_t;

/* Little-endian 32 bit value at p. */
static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Reads the headers of a BMP: uncompressed 8 (palette), 16, 24 or 32 bits per pixel.
 * Returns false for anything else. */
static bool bmp_open(FILE *f, bmp_t *b)
{
    uint8_t h[70];
    memset(b, 0, sizeof *b);
    if (fread(h, 1, BMP_FILE_HDR + BMP_INFO_HDR, f) != BMP_FILE_HDR + BMP_INFO_HDR)
        return false;
    if (h[0] != 'B' || h[1] != 'M')
        return false;
    uint32_t hsz = le32(h + 14), comp = le32(h + 30);     /* info header size, compression */
    int32_t w = (int32_t)le32(h + 18), hh = (int32_t)le32(h + 22);
    b->off = le32(h + 10);
    b->bpp = h[28] | h[29] << 8;
    if (hsz < BMP_INFO_HDR || w <= 0 || w > BMP_W_MAX || hh == 0 || hh == INT32_MIN)
        return false;
    b->top_down = hh < 0;                         /* a negative height means top-down rows */
    b->w = w;
    b->h = hh < 0 ? -hh : hh;
    if (b->h > BMP_H_MAX)
        return false;
    if (b->bpp != 8 && b->bpp != 16 && b->bpp != 24 && b->bpp != 32)
        return false;
    if (comp != BI_RGB && !(comp == BI_BITFIELDS && (b->bpp == 16 || b->bpp == 32)))
        return false;
    if (b->bpp == 16 && comp == BI_BITFIELDS) {   /* the red mask tells 565 from 555 */
        uint8_t m[4];
        if (fseek(f, BMP_FILE_HDR + BMP_INFO_HDR, SEEK_SET) || fread(m, 1, 4, f) != 4)
            return false;
        b->is565 = le32(m) == MASK_RED_565;
    }
    if (b->bpp == 8) {
        uint32_t n = le32(h + 46);                /* colours used, 0 = all 256 */
        if (n == 0 || n > 256)
            n = 256;
        uint8_t q[4];                             /* palette entries are B, G, R, 0 */
        if (fseek(f, (long)(BMP_FILE_HDR + hsz), SEEK_SET))
            return false;
        for (uint32_t i = 0; i < n; i++) {
            if (fread(q, 1, 4, f) != 4)
                return false;
            b->pal[i][0] = q[2];
            b->pal[i][1] = q[1];
            b->pal[i][2] = q[0];
        }
    }
    b->row = ((uint32_t)b->w * (uint32_t)b->bpp + 31) / 32 * 4;
    return true;
}

/* Decodes the BMP shrunk by 2^shift (taking one pixel every 2^shift) and hands it row by row
 * to img_blit_cb. Returns false on a read error or if there is no memory. */
static bool bmp_decode(FILE *f, const bmp_t *b, int shift, img_pos_t *pos)
{
    int step = 1 << shift, ow = (b->w + step - 1) >> shift, oh = (b->h + step - 1) >> shift;
    uint8_t *row = malloc(b->row);
    uint16_t *out = malloc((size_t)ow * sizeof(uint16_t));
    bool ok = row && out;
    for (int oy = 0; ok && oy < oh; oy++) {
        int sy = oy << shift;
        if (pos->inv <= ONE_16_16) {              /* 1:1 copy: rows off screen need not be read */
            if (oy + pos->oy >= LCD_H)
                break;
            if (oy + pos->oy < 0)
                continue;
        }
        long line = b->top_down ? sy : b->h - 1 - sy;
        if (fseek(f, (long)b->off + line * (long)b->row, SEEK_SET) || fread(row, 1, b->row, f) != b->row) {
            ok = false;
            break;
        }
        for (int ox = 0; ox < ow; ox++) {
            const uint8_t *p = row + (size_t)(ox << shift) * (b->bpp / 8);
            int r, g, bl;
            if (b->bpp == 8) {
                r = b->pal[p[0]][0];
                g = b->pal[p[0]][1];
                bl = b->pal[p[0]][2];
            } else if (b->bpp == 16) {
                int v = p[0] | p[1] << 8;
                if (b->is565) {
                    out[ox] = (uint16_t)v;
                    continue;
                }
                r = (v >> 7) & 0xF8;              /* RGB555 */
                g = (v >> 2) & 0xF8;
                bl = (v << 3) & 0xF8;
            } else {                              /* 24 and 32 bit: B, G, R(, unused) */
                bl = p[0];
                g = p[1];
                r = p[2];
            }
            out[ox] = RGB(r, g, bl);
        }
        if (!img_blit_cb(pos, 0, oy, ow, 1, out, ow))
            break;
    }
    free(row);
    free(out);
    return ok;
}

/* ---- viewer -------------------------------------------------------------- */
typedef struct {
    int w, h;                                /* size of the image */
    int shift;                               /* reduction of the frame on screen: decoded at 1 / 2^shift */
    int ox, oy;                              /* top-left of the screen in the decoded image; -1: centre it */
    int z, zmax;                             /* zoom step: 0 = fit ... zmax = 1:1 */
    int fit_shift;                           /* decoder reduction used by the fit view */
    uint32_t fit_inv;                        /* extra 16.16 reduction of the fit view; 65536: none needed */
    bool info;                               /* the bottom line is shown */
} view_t;

/* Text for a jpeg_open() error code. */
static const char *jpeg_error_text(int jerr)
{
    return jerr == JPEG_ERR_PROGRESSIVE ? "progressive JPEG is not supported (re-save as baseline)"
         : jerr == JPEG_ERR_UNSUPPORTED ? "unsupported JPEG variant"
         : jerr == JPEG_ERR_MEM ? "out of memory" : "not a valid JPEG";
}

/* For an image just opened (v->w, v->h known): works out the fit view and the zoom range. */
static void view_init(view_t *v)
{
    /* zoom 0 = whole image on screen: decode at the smallest power-of-two size
     * that still covers the screen, then shrink the rest of the way */
    int s = 0;
    while (s < MAX_SHIFT && ((v->w >> s) > LCD_W || (v->h >> s) > LCD_H))
        s++;
    bool fits = (v->w >> s) <= LCD_W && (v->h >> s) <= LCD_H;
    v->fit_shift = (fits && s > 0) ? s - 1 : s;
    int fw = shifted(v->w, v->fit_shift), fh = shifted(v->h, v->fit_shift);
    uint32_t ix = (uint32_t)(((uint64_t)fw << 16) / LCD_W), iy = (uint32_t)(((uint64_t)fh << 16) / LCD_H);
    v->fit_inv = MAX(MAX(ix, iy), ONE_16_16);
    v->zmax = v->fit_shift + (v->fit_inv > ONE_16_16 ? 1 : 0);
    v->z = 0;
    v->ox = v->oy = -1;
}

/* Draws the image at the zoom and position in *v (first: a new file, work those out).
 * Returns NULL on success or an error text. */
static const char *render(const char *path, view_t *v, bool first)
{
    FILE *f = fs_open(path, "rb");
    if (!f)
        return "cannot open file";
    const char *err = NULL;
    bool bmp = !strcmp(fs_ext(path), "bmp");
    bmp_t b;
    jpeg_t *j = NULL;
    int jerr = 0;
    if (bmp) {
        if (!bmp_open(f, &b)) {
            err = "unsupported BMP";
        } else {
            v->w = b.w;
            v->h = b.h;
        }
    } else {
        j = jpeg_open(file_rd, f, &v->w, &v->h, &jerr);
        if (!j)
            err = jpeg_error_text(jerr);
    }
    if (!err) {
        if (first)
            view_init(v);
        /* zoom step -> decoder reduction; only the fit view has the extra shrink on top */
        bool scaled = v->z == 0 && v->fit_inv > ONE_16_16;
        v->shift = v->fit_inv > ONE_16_16 ? (v->z == 0 ? v->fit_shift : v->fit_shift - (v->z - 1))
                                          : v->fit_shift - v->z;
        int ow = shifted(v->w, v->shift), oh = shifted(v->h, v->shift);     /* size on screen */
        if (scaled) {
            ow = scaled_ceil(ow, v->fit_inv);
            oh = scaled_ceil(oh, v->fit_inv);
            ow = MIN(ow, LCD_W);
            oh = MIN(oh, LCD_H);
        }
        if (v->ox < 0) {                          /* start centered */
            v->ox = MAX(0, (ow - LCD_W) / 2);
            v->oy = MAX(0, (oh - LCD_H) / 2);
        }
        v->ox = ow <= LCD_W ? 0 : CLAMP(v->ox, 0, ow - LCD_W);
        v->oy = oh <= LCD_H ? 0 : CLAMP(v->oy, 0, oh - LCD_H);
        /* an image smaller than the screen is centred, a larger one is scrolled */
        img_pos_t pos = { ow <= LCD_W ? (LCD_W - ow) / 2 : -v->ox, oh <= LCD_H ? (LCD_H - oh) / 2 : -v->oy,
                          scaled ? v->fit_inv : 0 };
        gfx_clear(BLACK);
        if (bmp) {
            if (!bmp_decode(f, &b, v->shift, &pos))
                err = "BMP read error";
        } else {
            int r = jpeg_decode(j, v->shift, img_blit_cb, &pos);
            if (r != JPEG_OK && r != JPEG_ABORT)  /* JPEG_ABORT: we stopped it at the bottom of the screen */
                err = "JPEG data is damaged";
        }
    }
    jpeg_close(j);
    fclose(f);
    return err;
}

/* Draws the bottom line: name, size, zoom and the keys (or just the keys if the file failed). */
static void draw_info(const char *path, const view_t *v, const char *err)
{
    char s[96];
    if (err)
        snprintf(s, sizeof s, " arrows:prev/next  hold\xE2\x80\xA2:back");
    else if (v->z == 0)
        snprintf(s, sizeof s, " %.20s %dx%d fit  +-:zoom i:hide", fs_base(path), v->w, v->h);
    else
        snprintf(s, sizeof s, " %.20s %dx%d 1/%d  +-:zoom i:hide", fs_base(path), v->w, v->h, 1 << v->shift);
    color_t fg, bg;
    tui_colors(A_DINV, &fg, &bg);
    gfx_fill(0, LCD_H - FH, LCD_W, FH, bg);
    char cut[80];
    snprintf(cut, sizeof cut, "%.*s", COLS, s);
    gfx_text(OX, LCD_H - FH, cut, fg, bg);
}

/* The image viewer: shows vpath full screen until the user leaves.
 * + - zoom, arrows pan when zoomed in and otherwise step to the previous / next image of the folder. */
void view_image(const char *vpath)
{
    char path[PATH_MAX_BD], dir[PATH_MAX_BD];
    view_t v = { .info = true };
    fs_ent_t *list = NULL;                        /* the folder, listed at the first prev/next */
    int n = 0, idx = -1;                          /* its entries, and which one is on screen */
    bd_strlcpy(path, vpath, sizeof path);
    bd_strlcpy(dir, vpath, sizeof dir);
    char *sl = strrchr(dir, '/');
    if (sl)
        *sl = 0;
    bool first = true;                            /* a new file: show "loading", work out the fit */
    ui_nobar();
    for (;;) {
        if (first) {
            gfx_clear(BLACK);
            ui_busy("loading...");
        }
        const char *err = render(path, &v, first);
        first = false;
        if (err) {
            gfx_clear(T.bg);
            gfx_text(OX + FW, 4 * FH, fs_base(path), T.hi, T.bg);
            gfx_text(OX + FW, 6 * FH, err, T.fg, T.bg);
        }
        if (v.info)
            draw_info(path, &v, err);
        int step = 0;                             /* -1 / +1: go to the previous / next image */
        bool redraw = false;
        while (!redraw && !step) {
            int k = in_get(-1);
            if (k == K_QUIT || IS_BACK(k) || k == K_BKSP) {
                free(list);
                return;
            }
            int ow = v.w >> v.shift, oh = v.h >> v.shift;
            bool pan = !err && v.z > 0 && (ow > LCD_W || oh > LCD_H);   /* arrows scroll the image */
            switch (k) {
            case '+':
            case '=':
            case K_OK:
            case K_ENTER:
                if (err)
                    break;
                if (v.z < v.zmax) {
                    v.z++;
                    v.ox = v.oy = -1;
                    redraw = true;
                } else if ((k == K_OK || k == K_ENTER) && v.z) {      /* a click at full zoom: back to fit */
                    v.z = 0;
                    v.ox = v.oy = -1;
                    redraw = true;
                }
                break;
            case '-':
            case '_':
                if (!err && v.z > 0) {
                    v.z--;
                    v.ox = v.oy = -1;
                    redraw = true;
                }
                break;
            case 'i':
                v.info = !v.info;
                redraw = true;
                break;
            case K_LEFT:
                if (pan) {
                    v.ox -= PAN_X;
                    redraw = true;
                } else {
                    step = -1;
                }
                break;
            case K_RIGHT:
                if (pan) {
                    v.ox += PAN_X;
                    redraw = true;
                } else {
                    step = 1;
                }
                break;
            case K_UP:
                if (pan) {
                    v.oy -= PAN_Y;
                    redraw = true;
                } else {
                    step = -1;
                }
                break;
            case K_DOWN:
                if (pan) {
                    v.oy += PAN_Y;
                    redraw = true;
                } else {
                    step = 1;
                }
                break;
            case 'n':
            case ' ':
                step = 1;
                break;
            case 'p':
                step = -1;
                break;
            case K_TOUCH:                         /* left half: previous, right half: next */
                step = in_tx < LCD_W / 2 ? -1 : 1;
                break;
            }
        }
        if (step) {
            if (!list) {                          /* lazily list the folder for prev/next */
                n = fs_list(dir, &list);
                for (int i = 0; i < n; i++) {
                    if (!strcmp(list[i].name, fs_base(path)))
                        idx = i;
                }
            }
            if (n <= 0 || idx < 0)
                continue;
            for (int i = 0; i < n; i++) {         /* the next image in that direction, wrapping around */
                idx = (idx + step + n) % n;
                if (!list[idx].dir && is_image(list[idx].name))
                    break;
            }
            fs_join(path, sizeof path, dir, list[idx].name);
            first = true;
        }
    }
}
