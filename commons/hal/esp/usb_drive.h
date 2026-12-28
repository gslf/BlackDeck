#pragma once
#include <stdbool.h>
#include "sdmmc_cmd.h"

/* A card is either mounted locally or lent to USB, never both. */
sdmmc_card_t *board_sd_lend(void);
void board_sd_return(void);
bool board_usb_msc_host(void);
