#pragma once

/* What the desktop's Bluetooth handshake reads (protocol 2, `bluetooth_v2`).

   Characteristic 0007 says who this Taby is, with exactly three keys:
   {"protocol":2,"deviceId":"taby_a0f262e49588","firmwareVersion":"1.4.4"}.
   deviceId is the id USB INFO reports as `device_id`, shaped as the desktop
   shapes that one (a run of characters outside A-Z a-z 0-9 . _ : - becomes one
   '-'), so a Taby is the same device over either link.

   Characteristic 0006 is the latest choice the face was pressed for:
   {"signal":3,"choice":"left"}. signal counts choices since start, as
   CHOICE_SIGNAL's does over USB; choice is left for choice_1, right for
   choice_2, and none otherwise.

   Both return the payload's length, or 0 when it cannot be written whole
   (no id, an unprintable version, or too little room). */

#include <stddef.h>

#include "taby_reusable_ui.h"

#define TABY_BLE_PROTOCOL_VERSION 2
#define TABY_BLE_INFO_PAYLOAD_SIZE 192
#define TABY_BLE_CHOICE_PAYLOAD_SIZE 64

size_t taby_ble_info_payload(
    char *out,
    size_t out_size,
    const char *device_id,
    const char *firmware_version);

size_t taby_ble_choice_payload(
    char *out,
    size_t out_size,
    const taby_reusable_choice_signal_t *signal);
