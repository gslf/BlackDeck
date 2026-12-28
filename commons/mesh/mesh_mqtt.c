/* BlackDeck - mesh core: the MQTT gateway.
 *
 * When the running protocol supports it (Meshtastic does) and the user enabled
 * it, the device keeps one connection to an MQTT broker over WiFi: packets
 * heard on the radio can be published and packets received from the broker
 * handed to the protocol module. This file decides when the connection should
 * exist and pumps it; the wire protocol is in mqtt.c, the topics and the
 * payloads are the protocol module's business (mqtt_subs / mqtt_rx). */
#include "mesh/mesh_i.h"
#include "mesh/mqtt.h"

/* Longest topic the protocol module can ask to subscribe to (fixed by mesh_proto_t.mqtt_subs). */
#define TOPIC_MAX 80

/* Topics subscribed to: one per channel, plus one more for direct traffic. */
#define TOPICS_MAX (MESH_CHANS + 1)

/* Is there a network connection the broker can be reached through? */
static bool net_ok(void)
{
#ifdef BD_SIM
    return getenv("BD_NET") != NULL;         /* the simulator's WiFi is fake; this uses the host network */
#else
    return hal_wifi_state() == WIFI_CONNECTED;
#endif
}

/* mqtt.c callback: a publish arrived from the broker; pass it to the protocol module. */
static void on_mqtt(const char *topic, const uint8_t *payload, int len)
{
    const mesh_proto_t *proto = mesh_proto();

    if (proto && proto->mqtt_rx)
        proto->mqtt_rx(topic, payload, len);
}

/* Open the connection when it is wanted (protocol with MQTT support running,
 * gateway enabled, broker configured, network up), close it when it is not,
 * and keep it going in between. The topics are subscribed again after every
 * (re)connection. */
void mesh_mqtt_pump(uint32_t now)
{
    static bool begun;                       /* mqtt_begin() was called and not yet mqtt_end() */
    static bool was_up;                      /* connected at the previous call */
    const mesh_proto_t *proto = mesh_proto();

    bool want = proto && proto->mqtt_subs && mcfg.mqtt_on && mcfg.mqtt_host[0] && net_ok();
    if (!want) {
        if (begun) {
            mqtt_end();
            begun = was_up = false;
        }
        return;
    }

    if (!begun) {
        char id[24];                         /* client id: "bd-" and the last 5 bytes of the MAC */
        snprintf(id, sizeof id, "bd-%02x%02x%02x%02x%02x", mesh_self.mac[1], mesh_self.mac[2],
                 mesh_self.mac[3], mesh_self.mac[4], mesh_self.mac[5]);
        mqtt_begin(mcfg.mqtt_host, id, mcfg.mqtt_user, mcfg.mqtt_pass, on_mqtt);
        begun = true;
        was_up = false;
    }

    mqtt_poll(now);

    bool up = mqtt_connected();
    if (up && !was_up) {                     /* just connected: subscribe */
        static char topics[TOPICS_MAX][TOPIC_MAX];
        int n = proto->mqtt_subs(topics, TOPICS_MAX);
        for (int i = 0; i < n; i++)
            mqtt_subscribe(topics[i]);
    }
    was_up = up;
}

/* True while the gateway is enabled and connected to the broker. */
bool mesh_mqtt_up(void)
{
    return mesh_proto() && mcfg.mqtt_on && mqtt_connected();
}

/* Publish a payload on a topic. Returns false when the gateway is not
 * connected or the message could not be sent. */
bool mesh_mqtt_pub(const char *topic, const uint8_t *payload, int len)
{
    return mesh_mqtt_up() && mqtt_publish(topic, payload, len);
}

/* One-line state of the gateway for the user interface. */
const char *mesh_mqtt_status(void)
{
    const mesh_proto_t *proto = mesh_proto();

    if (!mcfg.mqtt_on)
        return "off";
    if (!proto || !proto->mqtt_subs)
        return "Meshtastic only";
    if (!net_ok())
        return "waiting for WiFi";
    return mqtt_state();
}
