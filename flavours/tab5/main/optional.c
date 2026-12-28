/* No built-in GNSS or LoRa on Tab5. */
#include "hal/hal.h"

void hal_gps_set(bool on) {}
int hal_gps_read(char *buf, int max) { return 0; }
int hal_lora_sleep(void) { return 0; }
bool hal_lora_start(const hal_lora_cfg_t *cfg) { return false; }
bool hal_lora_send(const uint8_t *buf, int len) { return false; }
int hal_lora_recv(uint8_t *buf, int max, int *rssi, int *snr_db) { return 0; }
bool hal_lora_busy(void) { return false; }
