#include "taby_ble_payload.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* The desktop's own limits on the two strings (physical/transports/bluetooth). */
#define TABY_BLE_DEVICE_ID_MAX 120
#define TABY_BLE_FIRMWARE_VERSION_MAX 80

static bool device_id_char_allowed(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '.' || c == '_' || c == ':' || c == '-';
}

/* As the desktop shapes USB INFO's device_id, so both links name one device. */
static size_t shape_device_id(const char *device_id, char *out, size_t out_size) {
    size_t length = 0;
    bool in_run = false;
    for (const char *c = device_id; *c != '\0' && length < TABY_BLE_DEVICE_ID_MAX; ++c) {
        if (device_id_char_allowed(*c)) {
            in_run = false;
        } else if (in_run) {
            continue;
        } else {
            in_run = true;
        }
        if (length + 1 >= out_size) {
            return 0;
        }
        out[length++] = in_run ? '-' : *c;
    }
    out[length] = '\0';
    return length;
}

static bool firmware_version_printable(const char *version) {
    size_t length = strlen(version);
    if (length == 0 || length > TABY_BLE_FIRMWARE_VERSION_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)version[i];
        if (c < 0x20 || c > 0x7e || c == '"' || c == '\\') {
            return false;
        }
    }
    return true;
}

static size_t finish(int written, size_t out_size) {
    return (written > 0 && (size_t)written < out_size) ? (size_t)written : 0;
}

size_t taby_ble_info_payload(
    char *out,
    size_t out_size,
    const char *device_id,
    const char *firmware_version) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    char shaped[TABY_BLE_DEVICE_ID_MAX + 1];
    if (!device_id || !firmware_version || !firmware_version_printable(firmware_version) ||
        shape_device_id(device_id, shaped, sizeof(shaped)) == 0) {
        return 0;
    }
    size_t length = finish(
        snprintf(
            out,
            out_size,
            "{\"protocol\":%d,\"deviceId\":\"%s\",\"firmwareVersion\":\"%s\"}",
            TABY_BLE_PROTOCOL_VERSION,
            shaped,
            firmware_version),
        out_size);
    if (length == 0) {
        out[0] = '\0';
    }
    return length;
}

static const char *choice_name(taby_reusable_choice_selection_t selection) {
    switch (selection) {
        case TABY_REUSABLE_CHOICE_1:
            return "left";
        case TABY_REUSABLE_CHOICE_2:
            return "right";
        case TABY_REUSABLE_CHOICE_NONE:
        case TABY_REUSABLE_CHOICE_ACTION:
        default:
            return "none";
    }
}

size_t taby_ble_choice_payload(
    char *out,
    size_t out_size,
    const taby_reusable_choice_signal_t *signal) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!signal) {
        return 0;
    }
    size_t length = finish(
        snprintf(
            out,
            out_size,
            "{\"signal\":%lu,\"choice\":\"%s\"}",
            (unsigned long)signal->signal,
            choice_name(signal->selection)),
        out_size);
    if (length == 0) {
        out[0] = '\0';
    }
    return length;
}
