/* BlackDeck - minimal MQTT 3.1.1 client (see mqtt.h). BSD sockets: the same code
 * runs on lwIP (ESP-IDF) and on the desktop simulator.
 *
 * One connection, driven as a small state machine by mqtt_poll():
 *
 *   OFF -> WAIT -> CONNECTING -> HELLO -> UP
 *           ^          |           |       |
 *           +----------+-----------+-------+   any failure: close, retry later
 *
 * WAIT        nothing open; a new attempt starts when the retry time comes
 * CONNECTING  non-blocking TCP connect in progress
 * HELLO       CONNECT packet sent, waiting for the broker's CONNACK
 * UP          session established: publish, subscribe, keep-alive pings
 *
 * Nothing here blocks for long: the socket is non-blocking, sends wait a few
 * milliseconds at most, and received bytes are consumed as they come. This
 * file depends on nothing else in the firmware, so it can be tested on its own
 * (tools/mesh/mqtt_test.c). */
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include "mesh/mqtt.h"

#define RX_MAX       1024                    /* receive buffer; larger publishes are skipped, not buffered */
#define KEEPALIVE    60                      /* keep-alive interval announced to the broker, seconds */
#define DEFAULT_PORT 1883
#define TOPIC_OUT_MAX   120                  /* longest topic we publish or subscribe to */
#define PAYLOAD_OUT_MAX 900                  /* longest payload we publish */
#define TOPIC_IN_MAX    128                  /* buffer for a received topic (and its terminator) */

/* Timing, milliseconds. */
#define RETRY_MS           20000             /* pause after a failure before connecting again */
#define CONNECT_TIMEOUT_MS 10000             /* TCP connect */
#define CONNACK_TIMEOUT_MS 8000              /* broker's answer to our CONNECT */
#define PING_EVERY_MS      (KEEPALIVE * 500u)    /* ping at half the keep-alive interval */
#define SILENCE_MAX_MS     (KEEPALIVE * 2000u)   /* nothing received for twice the interval: lost */
#define SEND_WAIT_US       10000             /* one wait for the socket to accept more data */
#define SEND_WAITS_MAX     40                /* such waits per packet before giving up (0.4 s) */

/* How many times mqtt_poll() reads from the socket in one call. */
#define RX_ROUNDS 8

/* First byte of the MQTT control packets we use: type in the high nibble, flags in the low one. */
enum {
    PKT_CONNECT    = 0x10,
    PKT_CONNACK    = 0x20,
    PKT_PUBLISH    = 0x30,                   /* QoS 0, no retain, as we send it */
    PKT_SUBSCRIBE  = 0x82,                   /* the flags 0010 are mandatory */
    PKT_PINGREQ    = 0xC0,
    PKT_DISCONNECT = 0xE0,
    PKT_TYPE_MASK  = 0xF0,
    /* QoS bits of a received PUBLISH: non-zero = it carries a packet id */
    PUBLISH_QOS_MASK = 0x06
};

/* Connect flags of the CONNECT packet. */
enum { CONNECT_CLEAN_SESSION = 0x02, CONNECT_PASSWORD = 0x40, CONNECT_USER = 0x80 };

/* Connection states (see the top of the file). */
enum { ST_OFF, ST_WAIT, ST_CONNECTING, ST_HELLO, ST_UP };

/* The one connection. */
static struct {
    int      st, fd;                         /* ST_*; socket, -1 when closed */
    char     host[64], id[24], user[24], pass[24];
    uint16_t port;
    mqtt_msg_fn fn;                          /* called for every publish received */
    uint32_t t_state;                        /* when the current state was entered */
    uint32_t t_rx;                           /* when something was last received */
    uint32_t t_ping;                         /* when the last ping was sent */
    uint32_t retry_at;                       /* ST_WAIT: when to try again */
    uint16_t pkt_id;                         /* id of the last SUBSCRIBE */
    int      rxn;                            /* bytes buffered */
    uint32_t skip;                           /* bytes of an oversized packet still to drop */
    const char *why;                         /* state text while not connected (mqtt_state()) */
    uint8_t  rx[RX_MAX];
} M = { .fd = -1, .why = "off" };

/* Close the connection after a failure and schedule a new attempt; `why` is
 * what mqtt_state() reports meanwhile. */
static void drop(const char *why, uint32_t now)
{
    if (M.fd >= 0)
        close(M.fd);
    M.fd = -1;
    M.rxn = 0;
    M.skip = 0;
    if (M.st != ST_OFF) {
        M.st = ST_WAIT;
        M.retry_at = now + RETRY_MS;
        M.why = why;
    }
}

/* Send `n` bytes on the non-blocking socket, waiting briefly whenever it cannot
 * take more. Returns false on a socket error or when the data could not be
 * sent within the allowed number of waits. */
static bool send_all(const uint8_t *b, int n)
{
    for (int tries = 0; n > 0 && tries < SEND_WAITS_MAX; ) {
        int w = (int)send(M.fd, b, (size_t)n, 0);
        if (w > 0) {
            b += w;
            n -= w;
            continue;
        }
        if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            return false;
        fd_set ws;
        struct timeval tv = { 0, SEND_WAIT_US };
        FD_ZERO(&ws);
        FD_SET(M.fd, &ws);
        select(M.fd + 1, NULL, &ws, NULL, &tv);
        tries++;
    }
    return n == 0;
}

/* Write an MQTT string (16-bit big-endian length, then the bytes) at `p`.
 * Returns the number of bytes written. */
static int put_str(uint8_t *p, const char *s)
{
    size_t n = strlen(s);
    p[0] = (uint8_t)(n >> 8);
    p[1] = (uint8_t)n;
    memcpy(p + 2, s, n);
    return (int)n + 2;
}

/* Write `len` at `p` as an MQTT variable-length integer (7 bits per byte, low
 * bits first, top bit set on every byte but the last). Returns the bytes written. */
static int put_len(uint8_t *p, int len)
{
    int n = 0;
    do {
        uint8_t b = (uint8_t)(len & 0x7F);
        len >>= 7;
        p[n++] = (uint8_t)(b | (len ? 0x80 : 0));
    } while (len);
    return n;
}

/* Send the CONNECT packet: protocol "MQTT" level 4, clean session, our client
 * id and, when set, user name and password. */
static bool hello(void)
{
    uint8_t b[160];
    int n = 0, body;
    uint8_t flags = CONNECT_CLEAN_SESSION;

    if (M.user[0])
        flags |= CONNECT_USER;
    if (M.pass[0])
        flags |= CONNECT_PASSWORD;
    /* variable header (10 bytes) + client id + optional user + optional password */
    body = 10 + 2 + (int)strlen(M.id) + (M.user[0] ? 2 + (int)strlen(M.user) : 0)
         + (M.pass[0] ? 2 + (int)strlen(M.pass) : 0);

    b[n++] = PKT_CONNECT;
    n += put_len(b + n, body);
    n += put_str(b + n, "MQTT");
    b[n++] = 4;                              /* protocol level: 3.1.1 */
    b[n++] = flags;
    b[n++] = 0;                              /* keep-alive, high byte */
    b[n++] = KEEPALIVE;                      /* keep-alive, low byte */
    n += put_str(b + n, M.id);
    if (M.user[0])
        n += put_str(b + n, M.user);
    if (M.pass[0])
        n += put_str(b + n, M.pass);
    return send_all(b, n);
}

/* Start (or restart) the client towards "host" or "host:port" (default port
 * 1883). `user` and `pass` may be NULL or empty. `fn` is called for every
 * publish received. The connection is made by the following mqtt_poll() calls. */
void mqtt_begin(const char *host_port, const char *client_id, const char *user, const char *pass,
                mqtt_msg_fn fn)
{
    mqtt_end();
    snprintf(M.host, sizeof M.host, "%s", host_port);
    M.port = DEFAULT_PORT;
    char *colon = strrchr(M.host, ':');
    if (colon) {
        *colon = 0;
        int port = atoi(colon + 1);
        if (port > 0 && port < 65536)
            M.port = (uint16_t)port;
    }
    snprintf(M.id, sizeof M.id, "%s", client_id);
    snprintf(M.user, sizeof M.user, "%s", user ? user : "");
    snprintf(M.pass, sizeof M.pass, "%s", pass ? pass : "");
    M.fn = fn;
    M.st = ST_WAIT;
    M.retry_at = 0;
    M.why = "connecting";
}

/* Stop the client: say goodbye to the broker if connected, and close. */
void mqtt_end(void)
{
    if (M.fd >= 0) {
        static const uint8_t bye[2] = { PKT_DISCONNECT, 0 };
        if (M.st == ST_UP)
            send_all(bye, 2);
        close(M.fd);
    }
    M.fd = -1;
    M.st = ST_OFF;
    M.rxn = 0;
    M.skip = 0;
    M.why = "off";
}

/* True while the session with the broker is established. */
bool mqtt_connected(void)
{
    return M.st == ST_UP;
}

/* Short text describing the connection: "off", "connecting", "connected", or
 * the reason of the last failure. */
const char *mqtt_state(void)
{
    return M.st == ST_UP ? "connected" : M.st == ST_OFF ? "off" : M.why;
}

/* ST_WAIT -> ST_CONNECTING: resolve the host (IPv4) and begin a non-blocking connect. */
static void start(uint32_t now)
{
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *res = NULL;
    char port[8];

    snprintf(port, sizeof port, "%u", M.port);
    M.why = "connecting";
    if (getaddrinfo(M.host, port, &hints, &res) != 0 || !res) {
        drop("server not found", now);
        return;
    }
    M.fd = socket(res->ai_family, res->ai_socktype, 0);
    if (M.fd < 0) {
        freeaddrinfo(res);
        drop("no socket", now);
        return;
    }
    fcntl(M.fd, F_SETFL, fcntl(M.fd, F_GETFL, 0) | O_NONBLOCK);
    int r = connect(M.fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (r != 0 && errno != EINPROGRESS) {
        drop("no answer", now);
        return;
    }
    M.st = ST_CONNECTING;
    M.t_state = now;
}

/* Handle one complete packet: `type` is its first byte, `body` / `len` what
 * follows the length field. Only CONNACK and PUBLISH matter to us. */
static void packet(int type, const uint8_t *body, int len)
{
    if (type == PKT_CONNACK) {
        if (len >= 2 && body[1] == 0)        /* return code 0: accepted */
            M.st = ST_UP;
        else
            M.why = "refused";
    } else if ((type & PKT_TYPE_MASK) == PKT_PUBLISH) {   /* QoS 0 is all we subscribe with */
        if (len < 2)
            return;
        int topic_len = body[0] << 8 | body[1];
        int off = 2 + topic_len + ((type & PUBLISH_QOS_MASK) ? 2 : 0);   /* start of the payload */
        char topic[TOPIC_IN_MAX];
        if (topic_len >= (int)sizeof topic || off > len)
            return;
        memcpy(topic, body + 2, (size_t)topic_len);
        topic[topic_len] = 0;
        if (M.fn)
            M.fn(topic, body + off, len - off);
    }
}

/* Read what the socket has (a few rounds at most) and handle every complete
 * packet in the buffer. A packet too big for the buffer is not stored: its
 * bytes are counted in M.skip and thrown away as they arrive. */
static void pump(uint32_t now)
{
    for (int rounds = 0; rounds < RX_ROUNDS && M.fd >= 0; rounds++) {
        uint8_t tmp[256];                    /* where skipped bytes go */
        int room = M.skip ? (int)sizeof tmp : RX_MAX - M.rxn;
        int n = (int)recv(M.fd, M.skip ? tmp : M.rx + M.rxn,
                          (size_t)(M.skip ? (M.skip < sizeof tmp ? M.skip : sizeof tmp) : (size_t)room), 0);
        if (n == 0) {
            drop("closed by server", now);
            return;
        }
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
                drop("connection lost", now);
            return;
        }
        M.t_rx = now;
        if (M.skip) {
            M.skip -= (uint32_t)n;
            continue;
        }
        M.rxn += n;

        while (M.rxn >= 2) {
            /* fixed header: type byte, then the remaining length in 1..4 bytes */
            int len = 0, hl = 1, shift = 0;  /* hl: header length so far */
            bool complete = false;
            while (hl < M.rxn && hl <= 4) {
                uint8_t b = M.rx[hl++];
                len |= (b & 0x7F) << shift;
                shift += 7;
                if (!(b & 0x80)) {
                    complete = true;
                    break;
                }
            }
            if (!complete) {
                if (hl > 4) {                /* a length of more than 4 bytes is not MQTT */
                    drop("bad data", now);
                    return;
                }
                break;                       /* the rest of the header has not arrived yet */
            }
            if (hl + len > RX_MAX) {         /* too big for us: throw it away as it arrives */
                M.skip = (uint32_t)(hl + len - M.rxn);
                M.rxn = 0;
                break;
            }
            if (M.rxn < hl + len)
                break;                       /* the rest of the packet has not arrived yet */
            packet(M.rx[0], M.rx + hl, len);
            if (M.fd < 0)
                return;
            memmove(M.rx, M.rx + hl + len, (size_t)(M.rxn - hl - len));
            M.rxn -= hl + len;
        }
    }
}

/* Drive the connection; call often with the current time in ms. Starts and
 * completes connection attempts, receives, enforces the timeouts and sends
 * the keep-alive pings. */
void mqtt_poll(uint32_t now)
{
    if (M.st == ST_OFF)
        return;

    if (M.st == ST_WAIT) {
        if ((int32_t)(now - M.retry_at) >= 0)
            start(now);
        return;
    }

    /* the socket turns writable when the connect ends, well or badly */
    if (M.st == ST_CONNECTING) {
        fd_set ws;
        struct timeval tv = { 0, 0 };
        FD_ZERO(&ws);
        FD_SET(M.fd, &ws);
        if (select(M.fd + 1, NULL, &ws, NULL, &tv) > 0) {
            int err = 0;
            socklen_t el = sizeof err;
            getsockopt(M.fd, SOL_SOCKET, SO_ERROR, &err, &el);
            if (err || !hello()) {
                drop("no answer", now);
                return;
            }
            M.st = ST_HELLO;
            M.t_state = M.t_rx = M.t_ping = now;
        } else if (now - M.t_state > CONNECT_TIMEOUT_MS) {
            drop("no answer", now);
        }
        return;
    }

    pump(now);
    if (M.fd < 0)
        return;

    if (M.st == ST_HELLO && now - M.t_state > CONNACK_TIMEOUT_MS) {
        /* a CONNACK with an error code left "refused" in M.why */
        drop(M.why[0] == 'r' ? "refused" : "no answer", now);
        return;
    }
    if (M.st == ST_UP) {
        if (now - M.t_ping > PING_EVERY_MS) {
            static const uint8_t ping[2] = { PKT_PINGREQ, 0 };
            M.t_ping = now;
            if (!send_all(ping, 2)) {
                drop("connection lost", now);
                return;
            }
        }
        if (now - M.t_rx > SILENCE_MAX_MS)
            drop("connection lost", now);
    }
}

/* Subscribe to a topic filter with QoS 0. Returns false when not connected,
 * the topic is too long or the packet could not be sent. */
bool mqtt_subscribe(const char *topic)
{
    uint8_t b[140];
    int n = 0, topic_len = (int)strlen(topic);

    if (M.st != ST_UP || topic_len > TOPIC_OUT_MAX)
        return false;
    if (!++M.pkt_id)                         /* packet id 0 is not allowed */
        M.pkt_id = 1;
    b[n++] = PKT_SUBSCRIBE;
    n += put_len(b + n, 2 + 2 + topic_len + 1);   /* packet id + topic string + QoS byte */
    b[n++] = (uint8_t)(M.pkt_id >> 8);
    b[n++] = (uint8_t)M.pkt_id;
    n += put_str(b + n, topic);
    b[n++] = 0;                              /* QoS 0 */
    return send_all(b, n);
}

/* Publish `len` bytes on a topic with QoS 0. Returns false when not connected
 * or the topic / payload is too long; a send failure also closes the
 * connection, to be retried at the next mqtt_poll(). */
bool mqtt_publish(const char *topic, const uint8_t *payload, int len)
{
    uint8_t b[8 + 128];                      /* fixed header and topic; the payload is sent separately */
    int n = 0, topic_len = (int)strlen(topic);

    if (M.st != ST_UP || topic_len > TOPIC_OUT_MAX || len < 0 || len > PAYLOAD_OUT_MAX)
        return false;
    b[n++] = PKT_PUBLISH;
    n += put_len(b + n, 2 + topic_len + len);
    n += put_str(b + n, topic);
    if (!send_all(b, n) || !send_all(payload, len)) {
        M.st = ST_WAIT;
        close(M.fd);
        M.fd = -1;
        M.why = "connection lost";
        return false;
    }
    return true;
}
