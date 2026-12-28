/* BlackDeck - mesh core: the message store.
 *
 * The text messages of the current network (received and sent, every channel
 * and every direct chat together) are kept in memory, oldest first, for the
 * MESH app: up to MESH_MSGS_MAX of them. Every message is also appended to
 * /int/mesh/<mt|mc>.log (mesh_log.c), which is replayed at start.
 *
 * Layout. The records sit in slots that never move; `order` lists the slots in
 * use, oldest message first, followed by the free ones. Taking a message out
 * of the middle therefore shifts a few kilobytes of indexes, not hundreds of
 * kilobytes of text. Every stored message gets a serial number (mesh_msg_seq)
 * that grows with time, so a screen can keep track of "the message I selected"
 * while indexes shift, and find it again with a binary search.
 *
 * Making room. When the store is full the oldest message of the conversation
 * that holds the most messages is dropped (mesh_convs.c keeps the counts): a
 * busy channel wears out its own history and leaves a quiet direct chat alone.
 * Dropped messages stay in the log file until it is rewritten; replaying the
 * file makes the same choices again, so a restart shows the same history.
 *
 * Unread messages are counted per channel here and per node (direct
 * messages) in the node table. */
#include "mesh/mesh_i.h"
#include "core/sys_i.h"

/* Store size used when the full MESH_MSGS_MAX block cannot be allocated (a device without PSRAM). */
#define MSGS_FALLBACK 96

/* Highest value of an unread counter (they are uint8_t). */
#define UNREAD_MAX 255

/* Notification of an incoming message: tone (Hz) and its length (ms). */
enum { MSG_BEEP_HZ = 1760, MSG_BEEP_MS = 40 };

static mesh_msg_t *slots;                    /* msgs_cap records; NULL if the allocation failed */
static uint32_t *seqs;                       /* serial number of the message in each slot */
/* slot numbers: [0, n_msgs) are in use, oldest message first; the rest are the free slots */
static uint16_t *order;
static int msgs_cap;                         /* size of the three arrays */
static int n_msgs;
static uint32_t next_seq = 1;                /* serial number of the next message stored; never 0 */
static uint32_t msgs_rev;                    /* bumped on every change, see mesh_msg_rev() */
static uint8_t chan_unread[MESH_CHANS];      /* unread channel messages, per channel */

/* Allocate the store for `cap` messages as one block: the records, then the
 * serial numbers, then the order (alignment decreases, so no padding is
 * needed), plus the conversation index. False if there is no memory. */
static bool msgs_alloc(int cap)
{
    size_t per_msg = sizeof *slots + sizeof *seqs + sizeof *order;
    char *block = malloc((size_t)cap * per_msg);

    if (!block)
        return false;
    if (!mesh_convs_init(cap)) {
        free(block);
        return false;
    }
    slots = (mesh_msg_t *)block;
    seqs = (uint32_t *)(slots + cap);
    order = (uint16_t *)(seqs + cap);
    msgs_cap = cap;
    return true;
}

/* Allocate the store. Called once at start; a second call does nothing.
 * MESH_MSGS_MAX messages take about 375 KB: on the device malloc() serves a
 * block of that size from PSRAM (CONFIG_SPIRAM_USE_MALLOC). */
void mesh_msgs_init(void)
{
    if (slots)
        return;
    if (!msgs_alloc(MESH_MSGS_MAX))
        msgs_alloc(MSGS_FALLBACK);
    mesh_msgs_clear();
}

/* Forget every message in memory and reset the channel unread counters. */
void mesh_msgs_clear(void)
{
    memset(chan_unread, 0, sizeof chan_unread);
    for (int i = 0; i < msgs_cap; i++)
        order[i] = (uint16_t)i;              /* every slot is free */
    n_msgs = 0;
    mesh_convs_clear();
    msgs_rev++;
}

/* Number of messages in memory. */
int mesh_msg_count(void)
{
    return n_msgs;
}

/* Message by index (0 = oldest), NULL when out of range. */
const mesh_msg_t *mesh_msg_at(int i)
{
    return i >= 0 && i < n_msgs ? &slots[order[i]] : NULL;
}

/* A number that changes whenever the store does. */
uint32_t mesh_msg_rev(void)
{
    return msgs_rev;
}

/* Serial number of the message at index i, 0 when out of range. */
uint32_t mesh_msg_seq(int i)
{
    return i >= 0 && i < n_msgs ? seqs[order[i]] : 0;
}

/* Index of the message with serial number `seq`, -1 if it is not in the store
 * (any more). The messages are in rising order of serial number: binary search. */
int mesh_msg_find(uint32_t seq)
{
    int lo = 0, hi = n_msgs - 1;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t s = seqs[order[mid]];

        if (s == seq)
            return mid;
        if (s < seq)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

/* Take the message at index i out of the store; its slot becomes the first free one. */
static void msgs_remove(int i)
{
    uint16_t slot = order[i];

    memmove(order + i, order + i + 1, (size_t)(n_msgs - 1 - i) * sizeof *order);
    n_msgs--;
    order[n_msgs] = slot;
    mesh_conv_note_del(&slots[slot]);
    msgs_rev++;
}

/* The store is full: drop the oldest message of the conversation that holds
 * the most messages. When several conversations are level, the one with the
 * oldest message loses it: the choice depends on the stored messages alone, so
 * replaying the log file repeats it. */
static void msgs_make_room(void)
{
    int most = mesh_conv_biggest();
    int victim = 0;                          /* the oldest of all, should the index ever disagree */

    for (int i = 0; i < n_msgs; i++) {
        if (mesh_conv_size_of(&slots[order[i]]) == most) {
            victim = i;
            break;
        }
    }
    msgs_remove(victim);
}

/* Put a copy of m in the store as the newest message, making room first when
 * the store is full. The strings of the copy are always terminated. */
void mesh_msgs_add(const mesh_msg_t *m)
{
    if (!slots)
        return;
    if (n_msgs == msgs_cap)
        msgs_make_room();

    uint16_t slot = order[n_msgs++];
    slots[slot] = *m;
    slots[slot].text[MESH_TEXT_MAX] = 0;
    slots[slot].sender[sizeof m->sender - 1] = 0;
    seqs[slot] = next_seq++;
    mesh_conv_note_add(&slots[slot]);
    msgs_rev++;
}

/* Delete the message with serial number `seq` from memory and from the log
 * file. False if it is not in the store. */
bool mesh_msg_delete(uint32_t seq)
{
    int i = mesh_msg_find(seq);

    if (i < 0)
        return false;
    msgs_remove(i);
    mesh_log_rewrite();
    return true;
}

/* Delete a whole conversation - channel `chan` when peer is MESH_BROADCAST,
 * else the direct chat with node `peer` - from memory and from the log file,
 * and clear its unread counter. Returns the number of messages deleted. */
int mesh_conv_delete(uint32_t peer, int chan)
{
    const mesh_msg_t *last = mesh_conv_last(peer, chan);
    int deleted = 0;

    if (peer == MESH_BROADCAST) {
        mesh_chan_read(chan);
    } else {
        mesh_node_t *n = mesh_node_find(peer);
        if (n)
            n->unread = 0;
    }
    if (!last)
        return 0;

    /* `last` leaves the store last of all (oldest first), so it stays valid as the pattern to match */
    for (int i = 0; i < n_msgs; ) {
        if (mesh_conv_same(&slots[order[i]], last)) {
            msgs_remove(i);
            deleted++;
        } else {
            i++;
        }
    }
    mesh_log_rewrite();
    return deleted;
}

/* A text message arrived (called by the protocol module): store it, count it
 * as unread for its sender (direct message) or its channel, and notify the
 * user with a beep and a toast. A missing time is replaced by the current one. */
void mesh_deliver(const mesh_msg_t *m)
{
    mesh_msg_t c = *m;

    c.flags &= (uint8_t)~(MSG_OUT | MSG_ACKED | MSG_FAILED);
    if (c.to != MESH_BROADCAST)
        c.flags |= MSG_DM;
    if (!c.time)
        c.time = mesh_now();
    c.text[MESH_TEXT_MAX] = 0;
    mesh_msgs_add(&c);
    mesh_log_append(&c);

    /* name shown in the toast: the one carried by the message, else the node's, else "?" */
    mesh_node_t *n = mesh_node_find(c.from);
    const char *who = c.sender[0] ? c.sender : n && n->name[0] ? n->name : "?";

    if (c.flags & MSG_DM) {
        if (n && n->unread < UNREAD_MAX)
            n->unread++;
    } else if (c.chan < MESH_CHANS && chan_unread[c.chan] < UNREAD_MAX) {
        chan_unread[c.chan]++;
    }

    sys_beep(MSG_BEEP_HZ, MSG_BEEP_MS);
    ui_toast("\xE2\x80\xA2 %.16s: %.60s", who, c.text);   /* U+2022 bullet, then "name: text" */
    in_activity();
}

/* The protocol module learned the fate of an outgoing message: mark the most
 * recent pending one with this id as acknowledged (`ok`) or failed. */
void mesh_acked(uint32_t id, bool ok)
{
    if (!id)
        return;
    for (int i = n_msgs - 1; i >= 0; i--) {
        mesh_msg_t *m = &slots[order[i]];
        bool pending = (m->flags & MSG_OUT) && !(m->flags & (MSG_ACKED | MSG_FAILED));

        if (m->id == id && pending) {
            m->flags |= ok ? MSG_ACKED : MSG_FAILED;
            msgs_rev++;
            return;
        }
    }
}

/* Send a text: to a node (direct message) or, with `to` = MESH_BROADCAST, on
 * channel `chan`. The message is handed to the protocol module and stored as
 * outgoing. Returns the packet id, 0 if nothing was sent. */
uint32_t mesh_send(uint32_t to, int chan, const char *text)
{
    const mesh_proto_t *proto = mesh_proto();

    if (!proto || !proto->send || !text[0])
        return 0;
    uint32_t id = proto->send(to, chan, text);
    if (!id)
        return 0;

    mesh_msg_t m;
    memset(&m, 0, sizeof m);
    m.id = id;
    m.to = to;
    m.chan = (uint8_t)chan;
    m.time = mesh_now();
    m.flags = (uint8_t)(MSG_OUT | (to != MESH_BROADCAST ? MSG_DM : 0));
    bd_strlcpy(m.text, text, sizeof m.text);
    mesh_msgs_add(&m);
    mesh_log_append(&m);
    return id;
}

/* Unread messages in total: all channels plus all direct conversations. */
int mesh_unread(void)
{
    int unread = 0;

    for (int i = 0; i < MESH_CHANS; i++)
        unread += chan_unread[i];
    for (int i = 0; i < mesh_node_count(); i++)
        unread += mesh_node_at(i)->unread;
    return unread;
}

/* Unread messages on channel `c` (0 for an invalid channel). */
int mesh_chan_unread(int c)
{
    return c >= 0 && c < MESH_CHANS ? chan_unread[c] : 0;
}

/* Mark channel `c` as read. */
void mesh_chan_read(int c)
{
    if (c >= 0 && c < MESH_CHANS)
        chan_unread[c] = 0;
}
