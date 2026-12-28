/* SC2356 (SC202CS) -> CSI/ISP RGB565 -> hardware JPEG. Keep a buffer
 * dequeued until both preview and encoder have finished reading it. */
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include "app/camera/sensor.h"
#include "bsp/esp-bsp.h"
#include "esp_video_init.h"
#include "esp_video_device.h"
#include "esp_video_ioctl.h"
#include "driver/jpeg_encode.h"

enum { BUFFERS = 3, RAW_BYTES = CAM_W * CAM_H * 2 };
static int fd = -1;
static bool streaming, held, initialized;
static struct v4l2_buffer frame;
static uint16_t *pixels[BUFFERS];
static jpeg_encoder_handle_t encoder;
static uint8_t *jpeg;
static size_t capacity;

void sensor_stop(void)
{
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (streaming)
        ioctl(fd, VIDIOC_STREAMOFF, &type);
    streaming = held = false;
    if (fd >= 0)
        close(fd);   /* esp_video owns the mapped buffers */
    fd = -1;
    if (encoder)
        jpeg_del_encoder_engine(encoder);
    encoder = NULL;
    free(jpeg);
    jpeg = NULL;
    if (initialized)
        esp_video_deinit();
    initialized = false;
    bsp_feature_enable(BSP_FEATURE_CAMERA, false);
}

bool sensor_start(void)
{
    jpeg_encode_engine_cfg_t config = { .timeout_ms = 500 };
    jpeg_encode_memory_alloc_cfg_t mem = { .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER };
    struct v4l2_requestbuffers request = {
        .count = BUFFERS, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP
    };
    int type = request.type;
    struct v4l2_format fmt = { .type = type };
    struct timeval timeout = { .tv_sec = 2 };
    initialized = bsp_camera_start(NULL) == ESP_OK;
    if (!initialized) goto fail;
    fd = open(BSP_CAMERA_DEVICE, O_RDWR);
    if (fd < 0 || ioctl(fd, VIDIOC_G_FMT, &fmt)) goto fail;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_RGB565;
    if (ioctl(fd, VIDIOC_S_FMT, &fmt) || ioctl(fd, VIDIOC_G_FMT, &fmt) ||
        fmt.fmt.pix.width != CAM_W || fmt.fmt.pix.height != CAM_H ||
        fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_RGB565 ||
        ioctl(fd, VIDIOC_S_DQBUF_TIMEOUT, &timeout) ||
        ioctl(fd, VIDIOC_REQBUFS, &request) || request.count != BUFFERS)
        goto fail;
    for (unsigned i = 0; i < BUFFERS; i++) {
        struct v4l2_buffer b = { .type = type, .index = i, .memory = request.memory };
        if (ioctl(fd, VIDIOC_QUERYBUF, &b) || b.length < RAW_BYTES) goto fail;
        pixels[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
        if (!pixels[i] || pixels[i] == MAP_FAILED || ioctl(fd, VIDIOC_QBUF, &b)) goto fail;
    }
    jpeg = jpeg_alloc_encoder_mem(RAW_BYTES, &mem, &capacity);
    if (!jpeg || jpeg_new_encoder_engine(&config, &encoder) != ESP_OK ||
        ioctl(fd, VIDIOC_STREAMON, &type)) goto fail;
    streaming = true;
    return true;
fail:
    sensor_stop();
    return false;
}

const uint16_t *sensor_frame(void)
{
    if (held && ioctl(fd, VIDIOC_QBUF, &frame)) return NULL;
    held = false;
    frame = (struct v4l2_buffer){ .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
    if (ioctl(fd, VIDIOC_DQBUF, &frame) || frame.index >= BUFFERS ||
        (frame.flags & V4L2_BUF_FLAG_ERROR)) return NULL;
    held = true;
    return pixels[frame.index];
}

const uint8_t *sensor_jpeg(bool photo, uint32_t *bytes)
{
    jpeg_encode_cfg_t config = {
        .width = CAM_W, .height = CAM_H, .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV420, .image_quality = photo ? 88 : 68,
    };
    if (!held || jpeg_encoder_process(encoder, &config, (uint8_t *)pixels[frame.index],
                                     RAW_BYTES, jpeg, capacity, bytes) != ESP_OK)
        return NULL;
    return jpeg;
}
