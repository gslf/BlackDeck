/* BlackDeck - minimal NMEA parser (GGA + RMC), fed with raw UART bytes.
 *
 * sys_tick() passes whatever the GPS UART delivered to gps_feed(); complete,
 * checksum-verified sentences update the global `gps` (declared in sys_i.h),
 * which the status bar, the map and the mesh position reports read.
 *
 * A sentence looks like  $GPGGA,123519,4807.038,N,01131.000,E,1,08,...*47
 * i.e. '$', a talker + type word, comma separated fields, '*' and the XOR of
 * all the characters between '$' and '*' as two hex digits. */
#include "core/bd.h"
#include "core/sys_i.h"

#define NMEA_MAX_FIELDS 20
#define KNOTS_TO_KMH    1.852f

gps_t gps;
static char line[96];                        /* sentence being received */
static int llen;                             /* characters in line[] */

/* Convert an NMEA coordinate, "ddmm.mmmm" (degrees and decimal minutes), to
 * decimal degrees. `hemi` is the hemisphere field: south and west are negative. */
static double degmin(const char *s, const char *hemi)
{
    double v = atof(s);
    int deg = (int)(v / 100);
    double r = deg + (v - deg * 100) / 60.0;
    return (*hemi == 'S' || *hemi == 'W') ? -r : r;
}

/* Parse one complete sentence (modified in place) and update `gps`.
 * Sentences with a missing or wrong checksum are ignored. */
static void sentence(char *s)
{
    /* checksum */
    char *star = strchr(s, '*');
    if (!star || s[0] != '$' || strlen(star) < 3)
        return;
    uint8_t sum = 0;
    for (char *p = s + 1; p < star; p++)
        sum ^= (uint8_t)*p;
    if (sum != (uint8_t)strtol(star + 1, NULL, 16))
        return;
    *star = 0;

    /* split at the commas: f[0] is "$GPGGA" etc., f[1].. are the fields */
    char *f[NMEA_MAX_FIELDS];
    int n = 0;
    for (char *p = s; n < NMEA_MAX_FIELDS; ) {
        f[n++] = p;
        p = strchr(p, ',');
        if (!p)
            break;
        *p++ = 0;
    }
    if (strlen(f[0]) < 6)
        return;
    gps.count++;
    const char *type = f[0] + 3;              /* skip '$' and the two-letter talker id (GP, GN, ...) */

    if (!strcmp(type, "GGA") && n >= 10) {
        /* fix data: 2,3 latitude  4,5 longitude  6 fix quality (0 = none)  7 satellites  9 altitude (m) */
        gps.fix = atoi(f[6]) > 0;
        gps.sats = atoi(f[7]);
        if (gps.fix && f[2][0] && f[4][0]) {
            gps.lat = degmin(f[2], f[3]);
            gps.lon = degmin(f[4], f[5]);
            gps.alt = (float)atof(f[9]);
        }
    } else if (!strcmp(type, "RMC") && n >= 10) {
        /* recommended minimum: 1 time hhmmss  2 status (A = valid)  7 speed  8 course  9 date ddmmyy */
        if (f[2][0] == 'A') {                     /* speed over ground in knots, course in degrees */
            gps.speed_kmh = (float)atof(f[7]) * KNOTS_TO_KMH;
            if (f[8][0])
                gps.course = (float)atof(f[8]);
        }
        if (strlen(f[1]) >= 6 && strlen(f[9]) == 6) {
            int t = atoi(f[1]), d = atoi(f[9]);
            gps.hh = t / 10000;
            gps.mm = t / 100 % 100;
            gps.ss = t % 100;
            gps.day = d / 10000;
            gps.mon = d / 100 % 100;
            gps.year = 2000 + d % 100;
            gps.time_ok = gps.mon >= 1 && gps.mon <= 12 && gps.day >= 1 && gps.day <= 31 && gps.hh < 24;
        }
    }
}

/* Feed n raw bytes from the GPS. Bytes are collected into lines; each complete
 * line is parsed. A '$' always starts a new sentence, and a line too long for
 * the buffer is thrown away. */
void gps_feed(const char *buf, int n)
{
    for (int i = 0; i < n; i++) {
        char c = buf[i];
        if (c == '$')
            llen = 0;
        if (c == '\r' || c == '\n') {
            if (llen) {
                line[llen] = 0;
                sentence(line);
            }
            llen = 0;
        } else if (llen < (int)sizeof line - 1) {
            line[llen++] = c;
        } else {
            llen = 0;
        }
    }
}
