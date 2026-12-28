/* BlackDeck - screenshots: the framebuffer saved as a 24-bit BMP file.
 *
 * Triggered by the global "Screenshot" action (see sys_action() in system.c).
 * Files are numbered shot001.bmp .. shot999.bmp in <home>/shots. */
#include "core/bd.h"

#define BMP_HEADER_SIZE 54                   /* 14-byte file header + 40-byte BITMAPINFOHEADER */
#define BMP_INFO_SIZE   40
#define SHOT_MAX        1000                 /* file numbers run from 1 to SHOT_MAX - 1 */

/* Save the screen to the first free shotNNN.bmp. False if the folder cannot be
 * made, all the numbers are taken or writing fails. */
bool sys_screenshot(void)
{
    char dir[32], path[64];
    snprintf(dir, sizeof dir, "%s/shots", fs_home());
    if (!fs_mkdir(dir))
        return false;

    /* first number not in use; path is left empty if there is none */
    for (int i = 1; i < SHOT_MAX; i++) {
        snprintf(path, sizeof path, "%s/shot%03d.bmp", dir, i);
        if (!fs_stat(path, NULL, NULL))
            break;
        path[0] = 0;
    }
    if (!path[0])
        return false;
    FILE *f = fs_open(path, "wb");
    if (!f)
        return false;

    /* BMP header, little endian; the fields not set here stay zero */
    uint8_t h[BMP_HEADER_SIZE] = { 'B', 'M' }, row[LCD_W * 3];
    uint32_t sz = BMP_HEADER_SIZE + LCD_W * LCD_H * 3;
    h[2] = sz;                                /* file size */
    h[3] = sz >> 8;
    h[4] = sz >> 16;
    h[10] = BMP_HEADER_SIZE;                  /* offset of the pixel data */
    h[14] = BMP_INFO_SIZE;                    /* size of the info header */
    h[18] = LCD_W & 0xFF;                     /* width */
    h[19] = LCD_W >> 8;
    h[22] = LCD_H & 0xFF;
    h[23] = LCD_H >> 8;                            /* height (positive: rows stored bottom-up) */
    h[26] = 1;                                /* color planes */
    h[28] = 24;                               /* bits per pixel */
    bool ok = fwrite(h, 1, BMP_HEADER_SIZE, f) == BMP_HEADER_SIZE;

    /* pixel rows from the bottom one up, each pixel as blue, green, red */
    for (int y = LCD_H - 1; y >= 0 && ok; y--) {
        for (int x = 0; x < LCD_W; x++) {
            uint16_t c = gfx_fb[y * LCD_W + x];           /* RGB565 */
            row[x * 3] = (c & 0x1F) << 3;
            row[x * 3 + 1] = (c >> 3) & 0xFC;
            row[x * 3 + 2] = (c >> 8) & 0xF8;
        }
        ok = fwrite(row, 1, sizeof row, f) == sizeof row;
    }
    if (fclose(f) != 0)
        ok = false;
    return ok;
}
