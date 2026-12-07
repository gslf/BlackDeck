/* BlackDeck - MeshCore host tests, part of tools/mesh/mc_test.c (included there
 * after mc_stub.c, not compiled on its own): the fake phone. The hal_bt_link_*
 * functions of hal/hal.h as a scriptable frame pipe attached to one of the
 * simulated devices (stub_bt_dev): the tests write command frames, read what
 * the device sent back, and can limit how many frames the link takes to test
 * back-pressure.
 */
#define STUB_BT_Q     96                     /* frames of the fake phone link, each way */
#define STUB_BT_FRAME 200                    /* longest frame the phone can write (more than a frame holds) */

typedef struct {
    int len;
    uint8_t buf[STUB_BT_FRAME];
} stub_frame_t;
int stub_bt_dev = -1;             /* the device a phone is connected to, -1 = none */
int stub_bt_room = -1;            /* frames the link still takes before reporting "full", -1 = no limit */
stub_frame_t stub_bt_in[STUB_BT_Q];  /* phone -> device, not yet read */
int stub_bt_nin;
stub_frame_t stub_bt_out[STUB_BT_Q]; /* device -> phone, as received */
int stub_bt_nout;
long stub_bt_total;               /* frames ever sent to the phone */
bool stub_bt_discard;             /* fuzzing: count frames to the phone, keep only the last one */

/* The phone writes a command frame. */
void stub_bt_write(const uint8_t *f, int len)
{
    if (stub_bt_nin == STUB_BT_Q || len > STUB_BT_FRAME) {
        fprintf(stderr, "stub: phone frame queue full / frame too long\n");
        abort();
    }
    stub_bt_in[stub_bt_nin].len = len;
    memcpy(stub_bt_in[stub_bt_nin++].buf, f, (size_t)len);
}

/* A phone is connected to the current device. */
bool hal_bt_link_up(void)
{
    return cur == stub_bt_dev;
}

/* Next frame from the phone, 0 if none. */
int hal_bt_link_recv(uint8_t *buf, int max)
{
    if (cur != stub_bt_dev || !stub_bt_nin)
        return 0;
    int len = stub_bt_in[0].len < max ? stub_bt_in[0].len : max;
    memcpy(buf, stub_bt_in[0].buf, (size_t)len);
    memmove(stub_bt_in, stub_bt_in + 1, sizeof stub_bt_in[0] * (size_t)--stub_bt_nin);
    return len;
}

/* Queue a frame for the phone; false when there is no phone or no room. Aborts on nonsense. */
bool hal_bt_link_send(const uint8_t *buf, int len)
{
    if (len <= 0 || len > 176 || !buf) {
        fprintf(stderr, "stub: bad hal_bt_link_send(len=%d)\n", len);
        abort();
    }
    if (cur != stub_bt_dev || stub_bt_room == 0)
        return false;
    if (stub_bt_room > 0)
        stub_bt_room--;
    stub_bt_total++;
    if (stub_bt_discard)
        stub_bt_nout = 0;
    if (stub_bt_nout == STUB_BT_Q) {
        fprintf(stderr, "stub: frames to the phone not consumed\n");
        abort();
    }
    stub_bt_out[stub_bt_nout].len = len;
    memcpy(stub_bt_out[stub_bt_nout++].buf, buf, (size_t)len);
    return true;
}
