/* BlackDeck - T-Deck Plus HAL: power.
 *
 * Battery voltage through ADC1 (the battery sits behind a 1:2 divider on GPIO 4) and
 * detection of external power. The board has no charger-status pin, so "a USB host is
 * attached" is the only evidence of external power there is. */
#include "core/bd.h"
#include "hal/hal.h"
#include "flavours/tdeck/board.h"

#include "driver/gpio.h"
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#endif
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"

#define BATT_ADC_CHANNEL ADC_CHANNEL_3       /* PIN_BAT_ADC on ADC1 */
#define BATT_SAMPLES 8                       /* readings averaged per measurement */
#define BATT_DIVIDER 2                       /* the pin sees half the battery voltage */

static adc_oneshot_unit_handle_t batt_adc;   /* NULL if the ADC could not be set up */
static adc_cali_handle_t batt_cali;          /* factory calibration, NULL if not available */

/* Battery voltage in millivolts, 0 if it cannot be measured. */
int hal_batt_mv(void)
{
    int raw = 0, mv = 0, sum = 0;
#ifdef BD_QEMU
    return 3900;
#endif
    if (!batt_adc)
        return 0;
    for (int i = 0; i < BATT_SAMPLES; i++) {
        if (adc_oneshot_read(batt_adc, BATT_ADC_CHANNEL, &raw) != ESP_OK)
            return 0;
        sum += raw;
    }
    raw = sum / BATT_SAMPLES;
    if (batt_cali && adc_cali_raw_to_voltage(batt_cali, raw, &mv) == ESP_OK)
        return mv * BATT_DIVIDER;
    return raw * 3100 / 4095 * BATT_DIVIDER;  /* uncalibrated: 12-bit reading, about 3.1 V full scale */
}

/* The only direct evidence of external power: the USB port sees a host. Normally that is the
 * USB-Serial-JTAG controller receiving start-of-frame packets; while the SD card is shared as
 * a USB drive the port belongs to TinyUSB, which is asked instead. */
bool hal_usb_power(void)
{
    if (hal_usb_msc_active())
        return board_usb_msc_host();
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG && !defined(BD_QEMU)
    return usb_serial_jtag_is_connected();
#else
    return false;
#endif
}

/* Set up ADC1 for the battery pin, with the factory calibration when the chip has one. */
void board_power_init(void)
{
#ifdef BD_QEMU
    return;                                   /* no SAR ADC in the emulator */
#endif
    adc_oneshot_unit_init_cfg_t uc = { .unit_id = ADC_UNIT_1 };
    if (adc_oneshot_new_unit(&uc, &batt_adc) != ESP_OK) {
        batt_adc = NULL;
        return;
    }
    adc_oneshot_chan_cfg_t cc = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    adc_oneshot_config_channel(batt_adc, BATT_ADC_CHANNEL, &cc);
    adc_cali_curve_fitting_config_t cal = { .unit_id = ADC_UNIT_1, .chan = BATT_ADC_CHANNEL,
                                            .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    if (adc_cali_create_scheme_curve_fitting(&cal, &batt_cali) != ESP_OK)
        batt_cali = NULL;
}
