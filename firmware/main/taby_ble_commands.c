#include "taby_ble_commands.h"

#include <stdio.h>
#include <string.h>

static bool is_space(char c) {
    return c == ' ' || c == '\t';
}

/* The command is exactly `word`, or `word` and "?". */
static bool is_word_or_query(const char *text, const char *word) {
    size_t length = strlen(word);
    return strncmp(text, word, length) == 0 &&
           (text[length] == '\0' || (text[length] == '?' && text[length + 1] == '\0'));
}

/* `word`, `word?`, or `word` then a space and more. */
static bool is_command(const char *text, const char *word) {
    size_t length = strlen(word);
    return is_word_or_query(text, word) ||
           (strncmp(text, word, length) == 0 && is_space(text[length]));
}

/* The value after `word ` with spaces skipped, or NULL when text is not that command. */
static const char *argument_of(const char *text, const char *word) {
    size_t length = strlen(word);
    if (strncmp(text, word, length) != 0 || !is_space(text[length])) {
        return NULL;
    }
    const char *value = text + length;
    while (is_space(*value)) {
        value++;
    }
    return value;
}

static bool value_is(const char *value, const char *wanted) {
    size_t length = strlen(wanted);
    if (strncmp(value, wanted, length) != 0) {
        return false;
    }
    for (const char *rest = value + length; *rest; ++rest) {
        if (!is_space(*rest)) {
            return false;
        }
    }
    return true;
}

static const char *const k_usb_only[] = {
    "INFO", "DIAG", "USB_DEBUG", "TABY:USB_DEBUG", "LOGS", "SETUP_INFO", "SETUP_START",
    "WIFI_NETWORKS", "WIFI_NEARBY", "WIFI_FORGET", "WIFI_PREFER", "PROVISION", "CLAIM",
    "ONBOARDING_RESET", "FACTORY_RESET", "TOUCH_SIGNAL", "CMD",
};

taby_ble_command_kind_t taby_ble_command_kind(const char *text) {
    if (!text) {
        return TABY_BLE_COMMAND_DISPLAY;
    }
    if (strncmp(text, "UI/", 3) == 0) {
        return TABY_BLE_COMMAND_UI;
    }
    if (is_command(text, "BRIGHTNESS")) {
        return TABY_BLE_COMMAND_BRIGHTNESS;
    }
    if (is_command(text, "DISPLAY_ORIENTATION")) {
        return TABY_BLE_COMMAND_ORIENTATION;
    }
    if (is_command(text, "EYE_MOTION")) {
        return TABY_BLE_COMMAND_EYE_MOTION;
    }
    if (is_command(text, "SEASON")) {
        return TABY_BLE_COMMAND_SEASON;
    }
    if (argument_of(text, "VOICE_MOTION")) {
        return TABY_BLE_COMMAND_VOICE_MOTION;
    }
    if (strcmp(text, "GESTURE_SIGNAL") == 0) {
        return TABY_BLE_COMMAND_GESTURE_SIGNAL;
    }
    if (strcmp(text, "CHOICE_SIGNAL") == 0) {
        return TABY_BLE_COMMAND_CHOICE_SIGNAL;
    }
    if (strcmp(text, "PING") == 0) {
        return TABY_BLE_COMMAND_PING;
    }
    const char *transport_default = argument_of(text, "TRANSPORT_DEFAULT");
    const char *transport_mode = argument_of(text, "TRANSPORT_MODE");
    if (transport_default && value_is(transport_default, "usb")) {
        return TABY_BLE_COMMAND_BLUETOOTH_OFF;
    }
    if ((transport_default && value_is(transport_default, "bluetooth")) ||
        (transport_mode && value_is(transport_mode, "bluetooth"))) {
        return TABY_BLE_COMMAND_BLUETOOTH_KEEP;
    }
    if (is_command(text, "TRANSPORT_DEFAULT") || is_command(text, "TRANSPORT_MODE")) {
        return TABY_BLE_COMMAND_USB_ONLY;
    }
    for (size_t i = 0; i < sizeof(k_usb_only) / sizeof(k_usb_only[0]); ++i) {
        if (is_command(text, k_usb_only[i])) {
            return TABY_BLE_COMMAND_USB_ONLY;
        }
    }
    return TABY_BLE_COMMAND_DISPLAY;
}

static size_t finish(int written, char *out, size_t out_size, size_t max) {
    if (written > 0 && (size_t)written < out_size && (size_t)written <= max) {
        return (size_t)written;
    }
    if (out && out_size > 0) {
        out[0] = '\0';
    }
    return 0;
}

static bool printable(const char *text, bool allow_empty) {
    if (!text || (!allow_empty && text[0] == '\0')) {
        return false;
    }
    for (const unsigned char *c = (const unsigned char *)text; *c; ++c) {
        if (*c < 0x20 || *c > 0x7e || *c == '"' || *c == '\\') {
            return false;
        }
    }
    return true;
}

size_t taby_ble_command_word(char *out, size_t out_size, const char *text) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!text) {
        return 0;
    }
    size_t length = 0;
    while (text[length] && !is_space(text[length]) && text[length] != '?' && length < 32) {
        length++;
    }
    char word[33];
    memcpy(word, text, length);
    word[length] = '\0';
    if (!printable(word, false)) {
        return 0;
    }
    return finish(snprintf(out, out_size, "%s", word), out, out_size, TABY_BLE_REPLY_MAX);
}

size_t taby_ble_ok_reply(char *out, size_t out_size, const char *word, const char *json) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!printable(word, false)) {
        return 0;
    }
    int written = json && json[0]
        ? snprintf(out, out_size, "OK %s %s", word, json)
        : snprintf(out, out_size, "OK %s", word);
    return finish(written, out, out_size, TABY_BLE_REPLY_MAX);
}

size_t taby_ble_error_reply(char *out, size_t out_size, const char *reason, const char *detail) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!printable(reason, false)) {
        return 0;
    }
    int written = detail && detail[0]
        ? snprintf(out, out_size, "ERR %s %s", reason, detail)
        : snprintf(out, out_size, "ERR %s", reason);
    return finish(written, out, out_size, TABY_BLE_REPLY_MAX);
}

size_t taby_ble_brightness_json(char *out, size_t out_size, unsigned percent, unsigned raw) {
    if (!out || out_size == 0) {
        return 0;
    }
    return finish(
        snprintf(out, out_size, "{\"percent\":%u,\"raw\":%u}", percent, raw),
        out, out_size, TABY_BLE_REPLY_MAX);
}

size_t taby_ble_eye_motion_json(
    char *out,
    size_t out_size,
    const char *mode,
    const char *const *modes,
    size_t mode_count) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!printable(mode, true) || (!modes && mode_count > 0)) {
        return 0;
    }
    int used = snprintf(out, out_size, "{\"mode\":\"%s\",\"modes\":[", mode);
    for (size_t i = 0; i < mode_count && used > 0 && (size_t)used < out_size; ++i) {
        if (!printable(modes[i], true)) {
            return finish(-1, out, out_size, 0);
        }
        used += snprintf(out + used, out_size - (size_t)used, "%s\"%s\"", i == 0 ? "" : ",", modes[i]);
    }
    if (used > 0 && (size_t)used < out_size) {
        used += snprintf(out + used, out_size - (size_t)used, "]}");
    }
    return finish(used, out, out_size, TABY_BLE_REPLY_MAX);
}

size_t taby_ble_season_json(
    char *out,
    size_t out_size,
    const char *season,
    const char *look,
    uint32_t seconds_left,
    uint32_t max_seconds) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!printable(season, true) || !printable(look, true)) {
        return 0;
    }
    return finish(
        snprintf(
            out,
            out_size,
            "{\"season\":\"%s\",\"look\":\"%s\",\"seconds_left\":%lu,\"max_seconds\":%lu}",
            season,
            look,
            (unsigned long)seconds_left,
            (unsigned long)max_seconds),
        out, out_size, TABY_BLE_REPLY_MAX);
}

size_t taby_ble_gesture_json(char *out, size_t out_size, uint32_t signal, unsigned gesture) {
    static const char *const names[] = {"none", "tap", "hold_start", "hold_end"};
    if (!out || out_size == 0) {
        return 0;
    }
    const char *name = gesture < sizeof(names) / sizeof(names[0]) ? names[gesture] : "none";
    return finish(
        snprintf(out, out_size, "{\"signal\":%lu,\"gesture\":\"%s\"}", (unsigned long)signal, name),
        out, out_size, TABY_BLE_REPLY_MAX);
}

size_t taby_ble_choice_signal_json(char *out, size_t out_size, uint32_t signal, const char *selection) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!printable(selection, false)) {
        return 0;
    }
    return finish(
        snprintf(out, out_size, "{\"signal\":%lu,\"selection\":\"%s\"}", (unsigned long)signal, selection),
        out, out_size, TABY_BLE_REPLY_MAX);
}

static const char *const k_usb_serial_only_capabilities[] = {"info", "diag", "logs", "wifi_setup"};

bool taby_ble_capability_offered(const char *capability) {
    if (!capability || capability[0] == '\0') {
        return false;
    }
    for (size_t i = 0; i < sizeof(k_usb_serial_only_capabilities) / sizeof(k_usb_serial_only_capabilities[0]); ++i) {
        if (strcmp(capability, k_usb_serial_only_capabilities[i]) == 0) {
            return false;
        }
    }
    return true;
}

size_t taby_ble_abilities_payload(char *out, size_t out_size, const taby_ble_abilities_t *abilities) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!abilities || !printable(abilities->device_id, false) ||
        !printable(abilities->firmware_version, false) || !printable(abilities->assets_version, true) ||
        !printable(abilities->hardware_target, true) || !printable(abilities->display_shape, true) ||
        (!abilities->capabilities && abilities->capability_count > 0)) {
        return 0;
    }
    int used = snprintf(
        out,
        out_size,
        "{\"schema\":\"taby_ble_abilities_v1\",\"device_id\":\"%s\",\"firmware_version\":\"%s\","
        "\"assets_version\":\"%s\",\"hardware_target\":\"%s\",\"display_shape\":\"%s\",\"capabilities\":[",
        abilities->device_id,
        abilities->firmware_version,
        abilities->assets_version,
        abilities->hardware_target,
        abilities->display_shape);
    bool first = true;
    for (size_t i = 0; i < abilities->capability_count && used > 0 && (size_t)used < out_size; ++i) {
        const char *capability = abilities->capabilities[i];
        if (!taby_ble_capability_offered(capability)) {
            continue;
        }
        if (!printable(capability, false)) {
            return finish(-1, out, out_size, 0);
        }
        used += snprintf(out + used, out_size - (size_t)used, "%s\"%s\"", first ? "" : ",", capability);
        first = false;
    }
    if (used > 0 && (size_t)used < out_size) {
        used += snprintf(out + used, out_size - (size_t)used, "]}");
    }
    return finish(used, out, out_size, TABY_BLE_ABILITIES_MAX);
}

size_t taby_ble_device_name(char *out, size_t out_size, const char *device_id) {
    if (!out || out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!device_id || device_id[0] == '\0') {
        return finish(snprintf(out, out_size, "Taby"), out, out_size, TABY_BLE_DEVICE_NAME_MAX);
    }
    size_t length = strlen(device_id);
    const char *suffix = device_id + (length > 6 ? length - 6 : 0);
    return finish(snprintf(out, out_size, "Taby %s", suffix), out, out_size, TABY_BLE_DEVICE_NAME_MAX);
}
