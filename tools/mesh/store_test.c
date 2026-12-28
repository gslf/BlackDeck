/* Stress test of the mesh message store (mesh_msgs.c + mesh_convs.c + mesh_log.c) against a
 * brute-force model. Build and run from the repository root:
 *   gcc -std=gnu11 -g -O1 -fsanitize=address,undefined -Icommons -Iflavours/tdeck -DBD_SIM=1 $(sdl2-config --cflags) \
 *       -o /tmp/store_test tools/mesh/store_test.c commons/mesh/mesh_msgs.c commons/mesh/mesh_convs.c commons/mesh/mesh_log.c
 *   (cd to an empty directory) /tmp/store_test
 */
#include <assert.h>
#include <sys/stat.h>
#include "mesh/mesh_i.h"

/* ---- stubs for the rest of the firmware ---- */
mesh_cfg_t mcfg;
static const mesh_proto_t fake = { "fake" };
const mesh_proto_t *mesh_proto(void) { return &fake; }
const char *mesh_file_path(const char *what, char *buf, size_t n) { snprintf(buf, n, "t.%s", what); return buf; }
FILE *fs_open(const char *p, const char *mode) { return fopen(p, mode); }
bool fs_remove(const char *p) { return remove(p) == 0; }
bool fs_rename(const char *a, const char *b) { return rename(a, b) == 0; }
bool fs_mkdir(const char *p) { return true; }
bool fs_stat(const char *p, uint32_t *size, bool *dir)
{
    struct stat st;
    if (stat(p, &st))
        return false;
    if (size)
        *size = (uint32_t)st.st_size;
    return true;
}
static mesh_node_t node;
mesh_node_t *mesh_node_find(uint32_t id) { return NULL; }
int mesh_node_count(void) { return 0; }
mesh_node_t *mesh_node_at(int i) { return &node; }
uint32_t mesh_now(void) { return 1; }
void sys_beep(int hz, int ms) { }
void ui_toast(const char *fmt, ...) { }
void in_activity(void) { }
size_t bd_strlcpy(char *d, const char *s, size_t n) { snprintf(d, n, "%s", s); return strlen(s); }

/* ---- the model: conversation of a message, brute-force counts ---- */
static uint32_t peer_of(const mesh_msg_t *m)
{
    return !(m->flags & MSG_DM) ? MESH_BROADCAST : (m->flags & MSG_OUT) ? m->to : m->from;
}

static int brute_count(uint32_t peer, int chan, const mesh_msg_t **last)
{
    int n = 0;
    *last = NULL;
    for (int i = 0; i < mesh_msg_count(); i++) {
        const mesh_msg_t *m = mesh_msg_at(i);
        if (peer_of(m) == peer && (peer != MESH_BROADCAST || m->chan == chan)) {
            n++;
            *last = m;
        }
    }
    return n;
}

static void check(void)
{
    uint32_t prev = 0;
    for (int i = 0; i < mesh_msg_count(); i++) {
        assert(mesh_msg_seq(i) > prev);
        prev = mesh_msg_seq(i);
        assert(mesh_msg_find(prev) == i);
    }
    assert(mesh_msg_count() <= MESH_MSGS_MAX);
    assert(mesh_msg_at(mesh_msg_count()) == NULL && mesh_msg_seq(-1) == 0 && mesh_msg_find(prev + 1) == -1);
    const mesh_msg_t *last;
    for (int c = 0; c < MESH_CHANS; c++) {
        assert(mesh_conv_count(MESH_BROADCAST, c) == brute_count(MESH_BROADCAST, c, &last));
        assert(mesh_conv_last(MESH_BROADCAST, c) == last);
    }
    uint32_t ids[64];
    int np = mesh_dm_peers(ids, 64), total = 0;
    for (int p = 1; p <= 40; p++) {
        int n = brute_count((uint32_t)p, 0, &last);
        assert(mesh_conv_count((uint32_t)p, 0) == n && mesh_conv_last((uint32_t)p, 0) == last);
        total += n > 0;
    }
    assert(np == total);
}

static void add_random(int busy_pct)
{
    mesh_msg_t m;
    memset(&m, 0, sizeof m);
    m.id = (uint32_t)rand();
    snprintf(m.text, sizeof m.text, "msg %d", rand());
    if (rand() % 100 < busy_pct) {
        m.from = 77;
        m.to = MESH_BROADCAST;
        m.chan = (uint8_t)(rand() % 10 ? 0 : rand() % MESH_CHANS);
        mesh_deliver(&m);
    } else if (rand() % 2) {
        m.from = (uint32_t)(1 + rand() % 40);
        m.to = 5;
        mesh_deliver(&m);
    } else {                                 /* an outgoing direct message, as mesh_send() stores it */
        m.to = (uint32_t)(1 + rand() % 40);
        m.flags = MSG_OUT | MSG_DM;
        mesh_msgs_add(&m);
        mesh_log_append(&m);
    }
}

/* Snapshot of the store content to compare before / after a reload. */
static mesh_msg_t *snap;
static int snap_n;
static void snapshot(void)
{
    free(snap);
    snap_n = mesh_msg_count();
    snap = malloc((size_t)(snap_n + 1) * sizeof *snap);
    for (int i = 0; i < snap_n; i++)
        snap[i] = *mesh_msg_at(i);
}
static void same_as_snapshot(void)
{
    assert(mesh_msg_count() == snap_n);
    for (int i = 0; i < snap_n; i++)
        assert(!memcmp(mesh_msg_at(i), &snap[i], sizeof *snap));
}

int main(void)
{
    const mesh_msg_t *last;
    srand(12345);
    remove("t.log");
    remove("t.new");
    mesh_msgs_init();
    mesh_log_load();
    check();

    /* fairness: 30 direct messages, then far more channel traffic than fits */
    for (int i = 0; i < 30; i++)
        add_random(0);
    int dms = mesh_msg_count();
    for (int i = 0; i < 2 * MESH_MSGS_MAX; i++)
        add_random(100);
    check();
    assert(mesh_msg_count() == MESH_MSGS_MAX);
    int dm_left = 0;
    for (int p = 1; p <= 40; p++)
        dm_left += brute_count((uint32_t)p, 0, &last);
    assert(dm_left == dms);                  /* not one direct message was pushed out */
    printf("fairness ok: %d direct messages survived %d channel messages\n", dm_left, 2 * MESH_MSGS_MAX);

    /* a restart replays the log into the same content */
    snapshot();
    mesh_log_load();
    same_as_snapshot();
    check();

    /* random traffic, deletions and reloads */
    for (int round = 0; round < 60; round++) {
        int n = rand() % 700;
        for (int i = 0; i < n; i++)
            add_random(70);
        check();
        for (int i = rand() % 20; i > 0 && mesh_msg_count(); i--) {
            uint32_t seq = mesh_msg_seq(rand() % mesh_msg_count());
            assert(mesh_msg_delete(seq));
            assert(!mesh_msg_delete(seq));
            check();
        }
        if (rand() % 3 == 0) {
            uint32_t peer = rand() % 2 ? MESH_BROADCAST : (uint32_t)(1 + rand() % 40);
            int chan = rand() % MESH_CHANS;
            int had = brute_count(peer, chan, &last);
            assert(mesh_conv_delete(peer, chan) == had);
            assert(mesh_conv_count(peer, chan) == 0 && !mesh_conv_last(peer, chan));
            check();
        }
        if (rand() % 2) {
            snapshot();
            mesh_log_load();
            same_as_snapshot();
            check();
        }
    }

    /* an interrupted rewrite: only the new file exists */
    snapshot();
    mesh_log_rewrite();
    rename("t.log", "t.new");
    mesh_log_load();
    same_as_snapshot();

    /* everything deleted: no file left, and a reload is empty */
    for (int c = 0; c < MESH_CHANS; c++)
        mesh_conv_delete(MESH_BROADCAST, c);
    for (int p = 1; p <= 40; p++)
        mesh_conv_delete((uint32_t)p, 0);
    assert(mesh_msg_count() == 0);
    check();
    mesh_log_load();
    assert(mesh_msg_count() == 0);
    printf("store test passed\n");
    return 0;
}
