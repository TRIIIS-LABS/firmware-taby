/* Runs the firmware's Bluetooth handshake payloads off-device, for
   tests/test_bluetooth.py.

   Modes, one JSON object per input line out, the payload hex-encoded:
     info     lines "<hex device id> <hex version> <room>": characteristic 0007
     shipped  no input: 0007 for a typical id and this build's own version
     choice   lines "<signal> <selection 0-3> <room>": characteristic 0006
   Built with sanitizers. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "taby_ble_payload.h"
#include "taby_build_info.h"

/* taby_build_info.c asks the asset pack for its version; there is none here. */
const char *taby_asset_store_pack_version(void) { return ""; }

static int hex_value(int ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

static void decode_hex(const char *hex, char *out, size_t out_size) {
    size_t used = 0;
    for (size_t i = 0; hex[i] && hex[i + 1]; i += 2) {
        int high = hex_value((unsigned char)hex[i]);
        int low = hex_value((unsigned char)hex[i + 1]);
        if (high < 0 || low < 0 || used + 1 >= out_size) break;
        out[used++] = (char)(high * 16 + low);
    }
    out[used] = '\0';
}

/* The payload goes out hex-encoded, so the test sees its bytes exactly. */
static void print_result(const char *payload, size_t length, size_t room) {
    printf("{\"length\":%zu,\"room\":%zu,\"terminated\":%s,\"payload\":\"", length, room,
           strlen(payload) == length ? "true" : "false");
    for (size_t i = 0; i < length; ++i) printf("%02x", (unsigned char)payload[i]);
    printf("\"}\n");
}

/* Each call writes into a buffer of exactly `room` bytes on the heap, so the
   sanitizers catch a write past the end. */
static char *room_of(size_t room) {
    char *out = malloc(room == 0 ? 1 : room);
    if (!out) abort();
    memset(out, 'x', room == 0 ? 1 : room);
    return out;
}

int main(int argc, char **argv) {
    char line[1024];
    if (argc >= 2 && strcmp(argv[1], "info") == 0) {
        while (fgets(line, sizeof(line), stdin)) {
            char id_hex[512] = {0}, version_hex[256] = {0};
            size_t room = 0;
            if (sscanf(line, "%511s %255s %zu", id_hex, version_hex, &room) != 3) return 2;
            char device_id[256], version[128];
            decode_hex(strcmp(id_hex, "-") == 0 ? "" : id_hex, device_id, sizeof(device_id));
            decode_hex(strcmp(version_hex, "-") == 0 ? "" : version_hex, version, sizeof(version));
            char *out = room_of(room);
            size_t length = taby_ble_info_payload(out, room, device_id, version);
            print_result(room == 0 ? "" : out, length, room);
            free(out);
        }
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "shipped") == 0) {
        char out[TABY_BLE_INFO_PAYLOAD_SIZE];
        size_t length = taby_ble_info_payload(out, sizeof(out), "taby_a0f262e49588", taby_firmware_version());
        print_result(out, length, sizeof(out));
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "choice") == 0) {
        while (fgets(line, sizeof(line), stdin)) {
            unsigned long signal = 0;
            int selection = 0;
            size_t room = 0;
            if (sscanf(line, "%lu %d %zu", &signal, &selection, &room) != 3) return 2;
            taby_reusable_choice_signal_t state = {
                .signal = (uint32_t)signal,
                .selection = (taby_reusable_choice_selection_t)selection,
            };
            char *out = room_of(room);
            size_t length = taby_ble_choice_payload(out, room, &state);
            print_result(room == 0 ? "" : out, length, room);
            free(out);
        }
        return 0;
    }
    fprintf(stderr, "usage: ble_payload_driver info|shipped|choice\n");
    return 2;
}
