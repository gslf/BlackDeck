#pragma once
#include "core/bd.h"

enum { CAM_W = 1280, CAM_H = 720 };
bool sensor_start(void);
void sensor_stop(void);
/* RGB565 frame and JPEG data remain valid until the next sensor_frame. */
const uint16_t *sensor_frame(void);
const uint8_t *sensor_jpeg(bool photo, uint32_t *bytes);
