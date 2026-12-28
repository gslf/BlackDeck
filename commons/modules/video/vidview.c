/* BlackDeck - video player: Motion-JPEG in an AVI container, or a raw
 * .mjpeg stream. Silent playback, frame skipping keeps real-time pace.
 * Convert anything with:  tools/mkvideo.sh in.mp4 out.avi
 *
 * An AVI is a RIFF file: chunks of {4 character id, u32 size, data padded to
 * an even length}; a chunk with id "LIST" holds a 4 character type and more
 * chunks. The player reads the frame period and count from the main header
 * ("avih", first chunk of the "hdrl" list) and then walks the chunks of the
 * "movi" list: those named "NNdc" / "NNdb" are video frames, each a complete
 * JPEG. There is no index: seeking backwards restarts from the first frame. */
#include "modules/ui.h"
#include "core/apps.h"
#include "hal/hal.h"
#include "core/jpeg.h"

#define FRAME_MAX       (LCD_W > 640 ? 2u * 1024u * 1024u : 384u * 1024u)       /* largest single JPEG frame */
#define DEFAULT_USEC    66667                /* frame period when the file does not say: 15 fps */
#define USEC_MIN        10000                /* frame periods accepted from the header: 100 fps ... */
#define USEC_MAX        2000000              /* ... to one frame every 2 seconds */
#define MAX_SKIP        7                    /* late frames dropped in a row before one is shown anyway */
#define SEEK_USEC       5000000u             /* left / right jump 5 seconds */
#define RIFF_HDR        12                   /* "RIFF", size, "AVI " - also the size of a LIST header */
#define CHUNK_HDR       8                    /* id, size */
#define BLACK           RGB(0, 0, 0)

typedef struct {
    FILE *f;
    bool avi;                                /* AVI container (else a raw MJPEG stream) */
    uint32_t movi, end, pos;                 /* stream bounds and read position */
    uint32_t usec, total;                    /* per frame; frame count (0 = unknown) */
    uint32_t frame;                          /* index of the next frame */
    uint8_t *buf;                            /* the current frame's JPEG (FRAME_MAX bytes) */
    uint32_t len;                            /* its length; 0 = nothing to show */
    int rd;                                  /* memory reader cursor */
} vid_t;

/* Little-endian 32 bit value at p. */
static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Opens the file and finds the video stream: for an AVI the "movi" list (reading the frame
 * period and count on the way), for anything else that starts with a JPEG marker the whole
 * file. Returns false if it is neither; the caller closes v->f. */
static bool vid_open(vid_t *v, const char *path)
{
    uint8_t h[12];
    uint32_t size;
    if (!fs_stat(path, &size, NULL))
        return false;
    v->f = fs_open(path, "rb");
    if (!v->f)
        return false;
    v->usec = DEFAULT_USEC;
    v->end = size;
    if (fread(h, 1, RIFF_HDR, v->f) != RIFF_HDR)
        return false;
    if (memcmp(h, "RIFF", 4) || memcmp(h + 8, "AVI ", 4)) {      /* raw MJPEG stream */
        v->avi = false;
        v->movi = 0;
        return h[0] == 0xFF && h[1] == 0xD8;      /* JPEG start-of-image marker */
    }
    v->avi = true;
    uint32_t pos = RIFF_HDR;
    for (int guard = 0; guard < 64 && pos + CHUNK_HDR <= size; guard++) {     /* top-level chunks */
        if (fseek(v->f, (long)pos, SEEK_SET) || fread(h, 1, 12, v->f) < CHUNK_HDR)
            break;
        uint32_t chunk_size = le32(h + 4);
        if (!memcmp(h, "LIST", 4) && !memcmp(h + 8, "hdrl", 4)) {
            uint8_t a[28];                        /* first child of hdrl is the main header */
            if (fread(a, 1, 28, v->f) == 28 && !memcmp(a, "avih", 4)) {
                uint32_t us = le32(a + 8);        /* dwMicroSecPerFrame */
                if (us >= USEC_MIN && us <= USEC_MAX)
                    v->usec = us;
                v->total = le32(a + 24);          /* dwTotalFrames */
            }
        } else if (!memcmp(h, "LIST", 4) && !memcmp(h + 8, "movi", 4)) {
            v->movi = pos + 12;
            if (chunk_size >= 4 && pos + CHUNK_HDR + chunk_size <= size)
                v->end = pos + CHUNK_HDR + chunk_size;
            return true;
        }
        if (chunk_size > size)
            break;
        pos += CHUNK_HDR + chunk_size + (chunk_size & 1);
    }
    return false;
}

/* next_frame() for an AVI: walks the chunks from v->pos to the next video frame. */
static bool next_frame_avi(vid_t *v, bool skip)
{
    uint8_t h[12];
    for (int guard = 0; guard < 4096; guard++) {
        if (v->pos + CHUNK_HDR > v->end || fseek(v->f, (long)v->pos, SEEK_SET) || fread(h, 1, 8, v->f) != 8)
            return false;
        uint32_t chunk_size = le32(h + 4);
        if (!memcmp(h, "LIST", 4)) {              /* 'rec ' groups: step inside */
            v->pos += 12;
            continue;
        }
        if (chunk_size > v->end - v->pos - CHUNK_HDR)
            return false;
        uint32_t next = v->pos + CHUNK_HDR + chunk_size + (chunk_size & 1);
        /* "NNdc" (compressed) or "NNdb" (uncompressed) = a frame of stream NN */
        bool video = h[2] == 'd' && (h[3] == 'c' || h[3] == 'b') && h[0] >= '0' && h[0] <= '9';
        v->pos = next;
        if (!video || chunk_size == 0)            /* audio, index, dropped frame */
            continue;
        v->frame++;
        if (skip)
            return true;
        if (chunk_size > FRAME_MAX) {             /* too big for the buffer: counts, shows nothing */
            v->len = 0;
            return true;
        }
        v->len = (uint32_t)fread(v->buf, 1, chunk_size, v->f);
        return true;
    }
    return false;
}

/* next_frame() for a raw stream: frames are SOI .. EOI back to back, so the frame has to be
 * read to find where it ends. */
static bool next_frame_raw(vid_t *v)
{
    if (v->pos >= v->end || fseek(v->f, (long)v->pos, SEEK_SET))
        return false;
    uint32_t n = (uint32_t)fread(v->buf, 1, FRAME_MAX, v->f);
    if (n < 4)
        return false;
    uint32_t s = 0;                               /* start-of-image marker, FF D8 */
    while (s + 1 < n && !(v->buf[s] == 0xFF && v->buf[s + 1] == 0xD8))
        s++;
    if (s + 1 >= n)
        return false;
    uint32_t e = s + 2;                           /* end-of-image marker, FF D9 */
    while (e + 1 < n && !(v->buf[e] == 0xFF && v->buf[e + 1] == 0xD9))
        e++;
    if (e + 1 >= n) {                             /* no end marker in what was read */
        if (n < FRAME_MAX) {                      /* end of file: take what is there */
            e = n - 2;
        } else {                                  /* a frame larger than the buffer: step over the block */
            v->pos += n;
            v->len = 0;
            v->frame++;
            return true;
        }
    }
    if (s)
        memmove(v->buf, v->buf + s, e + 2 - s);
    v->len = e + 2 - s;
    v->pos += e + 2;
    v->frame++;
    return true;
}

/* advance to the next video frame; load it into buf unless skip. false = end of stream.
 * (A raw stream cannot skip without reading: skip is ignored there.) */
static bool next_frame(vid_t *v, bool skip)
{
    return v->avi ? next_frame_avi(v, skip) : next_frame_raw(v);
}

/* Moves to just before frame number `frame`, restarting from the beginning to go backwards. */
static void rewind_to(vid_t *v, uint32_t frame)
{
    if (frame < v->frame) {
        v->pos = v->movi;
        v->frame = 0;
    }
    while (v->frame < frame && next_frame(v, v->avi)) {
    }
}

/* jpeg_read_fn: reads from the frame held in v->buf. */
static int mem_rd(void *user, uint8_t *buf, int n)
{
    vid_t *v = user;
    int left = (int)v->len - v->rd;
    if (n > left)
        n = left;
    if (n <= 0)
        return 0;
    memcpy(buf, v->buf + v->rd, (size_t)n);
    v->rd += n;
    return n;
}

/* Decodes the frame in v->buf to the centre of the screen, shrunk by a power of two if it is
 * larger. Returns false if there is no frame or it is not a JPEG the decoder accepts. */
static bool show(vid_t *v)
{
    int w, h, err;
    if (!v->len)
        return false;
    v->rd = 0;
    jpeg_t *j = jpeg_open(mem_rd, v, &w, &h, &err);
    if (!j)
        return false;
    int shift = 0;
    while (shift < 3 && ((w >> shift) > LCD_W || (h >> shift) > LCD_H))
        shift++;
    int ow = (w + (1 << shift) - 1) >> shift, oh = (h + (1 << shift) - 1) >> shift;
    img_pos_t pos = { (LCD_W - ow) / 2, (LCD_H - oh) / 2, 0 };
    int r = jpeg_decode(j, shift, img_blit_cb, &pos);
    jpeg_close(j);
    return r == JPEG_OK || r == JPEG_ABORT;
}

/* Draws the bottom line (play/pause sign, time, total time, frames per second in tenths)
 * and, when the length is known, a progress bar above it. */
static void overlay(const vid_t *v, bool paused, int fps10)
{
    char s[64];
    color_t fg, bg;
    uint32_t sec = (uint32_t)((uint64_t)v->frame * v->usec / 1000000u);
    uint32_t tot = (uint32_t)((uint64_t)v->total * v->usec / 1000000u);
    tui_colors(A_DINV, &fg, &bg);
    gfx_fill(0, LCD_H - FH, LCD_W, FH, bg);
    if (v->total) {
        snprintf(s, sizeof s, " %s %u:%02u / %u:%02u  %d.%dfps", paused ? "||" : "\xE2\x96\xB6",
                 (unsigned)(sec / 60), (unsigned)(sec % 60), (unsigned)(tot / 60), (unsigned)(tot % 60),
                 fps10 / 10, fps10 % 10);
    } else {
        snprintf(s, sizeof s, " %s %u:%02u  %d.%dfps", paused ? "||" : "\xE2\x96\xB6", (unsigned)(sec / 60),
                 (unsigned)(sec % 60), fps10 / 10, fps10 % 10);
    }
    gfx_text(OX, LCD_H - FH, s, fg, bg);
    if (v->total) {
        int x = (int)((uint64_t)MIN(v->frame, v->total) * LCD_W / v->total);
        gfx_fill(0, LCD_H - FH - 2, LCD_W, 2, T.dim);
        gfx_fill(0, LCD_H - FH - 2, x, 2, T.hi);
    }
}

/* Blanks the overlay area (bottom line and progress bar). */
static void overlay_clear(void)
{
    gfx_fill(0, LCD_H - FH - 2, LCD_W, FH + 2, BLACK);
}

/* The video player: plays vpath full screen until the user leaves.
 * space / click: pause (or play again at the end), left / right: 5 seconds back / forward, i: info line. */
void video_run(const char *vpath, bool touch_seek)
{
    vid_t *v = calloc(1, sizeof *v);
    if (!v)
        return;
    v->buf = malloc(FRAME_MAX);
    if (!v->buf || !vid_open(v, vpath)) {
        ui_msg("VIDEO", v->buf ? "Not a playable video.\n"
                                 "Use Motion-JPEG AVI: tools/mkvideo.sh converts any file."
                               : "Out of memory.");
        goto out;
    }
    v->pos = v->movi;
    ui_nobar();
    gfx_clear(BLACK);
    bool paused = false, info = false, ended = false;
    bool dirty = true;                            /* the overlay must be drawn again */
    uint32_t t0 = hal_ms(), base = 0;             /* frame `base` was due at t0 */
    uint32_t shown = 0, fps_t = hal_ms();         /* frames shown since fps_t, for the fps figure */
    int fps10 = 0, skipped = 0;                   /* fps in tenths; late frames dropped in a row */
    for (;;) {
        int wait = -1;                            /* ms to the next frame; -1: until a key */
        if (!paused && !ended) {
            /* which frame should be on screen now? drop late ones (but never more than 7 in a row) */
            uint32_t due = base + (uint32_t)((uint64_t)(hal_ms() - t0) * 1000u / v->usec);
            bool late = v->frame < due && skipped < MAX_SKIP;
            if (!next_frame(v, late && v->avi)) {
                ended = true;
                dirty = true;
            } else if (late) {
                skipped++;
            } else {
                skipped = 0;
                if (show(v))
                    shown++;
                in_activity();                    /* watching counts as activity: the screen stays on */
                dirty = true;
                uint32_t now = hal_ms();
                if (now - fps_t >= 1000) {
                    fps10 = (int)(shown * 10000u / (now - fps_t));
                    shown = 0;
                    fps_t = now;
                }
            }
            if (ended) {
                wait = -1;
            } else {
                int64_t next_due = (int64_t)(v->frame - base) * v->usec / 1000 - (int64_t)(hal_ms() - t0);
                wait = next_due > 0 ? (int)next_due : 0;
            }
        }
        if (dirty && (paused || ended || info))
            overlay(v, paused || ended, fps10);
        dirty = false;
        int k = in_get(wait);
        if (k == K_NONE)
            continue;
        if (k == K_QUIT || IS_BACK(k) || k == K_BKSP)
            break;
        uint32_t target = v->frame;               /* frame to seek to */
        bool seek = false;
        uint32_t jump = SEEK_USEC / v->usec;      /* frames in 5 seconds */
        if (touch_seek && k == K_TOUCH && (in_tx < LCD_W / 5 || in_tx >= LCD_W * 4 / 5))
            k = in_tx < LCD_W / 5 ? K_LEFT : K_RIGHT;
        switch (k) {
        case ' ':
        case K_OK:
        case K_ENTER:
        case K_TOUCH:
            if (ended) {                          /* play again from the start */
                target = 0;
                seek = true;
                ended = false;
                paused = false;
            } else {
                paused = !paused;
            }
            overlay_clear();
            dirty = true;
            break;
        case K_RIGHT:
            target = v->frame + jump;
            seek = true;
            break;
        case K_LEFT:
            target = v->frame > jump ? v->frame - jump : 0;
            seek = true;
            break;
        case 'i':
            info = !info;
            overlay_clear();
            dirty = true;
            break;
        }
        if (seek) {
            ended = false;
            rewind_to(v, target);
            if (paused) {                         /* show the frame we landed on */
                gfx_clear(BLACK);
                if (next_frame(v, false))
                    show(v);
                else
                    ended = true;
            }
            dirty = true;
        }
        t0 = hal_ms();                            /* restart the clock from here */
        base = v->frame;
        skipped = 0;
    }
out:
    if (v->f)
        fclose(v->f);
    free(v->buf);
    free(v);
}
