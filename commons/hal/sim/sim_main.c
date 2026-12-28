/* BlackDeck - desktop simulator: program entry.
 *   blackdeck-sim [--root DIR] [--scale N]            interactive SDL2 window
 *   blackdeck-sim [--root DIR] --script FILE           headless scripted run
 *
 * --root DIR    host directory used as the device's storage (default sim/root): DIR/sd is the
 *               SD card, DIR/int the internal flash, DIR/cfg.bin the saved settings
 * --scale N     window size, N = 1..6 window pixels per LCD pixel (T-Deck 3, Tab5 1)
 * --script FILE read input from a script (see sim_script.c); no window is opened and time
 *               spent sleeping is skipped, so tests run as fast as the host allows
 *
 * Environment variables that change what the fake hardware reports:
 *   BD_CHARGING=1        a USB cable is plugged in
 *   SIM_NO_SD=1          no SD card
 *   BD_GPS=lat,lon       position of the GPS fix; BD_GPS_KMH=speed makes it move
 *   BD_RADIO_LOG=1       print LoRa configuration and transmitted packets to stderr
 *   BD_SIM_ID=n          a different device identity (MAC address, entropy)
 *
 * This file also writes the screenshots (script command "shot", F12 in the window). */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/sim/sim_i.h"

char  sim_root[512] = "sim/root";
FILE *sim_script;
int   sim_scale = LCD_W > 640 ? 1 : 3;

#define BMP_HEADER_SIZE 54                   /* 14-byte file header + 40-byte BITMAPINFOHEADER */

/* Write the current screen to path as an uncompressed 24-bit BMP. */
void sim_save_bmp(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "sim: cannot write %s\n", path);
        return;
    }
    uint8_t h[BMP_HEADER_SIZE] = { 'B', 'M' };
    uint32_t sz = BMP_HEADER_SIZE + LCD_W * LCD_H * 3;
    h[2] = sz;                                /* file size, little-endian (fits in three bytes) */
    h[3] = sz >> 8;
    h[4] = sz >> 16;
    h[10] = BMP_HEADER_SIZE;                  /* offset of the pixel data */
    h[14] = 40;                               /* size of the info header */
    h[18] = LCD_W & 0xFF;                     /* width */
    h[19] = LCD_W >> 8;
    h[22] = LCD_H & 0xFF;
    h[23] = LCD_H >> 8;                            /* height (positive: bottom row first) */
    h[26] = 1;                                /* colour planes */
    h[28] = 24;                               /* bits per pixel */
    fwrite(h, 1, BMP_HEADER_SIZE, f);
    for (int y = LCD_H - 1; y >= 0; y--) {
        for (int x = 0; x < LCD_W; x++) {
            uint16_t c = sim_lcd[y * LCD_W + x];
            /* RGB565 -> 8-bit blue, green, red (BMP byte order) */
            uint8_t px[3] = { (uint8_t)((c & 0x1F) << 3), (uint8_t)((c >> 3) & 0xFC),
                              (uint8_t)((c >> 8) & 0xF8) };
            fwrite(px, 1, 3, f);
        }
    }
    fclose(f);
}

/* Parse the command line, then run the firmware; bd_main() never returns (the simulator ends
 * through exit() when the script finishes or the window is closed). */
int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--root") && i + 1 < argc) {
            bd_strlcpy(sim_root, argv[++i], sizeof sim_root);
        } else if (!strcmp(argv[i], "--scale") && i + 1 < argc) {
            sim_scale = CLAMP(atoi(argv[++i]), 1, 6);
        } else if (!strcmp(argv[i], "--script") && i + 1 < argc) {
            sim_script = fopen(argv[++i], "r");
            if (!sim_script) {
                perror("script");
                return 1;
            }
        } else {
            fprintf(stderr, "usage: %s [--root DIR] [--scale N] [--script FILE]\n", argv[0]);
            return 1;
        }
    }
    bd_main();
    return 0;
}
