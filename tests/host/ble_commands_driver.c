/* Runs taby_ble_commands.c (the full Bluetooth contract) off-device, for
   tests/test_bluetooth_contract.py.

   One input line, one JSON line out. Strings arrive hex-encoded ("-" is
   empty, "~" is NULL); a builder's result goes out hex-encoded with its
   length, the room it was given and whether it ended where it said:
     kind <text>                                 {"kind":"NAME"}
     offered <capability>                        {"offered":true|false}
     word <text> <room>
     ok <word> <json> <room>
     err <reason> <detail> <room>
     brightness <percent> <raw> <room>
     eye <mode> <room> <count> <mode>...
     season <season> <look> <left> <max> <room>
     gesture <signal> <gesture> <room>
     choicesig <signal> <selection> <room>
     abilities <id> <fw> <assets> <target> <shape> <room> <count> <capability>...
     name <id> <room>
   Built with sanitizers: every builder writes into a heap buffer of exactly
   `room` bytes, so a write past the end aborts. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "taby_ble_commands.h"

#define MAX_WORDS 64

static int hex_value(int ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

/* NULL for "~", "" for "-", else the decoded bytes (owned by the caller). */
static char *decode(const char *hex) {
    if (strcmp(hex, "~") == 0) return NULL;
    char *out = calloc(strlen(hex) / 2 + 2, 1);
    if (!out) abort();
    if (strcmp(hex, "-") == 0) return out;
    size_t used = 0;
    for (size_t i = 0; hex[i] && hex[i + 1]; i += 2) {
        int high = hex_value((unsigned char)hex[i]);
        int low = hex_value((unsigned char)hex[i + 1]);
        if (high < 0 || low < 0) break;
        out[used++] = (char)(high * 16 + low);
    }
    return out;
}

static char *room_of(size_t room) {
    char *out = malloc(room == 0 ? 1 : room);
    if (!out) abort();
    memset(out, 'x', room == 0 ? 1 : room);
    return out;
}

static void print_result(const char *out, size_t length, size_t room) {
    const char *text = room == 0 ? "" : out;
    printf("{\"length\":%zu,\"room\":%zu,\"terminated\":%s,\"payload\":\"", length, room,
           strlen(text) == length ? "true" : "false");
    for (size_t i = 0; i < length; ++i) printf("%02x", (unsigned char)text[i]);
    printf("\"}\n");
}

static const char *kind_name(taby_ble_command_kind_t kind) {
    switch (kind) {
        case TABY_BLE_COMMAND_DISPLAY: return "DISPLAY";
        case TABY_BLE_COMMAND_UI: return "UI";
        case TABY_BLE_COMMAND_BRIGHTNESS: return "BRIGHTNESS";
        case TABY_BLE_COMMAND_ORIENTATION: return "ORIENTATION";
        case TABY_BLE_COMMAND_EYE_MOTION: return "EYE_MOTION";
        case TABY_BLE_COMMAND_SEASON: return "SEASON";
        case TABY_BLE_COMMAND_VOICE_MOTION: return "VOICE_MOTION";
        case TABY_BLE_COMMAND_GESTURE_SIGNAL: return "GESTURE_SIGNAL";
        case TABY_BLE_COMMAND_CHOICE_SIGNAL: return "CHOICE_SIGNAL";
        case TABY_BLE_COMMAND_PING: return "PING";
        case TABY_BLE_COMMAND_BLUETOOTH_OFF: return "BLUETOOTH_OFF";
        case TABY_BLE_COMMAND_BLUETOOTH_KEEP: return "BLUETOOTH_KEEP";
        case TABY_BLE_COMMAND_USB_ONLY: return "USB_ONLY";
    }
    return "?";
}

int main(void) {
    char line[16384];
    while (fgets(line, sizeof(line), stdin)) {
        char *words[MAX_WORDS] = {0};
        size_t count = 0;
        for (char *token = strtok(line, " \n"); token && count < MAX_WORDS; token = strtok(NULL, " \n")) {
            words[count++] = token;
        }
        if (count == 0) continue;
        const char *mode = words[0];
        char *a = count > 1 ? decode(words[1]) : NULL;
        if (strcmp(mode, "kind") == 0) {
            printf("{\"kind\":\"%s\"}\n", kind_name(taby_ble_command_kind(a)));
        } else if (strcmp(mode, "offered") == 0) {
            printf("{\"offered\":%s}\n", taby_ble_capability_offered(a) ? "true" : "false");
        } else if (strcmp(mode, "word") == 0) {
            size_t room = strtoul(words[2], NULL, 10);
            char *out = room_of(room);
            print_result(out, taby_ble_command_word(out, room, a), room);
            free(out);
        } else if (strcmp(mode, "ok") == 0 || strcmp(mode, "err") == 0) {
            char *b = decode(words[2]);
            size_t room = strtoul(words[3], NULL, 10);
            char *out = room_of(room);
            size_t length = strcmp(mode, "ok") == 0 ? taby_ble_ok_reply(out, room, a, b)
                                                    : taby_ble_error_reply(out, room, a, b);
            print_result(out, length, room);
            free(out);
            free(b);
        } else if (strcmp(mode, "brightness") == 0) {
            size_t room = strtoul(words[3], NULL, 10);
            char *out = room_of(room);
            print_result(out, taby_ble_brightness_json(out, room, (unsigned)strtoul(words[1], NULL, 10),
                                                       (unsigned)strtoul(words[2], NULL, 10)), room);
            free(out);
        } else if (strcmp(mode, "eye") == 0) {
            size_t room = strtoul(words[2], NULL, 10);
            size_t n = strtoul(words[3], NULL, 10);
            char *modes[MAX_WORDS] = {0};
            for (size_t i = 0; i < n && 4 + i < count; ++i) modes[i] = decode(words[4 + i]);
            char *out = room_of(room);
            print_result(out, taby_ble_eye_motion_json(out, room, a, (const char *const *)modes, n), room);
            free(out);
            for (size_t i = 0; i < n; ++i) free(modes[i]);
        } else if (strcmp(mode, "season") == 0) {
            char *b = decode(words[2]);
            size_t room = strtoul(words[5], NULL, 10);
            char *out = room_of(room);
            print_result(out, taby_ble_season_json(out, room, a, b, (uint32_t)strtoul(words[3], NULL, 10),
                                                   (uint32_t)strtoul(words[4], NULL, 10)), room);
            free(out);
            free(b);
        } else if (strcmp(mode, "gesture") == 0) {
            size_t room = strtoul(words[3], NULL, 10);
            char *out = room_of(room);
            print_result(out, taby_ble_gesture_json(out, room, (uint32_t)strtoul(words[1], NULL, 10),
                                                    (unsigned)strtoul(words[2], NULL, 10)), room);
            free(out);
        } else if (strcmp(mode, "choicesig") == 0) {
            char *b = decode(words[2]);
            size_t room = strtoul(words[3], NULL, 10);
            char *out = room_of(room);
            print_result(out, taby_ble_choice_signal_json(out, room, (uint32_t)strtoul(words[1], NULL, 10), b),
                         room);
            free(out);
            free(b);
        } else if (strcmp(mode, "abilities") == 0) {
            char *fw = decode(words[2]), *assets = decode(words[3]), *target = decode(words[4]),
                 *shape = decode(words[5]);
            size_t room = strtoul(words[6], NULL, 10);
            size_t n = strtoul(words[7], NULL, 10);
            char *caps[MAX_WORDS] = {0};
            for (size_t i = 0; i < n && 8 + i < count; ++i) caps[i] = decode(words[8 + i]);
            taby_ble_abilities_t abilities = {
                .device_id = a, .firmware_version = fw, .assets_version = assets,
                .hardware_target = target, .display_shape = shape,
                .capabilities = (const char *const *)caps, .capability_count = n,
            };
            char *out = room_of(room);
            print_result(out, taby_ble_abilities_payload(out, room, &abilities), room);
            free(out);
            for (size_t i = 0; i < n; ++i) free(caps[i]);
            free(fw); free(assets); free(target); free(shape);
        } else if (strcmp(mode, "name") == 0) {
            size_t room = strtoul(words[2], NULL, 10);
            char *out = room_of(room);
            print_result(out, taby_ble_device_name(out, room, a), room);
            free(out);
        } else {
            fprintf(stderr, "unknown mode %s\n", mode);
            return 2;
        }
        free(a);
    }
    return 0;
}
