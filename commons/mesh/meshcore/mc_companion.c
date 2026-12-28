/* BlackDeck - MeshCore module: the phone app link (device side of the companion protocol).
 *
 * While the user has the phone link switched on and a phone is connected, the
 * official MeshCore app uses this device as its radio: it reads our identity,
 * the contacts and the channels, sends texts through us and fetches the ones we
 * receive. The device keeps working as usual: what the app sends shows up in
 * the device's own chat, and received messages are shown on the device as well.
 *
 * This file: the link itself (polled from the module tick while
 * hal_bt_link_up()), the queue of frames the HAL had no room for and the
 * command dispatch. Every command gets exactly one answer; one we do not
 * implement gets an error frame, so the app never waits for a reply. The
 * commands themselves are in mc_companion_dev.c, _contacts.c and _msg.c; frame
 * layouts and the source they were read from: mc_companion_i.h.
 */
#include "mesh/meshcore/mc_companion_i.h"

#define MC_COMP_CMDS_PER_TICK  4             /* commands handled in one tick (10 ticks a second) */
#define MC_COMP_OUT_RESERVE    2             /* free queue slots needed before reading a command: its
                                                answer and one push */
#define MC_COMP_ADV_FLOOD      1             /* SEND_SELF_ADVERT argument: 1 flood, 0 / absent zero hop */
#define MC_COMP_APP_START_MIN  8             /* shortest APP_START: code + 7 reserved bytes */

mc_comp_t mc_comp;

/* ------------------------------------------------------- frames to the app */

/* Hand queued frames to the HAL, oldest first, until it has no more room. */
static void mc_comp_flush(void)
{
    while (mc_comp.out_n) {
        mc_frame_t *q = &mc_comp.out[mc_comp.out_head];
        if (!hal_bt_link_send(q->buf, q->len))
            return;
        mc_comp.out_head = (uint8_t)((mc_comp.out_head + 1) % MC_COMP_OUTQ);
        mc_comp.out_n--;
    }
}

/* Send a frame to the app: straight to the HAL when nothing is waiting, else
 * (or when the HAL is full) behind the frames already queued, to be sent from
 * the tick. false: no phone, or the queue is full and the frame is lost. */
bool mc_comp_out(const uint8_t *f, int len)
{
    if (!mc_comp.up || len <= 0 || len > MC_COMP_FRAME)
        return false;
    if (!mc_comp.out_n && hal_bt_link_send(f, len))
        return true;
    if (mc_comp.out_n == MC_COMP_OUTQ)
        return false;
    mc_frame_t *q = &mc_comp.out[(mc_comp.out_head + mc_comp.out_n) % MC_COMP_OUTQ];
    q->len = (uint8_t)len;
    memcpy(q->buf, f, (size_t)len);
    mc_comp.out_n++;
    return true;
}

/* Answer a command with OK. */
void mc_comp_ok(void)
{
    uint8_t f[1] = { MC_RESP_OK };
    mc_comp_out(f, 1);
}

/* Answer a command with an error (MC_ERR_*). */
void mc_comp_err(uint8_t code)
{
    uint8_t f[2] = { MC_RESP_ERR, code };
    mc_comp_out(f, 2);
}

/* Push a frame made of a code and a public key (advert heard, route changed),
 * once the app has started its session. */
void mc_comp_push_key(uint8_t code, const uint8_t key[32])
{
    uint8_t f[1 + MC_PUB_LEN];
    if (!mc_comp.up || !mc_comp.started)
        return;
    f[0] = code;
    memcpy(f + 1, key, MC_PUB_LEN);
    mc_comp_out(f, sizeof f);
}

/* ----------------------------------------------------------------- dispatch */

/* Shortest valid frame of the commands we implement (0 = not implemented). */
static int mc_comp_min_len(uint8_t code)
{
    switch (code) {
    case MC_CMD_APP_START:
        return MC_COMP_APP_START_MIN;
    case MC_CMD_SEND_TXT_MSG:
        return 1 + 2 + 4 + MC_COMP_PREFIX + 1;                   /* at least one byte of text */
    case MC_CMD_SEND_CHANNEL_TXT_MSG:
        return 1 + 2 + 4;
    case MC_CMD_SET_DEVICE_TIME:
        return 1 + 4;
    case MC_CMD_DEVICE_QUERY:
    case MC_CMD_SET_ADVERT_NAME:
    case MC_CMD_GET_CHANNEL:
        return 2;
    case MC_CMD_ADD_UPDATE_CONTACT:
        return MC_COMP_CONTACT_MIN;
    case MC_CMD_RESET_PATH:
    case MC_CMD_REMOVE_CONTACT:
    case MC_CMD_GET_CONTACT_BY_KEY:
    case MC_CMD_HAS_CONNECTION:
    case MC_CMD_LOGOUT:
        return 1 + MC_PUB_LEN;
    case MC_CMD_SET_CHANNEL:
        return 2 + MC_COMP_NAME + MC_COMP_KEY;
    case MC_CMD_GET_CONTACTS:
    case MC_CMD_GET_DEVICE_TIME:
    case MC_CMD_SEND_SELF_ADVERT:
    case MC_CMD_SYNC_NEXT_MESSAGE:
    case MC_CMD_GET_BATT_AND_STORAGE:
    case MC_CMD_EXPORT_PRIVATE_KEY:
        return 1;
    default:
        return 0;
    }
}

/* One command frame from the app: cmd = len bytes followed by a NUL. Always
 * answers with exactly one frame (a contact list continues from the tick). */
static void mc_comp_command(const uint8_t *cmd, int len)
{
    int need = mc_comp_min_len(cmd[0]);
    if (!need) {
        /* radio settings, position, logins, telemetry, signing, raw packets, ...: not offered */
        mc_comp_err(MC_ERR_UNSUPPORTED_CMD);
        return;
    }
    if (len < need) {
        mc_comp_err(MC_ERR_ILLEGAL_ARG);
        return;
    }
    switch (cmd[0]) {
    case MC_CMD_APP_START:
        mc_comp_cmd_app_start();
        break;
    case MC_CMD_DEVICE_QUERY:
        mc_comp_cmd_device_query(cmd);
        break;
    case MC_CMD_GET_DEVICE_TIME:
        mc_comp_cmd_get_time();
        break;
    case MC_CMD_SET_DEVICE_TIME:
        mc_comp_cmd_set_time(cmd);
        break;
    case MC_CMD_SEND_SELF_ADVERT:
        mc_send_advert(0, len >= 2 && cmd[1] == MC_COMP_ADV_FLOOD);
        mc_comp_ok();
        break;
    case MC_CMD_SET_ADVERT_NAME:
        mc_comp_cmd_set_name(cmd, len);
        break;
    case MC_CMD_GET_BATT_AND_STORAGE:
        mc_comp_cmd_battery();
        break;
    case MC_CMD_GET_CHANNEL:
        mc_comp_cmd_get_channel(cmd);
        break;
    case MC_CMD_SET_CHANNEL:
        mc_comp_cmd_set_channel(cmd, len);
        break;
    case MC_CMD_GET_CONTACTS:
        mc_comp_cmd_get_contacts(cmd, len);
        break;
    case MC_CMD_GET_CONTACT_BY_KEY:
        mc_comp_cmd_get_contact(cmd, len);
        break;
    case MC_CMD_ADD_UPDATE_CONTACT:
        mc_comp_cmd_add_contact(cmd, len);
        break;
    case MC_CMD_REMOVE_CONTACT:
        mc_comp_cmd_remove_contact(cmd, len);
        break;
    case MC_CMD_RESET_PATH:
        mc_comp_cmd_reset_path(cmd, len);
        break;
    case MC_CMD_SEND_TXT_MSG:
        mc_comp_cmd_send_txt(cmd, len);
        break;
    case MC_CMD_SEND_CHANNEL_TXT_MSG:
        mc_comp_cmd_send_chan(cmd, len);
        break;
    case MC_CMD_SYNC_NEXT_MESSAGE:
        mc_comp_cmd_sync_next();
        break;
    case MC_CMD_HAS_CONNECTION:
        mc_comp_err(MC_ERR_NOT_FOUND);       /* we never log in to room servers / repeaters */
        break;
    case MC_CMD_LOGOUT:
        mc_comp_ok();                        /* ... so there is nothing to disconnect */
        break;
    case MC_CMD_EXPORT_PRIVATE_KEY: {
        uint8_t f[1] = { MC_RESP_DISABLED }; /* the identity never leaves the device */
        mc_comp_out(f, 1);
        break;
    }
    default:
        mc_comp_err(MC_ERR_UNSUPPORTED_CMD);
        break;
    }
}

/* Periodic work, from the module tick: follow the link going up and down, send
 * what is queued, handle the commands that arrived, continue a contact list and
 * tell the app about messages waiting for it. */
void mc_comp_tick(uint32_t now_ms)
{
    uint8_t cmd[MC_COMP_FRAME + 1];
    (void)now_ms;
    if (!hal_bt_link_up()) {
        mc_comp.up = 0;
        return;
    }
    if (!mc_comp.up) {                       /* a phone connected: a new session */
        memset(&mc_comp, 0, offsetof(mc_comp_t, msgs));
        mc_comp.up = 1;
    }
    mc_comp_flush();
    for (int i = 0; i < MC_COMP_CMDS_PER_TICK && mc_comp.out_n <= MC_COMP_OUTQ - MC_COMP_OUT_RESERVE; i++) {
        int len = hal_bt_link_recv(cmd, MC_COMP_FRAME);
        if (len <= 0)
            break;
        len = MIN(len, MC_COMP_FRAME);
        cmd[len] = 0;                        /* texts and names at the end of a frame become strings */
        mc_comp_command(cmd, len);
    }
    mc_comp_contacts_step();
    if (mc_comp.tickle && mc_comp.started && mc_comp.out_n < MC_COMP_OUTQ) {
        uint8_t f[1] = { MC_PUSH_MSG_WAITING };
        mc_comp.tickle = 0;
        if (mc_comp.msg_n)
            mc_comp_out(f, 1);
    }
}
