/* MQTT client test against tools/mesh/mqtt_broker.py (run from the repository root):
 *   python3 tools/mesh/mqtt_broker.py 18830 &
 *   gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -Icommons -Iflavours/tdeck -o /tmp/mqtt_test \
 *       tools/mesh/mqtt_test.c commons/mesh/mqtt.c && /tmp/mqtt_test 18830 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "mesh/mqtt.h"
static int got_echo, got_after, got_big, fails;
static uint32_t ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
static void on_msg(const char *topic, const uint8_t *p, int n)
{
    if (!strcmp(topic, "t/a") && n == 5 && !memcmp(p, "hello", 5)) got_echo++;
    if (!strcmp(topic, "t/after") && n == 5 && !memcmp(p, "small", 5)) got_after++;
    if (!strcmp(topic, "t/big")) got_big++;
}
static void run(int msec) { for (uint32_t t0 = ms(); ms() - t0 < (uint32_t)msec; usleep(2000)) mqtt_poll(ms()); }
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
int main(int argc, char **argv)
{
    char host[40];
    snprintf(host, sizeof host, "127.0.0.1:%s", argc > 1 ? argv[1] : "18830");
    mqtt_begin(host, "bd-test", "meshdev", "wrong", on_msg);
    run(600);
    CHECK(!mqtt_connected()); CHECK(!strcmp(mqtt_state(), "refused"));
    CHECK(!mqtt_publish("t/a", (const uint8_t *)"x", 1));
    mqtt_begin(host, "bd-test", "meshdev", "large4cats", on_msg);
    run(600);
    CHECK(mqtt_connected());
    CHECK(mqtt_subscribe("t/#"));
    CHECK(mqtt_publish("t/a", (const uint8_t *)"hello", 5));
    run(1500);
    CHECK(got_echo == 1); CHECK(got_big == 0); CHECK(got_after == 1);
    uint8_t big[900]; memset(big, 7, sizeof big);
    CHECK(mqtt_publish("t/b", big, 900)); CHECK(!mqtt_publish("t/b", big, 901));
    run(300);
    CHECK(mqtt_connected());
    mqtt_end();
    CHECK(!mqtt_connected()); CHECK(!strcmp(mqtt_state(), "off"));
    mqtt_begin("127.0.0.1:1", "bd-test", "", "", on_msg);          /* nothing listens there */
    run(400);
    CHECK(!mqtt_connected());
    mqtt_begin("no-such-host.invalid", "bd-test", "", "", on_msg);
    run(300);
    CHECK(!strcmp(mqtt_state(), "server not found"));
    mqtt_end();
    printf(fails ? "FAILED (%d)\n" : "mqtt: all checks passed\n", fails);
    return fails != 0;
}
