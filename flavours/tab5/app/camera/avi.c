/* One MJPEG stream, no audio or index. Timing comes from the actual
 * capture rate, including encoding and SD latency. */
#include "app/camera/avi.h"
#include "app/camera/sensor.h"
#include "hal/hal.h"

enum { HEADER = 224 };

static void put32(uint8_t *p, uint32_t value)
{
    p[0] = value;
    p[1] = value >> 8;
    p[2] = value >> 16;
    p[3] = value >> 24;
}

static bool write_header(movie_t *m, uint32_t period)
{
    uint8_t h[HEADER] = {0};
    memcpy(h, "RIFF", 4);
    put32(h + 4, HEADER - 8 + m->bytes);
    memcpy(h + 8, "AVI LIST", 8);
    put32(h + 16, 192);
    memcpy(h + 20, "hdrlavih", 8);
    put32(h + 28, 56);
    put32(h + 32, period);
    put32(h + 48, m->frames);
    put32(h + 56, 1);
    put32(h + 64, CAM_W);
    put32(h + 68, CAM_H);
    memcpy(h + 88, "LIST", 4);
    put32(h + 92, 116);
    memcpy(h + 96, "strlstrh", 8);
    put32(h + 104, 56);
    memcpy(h + 108, "vidsMJPG", 8);
    put32(h + 128, period);
    put32(h + 132, 1000000);
    put32(h + 140, m->frames);
    put32(h + 148, UINT32_MAX);
    put32(h + 160, CAM_W | (CAM_H << 16));
    memcpy(h + 164, "strf", 4);
    put32(h + 168, 40);
    put32(h + 172, 40);
    put32(h + 176, CAM_W);
    put32(h + 180, CAM_H);
    put32(h + 184, 1 | (24 << 16));
    memcpy(h + 188, "MJPG", 4);
    put32(h + 192, CAM_W * CAM_H * 3);
    memcpy(h + 212, "LIST", 4);
    put32(h + 216, 4 + m->bytes);
    memcpy(h + 220, "movi", 4);
    return !fseek(m->f, 0, SEEK_SET) && fwrite(h, 1, HEADER, m->f) == HEADER;
}

bool movie_start(movie_t *m, const char *path)
{
    *m = (movie_t){ .f = fs_open(path, "wb"), .started = hal_ms() };
    if (!m->f) return false;
    if (write_header(m, 100000)) return true;
    fclose(m->f);
    m->f = NULL;
    fs_remove(path);
    return false;
}

bool movie_add(movie_t *m, const uint8_t *jpeg, uint32_t size)
{
    if (!jpeg || !size || m->bytes >= 0x7f000000) return false;
    uint8_t chunk[8] = { '0', '0', 'd', 'c' };
    put32(chunk + 4, size);
    if (fwrite(chunk, 1, 8, m->f) != 8 || fwrite(jpeg, 1, size, m->f) != size ||
        ((size & 1) && fputc(0, m->f) == EOF)) return false;
    m->bytes += 8 + size + (size & 1);
    ++m->frames;
    return true;
}

bool movie_finish(movie_t *m)
{
    uint32_t ms = hal_ms() - m->started;
    uint32_t period = (uint64_t)ms * 1000 / MAX(1, m->frames);
    bool ok = m->frames && write_header(m, CLAMP(period, 10000, 2000000));
    if (fclose(m->f)) ok = false;
    m->f = NULL;
    return ok;
}
