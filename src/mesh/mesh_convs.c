/* BlackDeck - mesh core: the index of conversations.
 *
 * The message store (mesh_msgs.c) is one list of messages of every channel and
 * every direct chat. This file keeps, next to it, one small entry per
 * conversation that has at least one message in the store: how many messages
 * it holds and which one is the newest. The store reports every message it
 * adds or removes (mesh_conv_note_add / mesh_conv_note_del), so the answers
 * here never need a pass over thousands of messages:
 *   - the MESH home screen lists the direct chats and shows the last message
 *     of each conversation;
 *   - a full store makes room in the conversation that holds the most
 *     messages (mesh_conv_biggest / mesh_conv_size_of), so a busy channel
 *     cannot push a quiet direct chat out of memory.
 * Entries stay in the order the conversations first appeared. */
#include "mesh/mesh_i.h"

/* One conversation. A channel is identified by its index, a direct chat by
 * the id of the other node. */
typedef struct {
    uint32_t peer;                           /* direct chat: the other node; channel: unused (0) */
    uint8_t  dm;                             /* 1 = direct chat, 0 = channel */
    uint8_t  chan;                           /* channel index (channels only, else 0) */
    uint16_t count;                          /* messages of this conversation in the store, never 0 */
    const mesh_msg_t *last;                  /* the newest of them */
} conv_t;

static conv_t *convs;                        /* convs_cap entries; NULL until mesh_convs_init() */
static int convs_cap;                        /* one per message of the store: the index cannot overflow */
static int n_convs;

/* Fill `key` with the identity (peer, dm, chan) of the conversation message m belongs to:
 * for a direct message the other party is the recipient of ours and the sender of theirs. */
static void conv_key(const mesh_msg_t *m, conv_t *key)
{
    key->dm = (m->flags & MSG_DM) != 0;
    key->peer = !key->dm ? 0 : (m->flags & MSG_OUT) ? m->to : m->from;
    key->chan = key->dm ? 0 : m->chan;
}

/* The entry with the identity of `key`, NULL if that conversation has no messages. */
static conv_t *conv_find(const conv_t *key)
{
    for (int i = 0; i < n_convs; i++) {
        if (convs[i].peer == key->peer && convs[i].dm == key->dm && convs[i].chan == key->chan)
            return &convs[i];
    }
    return NULL;
}

/* The entry of the conversation named the way the public calls do: a channel
 * (peer = MESH_BROADCAST, chan = index) or the direct chat with node `peer`. */
static conv_t *conv_lookup(uint32_t peer, int chan)
{
    conv_t key = { 0 };

    if (peer != MESH_BROADCAST) {
        key.dm = 1;
        key.peer = peer;
    } else if (chan < 0 || chan > UINT8_MAX) {
        return NULL;
    } else {
        key.chan = (uint8_t)chan;
    }
    return conv_find(&key);
}

/* Allocate the index for a store of `cap` messages (16 bytes or less per entry: with the store
 * sizes in use this is a block of several kilobytes, which the device takes from PSRAM). */
bool mesh_convs_init(int cap)
{
    if (!convs) {
        convs = malloc((size_t)cap * sizeof *convs);
        convs_cap = convs ? cap : 0;
    }
    n_convs = 0;
    return convs != NULL;
}

/* Forget every conversation (the store was emptied). */
void mesh_convs_clear(void)
{
    n_convs = 0;
}

/* True if messages a and b belong to the same conversation. */
bool mesh_conv_same(const mesh_msg_t *a, const mesh_msg_t *b)
{
    conv_t ka, kb;

    conv_key(a, &ka);
    conv_key(b, &kb);
    return ka.peer == kb.peer && ka.dm == kb.dm && ka.chan == kb.chan;
}

/* The store added message m as its newest: count it, creating the entry of a
 * conversation that had no messages. */
void mesh_conv_note_add(const mesh_msg_t *m)
{
    conv_t key;

    conv_key(m, &key);
    conv_t *c = conv_find(&key);
    if (!c) {
        if (n_convs >= convs_cap)
            return;                          /* cannot happen: there is one entry per stored message */
        c = &convs[n_convs++];
        *c = key;
        c->count = 0;
    }
    c->count++;
    c->last = m;
}

/* The store removed message m (the record itself is still intact): count it
 * out. An emptied conversation loses its entry; when m was the newest message
 * of the conversation the new newest one is looked up in the store. */
void mesh_conv_note_del(const mesh_msg_t *m)
{
    conv_t key;

    conv_key(m, &key);
    conv_t *c = conv_find(&key);
    if (!c)
        return;
    if (--c->count == 0) {
        memmove(c, c + 1, (size_t)(convs + n_convs - (c + 1)) * sizeof *c);
        n_convs--;
        return;
    }
    if (c->last != m)
        return;
    for (int i = mesh_msg_count() - 1; i >= 0; i--) {
        const mesh_msg_t *o = mesh_msg_at(i);
        if (mesh_conv_same(o, m)) {
            c->last = o;
            return;
        }
    }
}

/* Number of messages in the conversation that holds the most; 0 when the store is empty. */
int mesh_conv_biggest(void)
{
    int most = 0;

    for (int i = 0; i < n_convs; i++)
        most = MAX(most, convs[i].count);
    return most;
}

/* Number of messages in the conversation stored message m belongs to. */
int mesh_conv_size_of(const mesh_msg_t *m)
{
    conv_t key;

    conv_key(m, &key);
    const conv_t *c = conv_find(&key);
    return c ? c->count : 0;
}

/* Number of messages in a conversation (see mesh.h for how it is named). */
int mesh_conv_count(uint32_t peer, int chan)
{
    const conv_t *c = conv_lookup(peer, chan);

    return c ? c->count : 0;
}

/* The newest message of a conversation, NULL when it has none. */
const mesh_msg_t *mesh_conv_last(uint32_t peer, int chan)
{
    const conv_t *c = conv_lookup(peer, chan);

    return c ? c->last : NULL;
}

/* Write the ids of the nodes we have a direct chat with into ids[] (at most
 * `max`), in the order the chats first appeared. Returns how many were written.
 * MESH_BROADCAST is not a node: a damaged record that names it is left out. */
int mesh_dm_peers(uint32_t *ids, int max)
{
    int n = 0;

    for (int i = 0; i < n_convs && n < max; i++) {
        if (convs[i].dm && convs[i].peer != MESH_BROADCAST)
            ids[n++] = convs[i].peer;
    }
    return n;
}
