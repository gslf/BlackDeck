/* Shared ESP-IDF entry point, clock and device identity. */
#include "core/bd.h"
#include "hal/hal.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* ------------------------------------------------------------------ time */

/* Milliseconds since boot (wraps around after about 49 days). */
uint32_t hal_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Block the calling task for ms milliseconds; other tasks keep running. */
void hal_sleep(int ms)
{
    if (ms > 0)
        vTaskDelay(pdMS_TO_TICKS(ms));
}

/* Reboot the device. */
void hal_restart(void)
{
#ifdef BD_QEMU
    printf("\n#RESTART requested\n");        /* the test driver treats a real reset as a crash */
    return;
#endif
    esp_restart();
}

/* Fill buf with n bytes from the hardware random number generator. */
void hal_entropy(uint8_t *buf, size_t n)
{
    esp_fill_random(buf, n);
}

/* Factory MAC address of the device (the WiFi station address), all zeros if it cannot be read. */
void hal_dev_mac(uint8_t mac[6])
{
    if (esp_read_mac(mac, ESP_MAC_BASE) != ESP_OK)
        memset(mac, 0, 6);
}

/* ESP-IDF entry point: hand over to the portable firmware, which never returns. */
void app_main(void)
{
    bd_main();
}
