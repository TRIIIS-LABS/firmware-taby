#pragma once

/* Everything a USB Taby does, over Bluetooth (1.4.4, the full contract).

   The desktop writes one command line to characteristic 0002 and reads one
   reply on 0003. The reply is the USB reply with "TABY:" dropped and "OK "
   put in front when the USB reply has no OK/ERR word of its own, so USB
   `TABY:SEASON {...}` is `OK SEASON {...}` here and `TABY:ERR x` is `ERR x`.

   Characteristic 0008 says what this Taby can do: the same facts and key
   names as USB INFO, with the USB-serial-only capabilities left out.
   Characteristic 0009 is the face's latest gesture, as GESTURE_SIGNAL.

   Every function here is pure, so the host tests run it as it ships
   (tests/test_bluetooth.py). Builders return the length written, or 0 when
   the result cannot be written whole; out is then "". */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A reply never exceeds this, so it fits one notify at the MTU macOS uses. */
#define TABY_BLE_REPLY_MAX 200
#define TABY_BLE_REPLY_SIZE (TABY_BLE_REPLY_MAX + 1)
/* 0008 stays one long read of at most this many bytes. */
#define TABY_BLE_ABILITIES_MAX 480
#define TABY_BLE_ABILITIES_SIZE (TABY_BLE_ABILITIES_MAX + 1)
#define TABY_BLE_GESTURE_PAYLOAD_SIZE 64
#define TABY_BLE_DEVICE_NAME_MAX 31

typedef enum {
    TABY_BLE_COMMAND_DISPLAY = 0,      /* a clip id, S, or any other word: the display path */
    TABY_BLE_COMMAND_UI,               /* UI/<screen>?... */
    TABY_BLE_COMMAND_BRIGHTNESS,       /* BRIGHTNESS <0-100> | BRIGHTNESS | BRIGHTNESS? */
    TABY_BLE_COMMAND_ORIENTATION,      /* DISPLAY_ORIENTATION[?| <mode>] */
    TABY_BLE_COMMAND_EYE_MOTION,       /* EYE_MOTION[?| <mode>] */
    TABY_BLE_COMMAND_SEASON,           /* SEASON[?| christmas <look> <s>| off] */
    TABY_BLE_COMMAND_VOICE_MOTION,     /* VOICE_MOTION <talk> ... */
    TABY_BLE_COMMAND_GESTURE_SIGNAL,   /* GESTURE_SIGNAL */
    TABY_BLE_COMMAND_CHOICE_SIGNAL,    /* CHOICE_SIGNAL */
    TABY_BLE_COMMAND_PING,             /* PING */
    TABY_BLE_COMMAND_BLUETOOTH_OFF,    /* TRANSPORT_DEFAULT usb */
    TABY_BLE_COMMAND_BLUETOOTH_KEEP,   /* TRANSPORT_DEFAULT|TRANSPORT_MODE bluetooth */
    TABY_BLE_COMMAND_USB_ONLY,         /* INFO, DIAG, LOGS, Wi-Fi, CLAIM, resets, other transports */
} taby_ble_command_kind_t;

taby_ble_command_kind_t taby_ble_command_kind(const char *text);

/* The first word of a command, for `ERR unsupported_command <WORD>`. */
size_t taby_ble_command_word(char *out, size_t out_size, const char *text);

/* `OK <word>` or `OK <word> <json>`. */
size_t taby_ble_ok_reply(char *out, size_t out_size, const char *word, const char *json);
/* `ERR <reason>` or `ERR <reason> <detail>`. */
size_t taby_ble_error_reply(char *out, size_t out_size, const char *reason, const char *detail);

/* The JSON bodies, byte for byte as USB prints them (cJSON, unformatted). */
size_t taby_ble_brightness_json(char *out, size_t out_size, unsigned percent, unsigned raw);
size_t taby_ble_eye_motion_json(
    char *out,
    size_t out_size,
    const char *mode,
    const char *const *modes,
    size_t mode_count);
size_t taby_ble_season_json(
    char *out,
    size_t out_size,
    const char *season,
    const char *look,
    uint32_t seconds_left,
    uint32_t max_seconds);
/* gesture: 0 none, 1 tap, 2 hold_start, 3 hold_end (board_amoled_1_64.h). */
size_t taby_ble_gesture_json(char *out, size_t out_size, uint32_t signal, unsigned gesture);
size_t taby_ble_choice_signal_json(char *out, size_t out_size, uint32_t signal, const char *selection);

typedef struct {
    const char *device_id;
    const char *firmware_version;
    const char *assets_version;
    const char *hardware_target;
    const char *display_shape;
    const char *const *capabilities; /* USB INFO's list, in its order */
    size_t capability_count;
} taby_ble_abilities_t;

/* Characteristic 0008. USB-serial-only capabilities (info, diag, logs,
   wifi_setup) are left out; a string that is not plain printable ASCII
   without quotes or backslashes is no payload. */
size_t taby_ble_abilities_payload(char *out, size_t out_size, const taby_ble_abilities_t *abilities);

/* Whether a capability works over Bluetooth too. */
bool taby_ble_capability_offered(const char *capability);

/* "Taby " and the last six characters of the device id; "Taby" without one. */
size_t taby_ble_device_name(char *out, size_t out_size, const char *device_id);
