/* BlackDeck - minimal MQTT 3.1.1 client: one connection, QoS 0, plain TCP,
 * non-blocking (call mqtt_poll() often). Enough for a Meshtastic gateway.
 * Used by the mesh core (mesh_mqtt.c); implemented in mqtt.c. */
#ifndef BD_MQTT_H
#define BD_MQTT_H
#include <stdbool.h>
#include <stdint.h>

/* Called for every publish received from the broker. `topic` is zero
 * terminated; `payload` is only valid during the call. */
typedef void (*mqtt_msg_fn)(const char *topic, const uint8_t *payload, int len);

/* Start the client (ending any previous connection): `host_port` is "host" or
 * "host:port" (default 1883); `user` / `pass` may be NULL or empty. The
 * connection is made, and remade after a failure, by mqtt_poll(). */
void mqtt_begin(const char *host_port, const char *client_id, const char *user, const char *pass,
                mqtt_msg_fn fn);

/* Disconnect and stop. */
void mqtt_end(void);

/* Drive the connection; `now_ms` is a monotonic millisecond clock. */
void mqtt_poll(uint32_t now_ms);

/* True while the session with the broker is established. */
bool mqtt_connected(void);

/* Subscribe to a topic filter (QoS 0). False if not connected or the topic is too long (120). */
bool mqtt_subscribe(const char *topic);

/* Publish (QoS 0). False if not connected, the topic is longer than 120 or the
 * payload longer than 900 bytes, or the send failed. */
bool mqtt_publish(const char *topic, const uint8_t *payload, int len);

/* Short state text for the user interface:
 * "off", "connecting", "connected", "no answer", "refused", ... */
const char *mqtt_state(void);

#endif
