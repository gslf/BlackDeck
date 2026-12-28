/* BlackDeck - map engine: GPX track recorder. While a track is on, the
 * system calls map_track_tick() from its housekeeping, so recording goes on
 * in the background whatever app is open. Every point is appended to a GPX 1.1
 * file in HOME/tracks (named after the start time) by opening and closing the
 * file each time: what was recorded survives a power cut, only the closing
 * tags written by map_track_stop() would be missing. The last TRACK_MAX points
 * are also kept in memory to draw the line on the map. */
#include <time.h>
#include "modules/map/map_i.h"

#define TRACK_MAX        1500                /* points kept in memory for drawing */
#define TRACK_PERIOD_MS  5000                /* at most one point every 5 seconds... */
#define TRACK_MIN_KM     0.008f              /* ...and only after moving at least 8 metres */
#define E7               1e7                 /* points are stored as degrees * 1e7 in an int32 */
#define WRAP_PX          2000                /* a step this wide on screen crosses the date line */

static struct {
    int32_t lat, lon;                        /* degrees * 1e7 */
} *points;                                   /* TRACK_MAX entries, a ring once full; made at the first track */
static int n_points, head;                   /* points in the ring, index of the oldest one */
static bool recording;
static char path[96];                        /* the GPX file */
static uint32_t last_ms;                     /* hal_ms() of the last point, 0 = none yet */
static float track_km;

/* True while a track is being recorded. */
bool map_track_on(void)
{
    return recording;
}

/* Points held in memory (those map_track_draw() draws). */
int map_track_points(void)
{
    return n_points;
}

/* Length of the track recorded so far, km. */
float map_track_km(void)
{
    return track_km;
}

/* Path of the GPX file of the current (or last) track. */
const char *map_track_path(void)
{
    return path;
}

/* Appends a point to the ring, dropping the oldest one when it is full. */
static void ring_add(double lat, double lon)
{
    if (!points)
        return;
    int i = (head + n_points) % TRACK_MAX;
    if (n_points < TRACK_MAX)
        n_points++;
    else
        head = (head + 1) % TRACK_MAX;
    points[i].lat = (int32_t)(lat * E7);
    points[i].lon = (int32_t)(lon * E7);
}

/* Starts a new track: creates the GPX file, named after the local time, and writes its
 * opening tags. Returns false if there is no memory or the file cannot be created. */
bool map_track_start(void)
{
    char dir[40];
    time_t now = time(NULL);
    struct tm tm;
    if (!points)
        points = malloc(TRACK_MAX * sizeof *points);
    if (!points)
        return false;
    localtime_r(&now, &tm);
    snprintf(dir, sizeof dir, "%s/tracks", fs_home());
    fs_mkdir(dir);
    snprintf(path, sizeof path, "%s/%04d%02d%02d-%02d%02d%02d.gpx", dir, tm.tm_year + 1900, tm.tm_mon + 1,
             tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    FILE *f = fs_open(path, "wb");
    if (!f)
        return false;
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
               "<gpx version=\"1.1\" creator=\"BlackDeck\" xmlns=\"http://www.topografix.com/GPX/1/1\">\n"
               "<trk><name>BlackDeck track</name><trkseg>\n");
    fclose(f);
    n_points = head = 0;
    track_km = 0;
    last_ms = 0;
    recording = true;
    return true;
}

/* Ends the track: appends the closing tags to the GPX file. */
void map_track_stop(void)
{
    if (!recording)
        return;
    FILE *f = fs_open(path, "ab");
    if (f) {
        fprintf(f, "</trkseg></trk>\n</gpx>\n");
        fclose(f);
    }
    recording = false;
}

/* Called by the system's housekeeping: records a point when one is due
 * (one point every 5 seconds if we moved at least 8 metres). */
void map_track_tick(void)
{
    uint32_t now = hal_ms();
    if (!recording || !gps.fix || (last_ms && now - last_ms < TRACK_PERIOD_MS))
        return;
    if (n_points) {
        int last = (head + n_points - 1) % TRACK_MAX;
        float km = map_dist(points[last].lat * 1e-7, points[last].lon * 1e-7, gps.lat, gps.lon, NULL);
        if (km < TRACK_MIN_KM)
            return;
        track_km += km;
    }
    last_ms = now ? now : 1;                      /* 0 means "no point yet" */
    ring_add(gps.lat, gps.lon);
    FILE *f = fs_open(path, "ab");
    if (!f)
        return;
    fprintf(f, "<trkpt lat=\"%.6f\" lon=\"%.6f\"><ele>%.0f</ele>", gps.lat, gps.lon, (double)gps.alt);
    if (gps.time_ok) {
        fprintf(f, "<time>%04d-%02d-%02dT%02d:%02d:%02dZ</time>", gps.year, gps.mon, gps.day, gps.hh, gps.mm,
                gps.ss);
    }
    fprintf(f, "</trkpt>\n");
    fclose(f);
}

/* Draws the points in memory as a line on the current view. */
void map_track_draw(void)
{
    int px = 0, py = 0;
    for (int i = 0; i < n_points; i++) {
        int k = (head + i) % TRACK_MAX, x, y;
        map_xy(points[k].lat * 1e-7, points[k].lon * 1e-7, &x, &y);
        if (i && (x != px || y != py) && abs(x - px) < WRAP_PX)
            map_line(px, py, x, y, T.hi);
        px = x;
        py = y;
    }
}
