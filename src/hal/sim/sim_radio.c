/* BlackDeck - desktop simulator HAL: fake radios (Bluetooth is in sim_bt.c).
 *
 * WiFi:      a fixed list of networks; "HomeNet" accepts the password "password", "Cafe Free"
 *            and "Hilltop WiFi" are open, everything else fails to connect.
 * GPS:       a fix at BD_GPS=lat,lon (default near Como), optionally moving (BD_GPS_KMH).
 * LoRa:      nothing is on the air. The script command "radio HEX" injects a received packet;
 *            with BD_RADIO_LOG set, the configuration and every transmitted packet are printed
 *            to stderr so tests can look at them.
 * Identity:  fixed MAC address and "entropy", so runs are reproducible; BD_SIM_ID=n gives a
 *            second, different device. */
#include <math.h>
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/sim/sim_i.h"

/* -------------------------------------------------------------------- wifi */
#define WIFI_SCAN_MS 600                     /* how long a scan pretends to take */
#define WIFI_JOIN_MS 1200                    /* how long a connection attempt takes */

static bool wifi_on, gps_on;
static int wifi_st = WIFI_OFF;               /* WIFI_* state */
static uint32_t wifi_t;                      /* when the current connection attempt started */
static char wifi_cur[33];                    /* network being joined */
static bool wifi_good;                       /* the attempt will succeed (right network / password) */

/* Switch the fake WiFi on or off. */
bool hal_wifi_set(bool on)
{
    wifi_on = on;
    wifi_st = on ? WIFI_IDLE : WIFI_OFF;
    return true;
}

/* Return the fixed list of networks after a short "scan"; -1 if WiFi is off. */
int hal_wifi_scan(hal_ap_t *aps, int max)
{
    static const hal_ap_t fake[] = { { "HomeNet", -48, 1 }, { "Cafe Free", -67, 0 },
        { "Vodafone-A1B2C3", -74, 1 }, { "TP-Link_5F20", -81, 1 }, { "Hilltop WiFi", -88, 0 } };
    if (!wifi_on)
        return -1;
    hal_sleep(WIFI_SCAN_MS);
    int n = MIN(max, ARRAY_N(fake));
    memcpy(aps, fake, n * sizeof *aps);
    return n;
}

/* Start a connection attempt; hal_wifi_state() decides its outcome a little later. */
bool hal_wifi_join(const char *ssid, const char *pass)
{
    if (!wifi_on)
        return false;
    bd_strlcpy(wifi_cur, ssid, sizeof wifi_cur);
    wifi_good = !strcmp(ssid, "Cafe Free") || !strcmp(ssid, "Hilltop WiFi") ||
                (!strcmp(ssid, "HomeNet") && !strcmp(pass, "password"));
    wifi_st = WIFI_CONNECTING;
    wifi_t = hal_ms();
    return true;
}

/* Disconnect (WiFi stays on). */
void hal_wifi_leave(void)
{
    if (wifi_on)
        wifi_st = WIFI_IDLE;
}

/* Current WIFI_* state; a connection attempt resolves WIFI_JOIN_MS after it started. */
int hal_wifi_state(void)
{
    if (wifi_st == WIFI_CONNECTING && hal_ms() - wifi_t > WIFI_JOIN_MS)
        wifi_st = wifi_good ? WIFI_CONNECTED : WIFI_FAILED;
    return wifi_st;
}

/* Name, address and signal of the current connection (empty strings while not connected). */
void hal_wifi_info(char *ssid, int sn, char *ip, int in, int *rssi)
{
    bd_strlcpy(ssid, wifi_st == WIFI_CONNECTED ? wifi_cur : "", sn);
    bd_strlcpy(ip, wifi_st == WIFI_CONNECTED ? "192.168.1.42" : "", in);
    *rssi = -50;
}

/* The host clock is already right. */
void hal_ntp_start(void)
{
}

/* --------------------------------------------------------------------- gps */

/* Switch the fake receiver on or off. */
void hal_gps_set(bool on)
{
    gps_on = on;
}

/* Once a second, write a GGA and an RMC sentence for the simulated position into buf (max
 * bytes). Returns the number of bytes, 0 in between or while the receiver is off. */
int hal_gps_read(char *buf, int max)
{
    static uint32_t last;                     /* time of the last pair of sentences */
    if (!gps_on || hal_ms() - last < 1000)
        return 0;
    last = hal_ms();
    /* a fix at BD_GPS=lat,lon (default near Como), walking north-east at BD_GPS_KMH km/h
     * (default: standing still) */
    static double lat0 = 45.815, lon0 = 9.19, kmh = -1;   /* kmh < 0: environment not read yet */
    static uint32_t t0;                       /* when the walk started */
    if (kmh < 0) {
        const char *e = getenv("BD_GPS"), *v = getenv("BD_GPS_KMH");
        if (e)
            sscanf(e, "%lf,%lf", &lat0, &lon0);
        kmh = v ? atof(v) : 0;
        t0 = hal_ms();
    }
    double km = kmh * (hal_ms() - t0) / 3600000.0;        /* distance walked so far */
    /* north-east: cos 45 deg = 0.7071 of the distance on each axis; one degree of latitude is
     * 111.32 km, one of longitude shrinks with the cosine of the latitude */
    double lat = lat0 + km * 0.7071 / 111.32;
    double lon = lon0 + km * 0.7071 / (111.32 * cos(lat0 * 3.14159265 / 180));

    /* NMEA wants degrees and decimal minutes (ddmm.mmm) plus a hemisphere letter; speed in knots */
    char body[2][96];
    snprintf(body[0], sizeof body[0], "GPGGA,123519,%02d%06.3f,%c,%03d%06.3f,%c,1,08,0.9,122.4,M,46.9,M,,",
             (int)fabs(lat), (fabs(lat) - (int)fabs(lat)) * 60, lat < 0 ? 'S' : 'N',
             (int)fabs(lon), (fabs(lon) - (int)fabs(lon)) * 60, lon < 0 ? 'W' : 'E');
    snprintf(body[1], sizeof body[1], "GPRMC,123519,A,%02d%06.3f,%c,%03d%06.3f,%c,%05.1f,045.0,291126,,",
             (int)fabs(lat), (fabs(lat) - (int)fabs(lat)) * 60, lat < 0 ? 'S' : 'N',
             (int)fabs(lon), (fabs(lon) - (int)fabs(lon)) * 60, lon < 0 ? 'W' : 'E', kmh / 1.852);
    int n = 0;
    for (int i = 0; i < 2; i++) {
        uint8_t sum = 0;                      /* NMEA checksum: XOR of everything between '$' and '*' */
        for (const char *c = body[i]; *c; c++)
            sum ^= (uint8_t)*c;
        n += snprintf(buf + n, max - n, "$%s*%02X\r\n", body[i], sum);
    }
    return n;
}

/* -------------------------------------------------------------------- lora */
/* fake LoRa radio: `radio HEX` in a script injects a received packet; what the
 * firmware transmits is printed (and counted) so tests can look at it */
#define RADIO_QUEUE_LEN 8                    /* injected packets waiting (one slot stays free) */

static struct {
    uint8_t len, data[255];
} radio_queue[RADIO_QUEUE_LEN];              /* ring buffer: read at head, write at tail */
static int radio_head, radio_tail;
static int radio_on;                         /* 1 between hal_lora_start() and hal_lora_sleep() */

/* Stop the fake radio; it is always "found". */
int hal_lora_sleep(void)
{
    radio_on = 0;
    return 1;
}

/* Start the fake radio; with BD_RADIO_LOG the configuration is printed. */
bool hal_lora_start(const hal_lora_cfg_t *c)
{
    radio_on = 1;
    if (getenv("BD_RADIO_LOG"))
        fprintf(stderr, "radio: %u Hz bw %u sf %d cr 4/%d sync %02x %d dBm\n", (unsigned)c->freq_hz,
                (unsigned)c->bw_hz, c->sf, c->cr, c->sync, c->power_dbm);
    return true;
}

/* "Transmit" a packet: with BD_RADIO_LOG it is printed as "tx LEN:HEX". */
bool hal_lora_send(const uint8_t *buf, int len)
{
    if (!radio_on)
        return false;
    if (getenv("BD_RADIO_LOG")) {
        fprintf(stderr, "tx %d:", len);
        for (int i = 0; i < len; i++)
            fprintf(stderr, "%02x", buf[i]);
        fprintf(stderr, "\n");
    }
    return true;
}

/* Hand out the next injected packet with a fixed signal report (-92 dBm, 5 dB SNR). */
int hal_lora_recv(uint8_t *buf, int max, int *rssi, int *snr_db)
{
    if (!radio_on || radio_head == radio_tail)
        return 0;
    int n = MIN(radio_queue[radio_head].len, max);
    memcpy(buf, radio_queue[radio_head].data, (size_t)n);
    radio_head = (radio_head + 1) % RADIO_QUEUE_LEN;
    if (rssi)
        *rssi = -92;
    if (snr_db)
        *snr_db = 5;
    return n;
}

/* The fake channel is always free. */
bool hal_lora_busy(void)
{
    return false;
}

/* Queue a packet given as a string of hex digits as if it had been received; dropped if the
 * queue is full. Used by the script command "radio". */
void sim_radio_inject(const char *hex)
{
    int n = 0, next = (radio_tail + 1) % RADIO_QUEUE_LEN;
    unsigned v;
    if (next == radio_head)
        return;
    while (n < 255 && sscanf(hex + 2 * n, "%2x", &v) == 1)
        radio_queue[radio_tail].data[n++] = (uint8_t)v;
    radio_queue[radio_tail].len = (uint8_t)n;
    radio_tail = next;
}

/* ---------------------------------------------------------------- identity */

/* fixed values keep tests reproducible; BD_SIM_ID=n gives a second, different device */
static int sim_id(void)
{
    const char *e = getenv("BD_SIM_ID");
    return e ? atoi(e) : 0;
}

/* Deterministic stand-in for hardware entropy: depends on the position in the buffer, the
 * device id and a counter that advances with every byte handed out. */
void hal_entropy(uint8_t *buf, size_t n)
{
    static unsigned c;
    for (size_t i = 0; i < n; i++)
        buf[i] = (uint8_t)(0xA5 ^ (i * 37) ^ (sim_id() * 91) ^ (c++ * 13));
}

/* Fixed MAC address; BD_SIM_ID is added to its last byte. */
void hal_dev_mac(uint8_t mac[6])
{
    static const uint8_t m[6] = { 0x24, 0x58, 0x7c, 0xb1, 0xd0, 0xc5 };
    memcpy(mac, m, 6);
    mac[5] = (uint8_t)(mac[5] + sim_id());
}
