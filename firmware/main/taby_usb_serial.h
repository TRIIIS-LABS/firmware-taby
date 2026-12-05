#pragma once

#include <stddef.h>

#include "esp_err.h"

esp_err_t taby_usb_serial_init(void);

/* Room for every capability INFO lists. */
#define TABY_USB_CAPABILITY_MAX 24

/* INFO's capabilities, in INFO's order (Bluetooth's 0008 starts from these). */
size_t taby_usb_capability_names(const char **names, size_t max);
