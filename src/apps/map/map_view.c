/* BlackDeck - map engine: the view (centre and zoom), the projection from
 * latitude/longitude to screen pixels, and the geographic helpers (distance,
 * bearing, scale) that the MAP and MESH apps share.
 *
 * The projection is equirectangular around the centre of the view: one degree
 * of latitude is map_ppd pixels, one degree of longitude is map_ppd * map_kx
 * pixels, where map_kx is the cosine of the centre latitude. At the two widest
 * zooms (the whole world) map_kx is 1, a plain plate carree. */
#include "apps/map/map_i.h"

#define WORLD_ZOOMS      2                   /* zoom indexes below this one are not squeezed in x */
#define XY_LIMIT         30000.0             /* projected coordinates are kept within +-this */
#define PAN_STEP_PX      40.0                /* pixels moved by one arrow key */
#define MIN_COS_LAT      0.2                 /* floor of cos(latitude) when panning, for the poles */
#define BAR_MIN_PX       36                  /* the scale bar is the first "nice" length at least this long */
#define FIT_START_BACK   5                   /* map_fit() starts this many steps below the closest zoom */
#define FIT_MAX_PX       95                  /* map_fit(): the span must take at most this many pixels */
#define EARTH_DIAMETER_KM 12742.0f

/* pixels per degree of latitude at each zoom index */
const float map_zooms[MAP_ZOOMS] = { 0.88f, 1.8f, 3.6f, 7.5f, 15, 30, 60, 120, 250, 500, 1000, 2000, 4000,
                                     8000, 16000, 32000, 64000 };

int map_x0, map_y0, map_x1, map_y1;          /* drawing area on the screen, inclusive */

double map_clat = 20, map_clon = 10;
float  map_ppd = 0.88f, map_kx = 1;
int    map_zi;

/* Sets the centre and the zoom index of the next frame; the drawing area becomes the
 * whole screen between the title row and the hint row. Out-of-range values are brought back in. */
void map_set(double lat, double lon, int zi)
{
    map_zi = CLAMP(zi, 0, MAP_ZOOMS - 1);
    map_clat = CLAMP(lat, -LAT_LIMIT, LAT_LIMIT);
    while (lon > 180)
        lon -= 360;
    while (lon < -180)
        lon += 360;
    map_clon = lon;
    map_ppd = map_zooms[map_zi];
    map_kx = map_zi < WORLD_ZOOMS ? 1.0f : cosf((float)map_clat * DEG2RAD);
    map_x0 = 0;
    map_x1 = LCD_W - 1;
    map_y0 = FH;
    map_y1 = LCD_H - FH - 1;
}

/* Latitude of the centre of the view, degrees. */
double map_lat(void)
{
    return map_clat;
}

/* Longitude of the centre of the view, degrees. */
double map_lon(void)
{
    return map_clon;
}

/* Kilometres per pixel (along a meridian) at the current zoom. */
float map_kmpp(void)
{
    return KM_PER_DEG / map_ppd;
}

/* Length in km of the scale bar: the shortest round length that is at least
 * BAR_MIN_PX pixels long (the longest one if none is). Also the spacing of the range rings. */
float map_bar_km(void)
{
    static const float nice[] = { 0.01f, 0.02f, 0.05f, 0.1f, 0.2f, 0.5f, 1, 2, 5, 10, 20, 50, 100, 200, 500,
                                  1000, 2000, 5000 };
    float km = nice[0], kmpp = map_kmpp();
    for (int i = 0; i < ARRAY_N(nice); i++) {
        km = nice[i];
        if (nice[i] / kmpp >= BAR_MIN_PX)
            break;
    }
    return km;
}

/* Projects a position to screen pixels. The longitude difference from the centre is taken
 * the short way round the globe; far away points are clamped so that they stay valid ints. */
void map_xy(double lat, double lon, int *x, int *y)
{
    double dlon = lon - map_clon;
    if (dlon > 180)
        dlon -= 360;
    else if (dlon < -180)
        dlon += 360;
    double fx = (map_x0 + map_x1) * 0.5 + dlon * map_ppd * map_kx;
    double fy = (map_y0 + map_y1) * 0.5 - (lat - map_clat) * map_ppd;
    *x = (int)CLAMP(fx, -XY_LIMIT, XY_LIMIT);
    *y = (int)CLAMP(fy, -XY_LIMIT, XY_LIMIT);
}

/* Moves a centre by one arrow key (K_UP, K_DOWN, K_LEFT, K_RIGHT) at zoom index zi:
 * PAN_STEP_PX pixels, with the longitude wrapping at the date line. */
void map_pan(int key, int zi, double *lat, double *lon)
{
    double step = PAN_STEP_PX / map_zooms[CLAMP(zi, 0, MAP_ZOOMS - 1)];
    double k = MAX(cos(*lat * DEG2RAD), MIN_COS_LAT);
    if (key == K_UP) {
        *lat = MIN(*lat + step, LAT_LIMIT);
    } else if (key == K_DOWN) {
        *lat = MAX(*lat - step, -LAT_LIMIT);
    } else if (key == K_LEFT) {
        *lon -= step / k;
        if (*lon < -180)
            *lon += 360;
    } else if (key == K_RIGHT) {
        *lon += step / k;
        if (*lon > 180)
            *lon -= 360;
    }
}

/* The closest zoom index at which span degrees of latitude take at most FIT_MAX_PX pixels.
 * The position is not used: the answer only depends on the span. */
int map_fit(double lat, double lon, float span)
{
    int zi = MAP_ZOOMS - FIT_START_BACK;
    (void)lat;
    (void)lon;
    while (zi > 0 && span * map_zooms[zi] > FIT_MAX_PX)
        zi--;
    return zi;
}

/* The current GPS position. Returns false (and leaves lat/lon alone) when there is no fix;
 * either pointer may be NULL. */
bool map_gps(double *lat, double *lon)
{
    if (!gps.fix)
        return false;
    if (lat)
        *lat = gps.lat;
    if (lon)
        *lon = gps.lon;
    return true;
}

/* Great-circle distance in km between two positions (haversine formula).
 * If bearing is not NULL it receives the initial course from the first to the second, 0..360 degrees. */
float map_dist(double la1, double lo1, double la2, double lo2, float *bearing)
{
    float phi1 = (float)la1 * DEG2RAD, phi2 = (float)la2 * DEG2RAD;
    float dlon = (float)(lo2 - lo1) * DEG2RAD, dlat = (float)(la2 - la1) * DEG2RAD;
    float a = sinf(dlat / 2), b = sinf(dlon / 2);
    float h = a * a + cosf(phi1) * cosf(phi2) * b * b;
    if (bearing) {
        float y = sinf(dlon) * cosf(phi2);
        float x = cosf(phi1) * sinf(phi2) - sinf(phi1) * cosf(phi2) * cosf(dlon);
        float br = atan2f(y, x) / DEG2RAD;
        *bearing = br < 0 ? br + 360 : br;
    }
    return EARTH_DIAMETER_KM * asinf(sqrtf(h > 1 ? 1 : h));
}

/* Writes a distance for people: metres below 1 km, one decimal below 100 km, whole km above. */
void map_dist_text(float km, char *buf, size_t n)
{
    if (km < 1)
        snprintf(buf, n, "%dm", (int)(km * 1000 + 0.5f));
    else if (km < 100)
        snprintf(buf, n, "%d.%dkm", (int)km, (int)(km * 10) % 10);
    else
        snprintf(buf, n, "%dkm", (int)km);
}
