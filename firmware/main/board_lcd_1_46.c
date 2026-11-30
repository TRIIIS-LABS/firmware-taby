/*
 * Board support for the Waveshare ESP32-S3-Touch-LCD-1.46 (412 x 412 round
 * IPS, SPD2010 display + touch controller). Implements the same API as
 * board_amoled_1_64.c, which the rest of the firmware calls; CMake builds
 * exactly one of the two files.
 *
 * Hardware (Waveshare schematic and ESP-IDF example):
 *   LCD QSPI   CS 21, SCLK 40, D0 46, D1 45, D2 42, D3 41 (TE 18 unused)
 *   Backlight  GPIO 5, PWM, active high
 *   I2C        SDA 11, SCL 10: TCA9554 0x20, SPD2010 touch 0x53,
 *              QMI8658 0x6B, PCF85063 RTC
 *   TCA9554    EXIO1 touch reset, EXIO2 LCD reset, EXIO3 SD CS,
 *              EXIO4/5 IMU interrupts (left as inputs here)
 *   Power      GPIO 7 holds battery power on, GPIO 6 power key
 *
 * The SPD2010 only accepts windows whose x start is a multiple of 4 and whose
 * x end is 4n+3. The rounder aligns y the same way, so the software rotation
 * used for 90/180/270 (412 = 4 * 103) keeps every window aligned.
 */
#include "board_amoled_1_64.h"

#include <assert.h>
#include <ctype.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_spd2010.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "board_1_46";

#define LCD_HOST SPI2_HOST
#define LCD_BIT_PER_PIXEL 16
#define LCD_PCLK_HZ (80 * 1000 * 1000)

#define PIN_NUM_LCD_CS GPIO_NUM_21
#define PIN_NUM_LCD_PCLK GPIO_NUM_40
#define PIN_NUM_LCD_DATA0 GPIO_NUM_46
#define PIN_NUM_LCD_DATA1 GPIO_NUM_45
#define PIN_NUM_LCD_DATA2 GPIO_NUM_42
#define PIN_NUM_LCD_DATA3 GPIO_NUM_41
#define PIN_NUM_LCD_BACKLIGHT GPIO_NUM_5
#define PIN_NUM_SYSTEM_POWER GPIO_NUM_7

#define DISP_W 412
#define DISP_H 412
/* A multiple of 4, so LVGL's chunks stay aligned for the SPD2010. */
#define DISP_DRAW_BUF_LINES 36
#define BOARD_MODEL_LOG "Round 1.46 LCD (SPD2010)"

#define BACKLIGHT_LEDC_TIMER LEDC_TIMER_0
#define BACKLIGHT_LEDC_MODE LEDC_LOW_SPEED_MODE
#define BACKLIGHT_LEDC_CHANNEL LEDC_CHANNEL_0
#define BACKLIGHT_LEDC_RESOLUTION LEDC_TIMER_13_BIT
#define BACKLIGHT_LEDC_MAX_DUTY ((1U << 13) - 1U)

#define BOARD_I2C_PORT I2C_NUM_0
#define BOARD_I2C_SCL GPIO_NUM_10
#define BOARD_I2C_SDA GPIO_NUM_11
#define BOARD_I2C_FREQ_HZ (400 * 1000)

#define TCA9554_ADDR 0x20
#define TCA9554_REG_OUTPUT 0x01
#define TCA9554_REG_CONFIG 0x03
#define EXIO_TOUCH_RST (1U << 0)
#define EXIO_LCD_RST (1U << 1)
#define EXIO_SD_CS (1U << 2)
#define EXIO_OUTPUTS (EXIO_TOUCH_RST | EXIO_LCD_RST | EXIO_SD_CS)

#define TOUCH_ADDR 0x53
#ifndef TABY_LCD_1_46_TOUCH_DEBUG
#define TABY_LCD_1_46_TOUCH_DEBUG 0
#endif
/* A still finger is reported only every 170-200 ms (measured), so a poll
   between two reports must not read as a release, or every hold would break
   into taps. Lifting is reported at once (weight 0); this only covers a
   lift whose report was lost. */
#define TOUCH_RELEASE_GRACE_US (350 * 1000LL)

#define TOUCH_TAP_MIN_US (60 * 1000LL)
#define TOUCH_TAP_MAX_US (700 * 1000LL)
#define TOUCH_TAP_REARM_US (180 * 1000LL)
#define TOUCH_HOLD_US (700 * 1000LL)
#define LCD_DEFAULT_BRIGHTNESS_PERCENT 100
#define TABY_DISPLAY_PREFS_NAMESPACE "taby_display"
#define TABY_DISPLAY_ORIENTATION_KEY "orientation"
#define TABY_DISPLAY_ORIENTATION_DEFAULT_MODE TABY_DISPLAY_ORIENTATION_MODE_LEFT

static esp_lcd_panel_handle_t s_panel_handle = NULL;
static esp_lcd_panel_io_handle_t s_panel_io_handle = NULL;
static SemaphoreHandle_t s_lvgl_mutex = NULL;
static SemaphoreHandle_t s_i2c_mutex = NULL;
static lv_disp_t *s_display = NULL;
static lv_indev_t *s_input_device = NULL;
static lv_disp_draw_buf_t s_draw_buf;
static lv_disp_drv_t s_disp_drv;
static lv_indev_drv_t s_indev_drv;
static lv_color_t *s_rotation_buf = NULL;
static esp_timer_handle_t s_tick_timer = NULL;
static uint8_t s_exio_output = EXIO_OUTPUTS;
static bool s_backlight_ready = false;

static board_amoled_1_64_touch_sample_t s_last_touch = {0};
static bool s_touch_press_active = false;
static int64_t s_touch_press_start_us = 0;
static int64_t s_touch_last_tap_us = 0;
static uint32_t s_touch_signal = 0;
static portMUX_TYPE s_touch_signal_lock = portMUX_INITIALIZER_UNLOCKED;
static board_amoled_1_64_gesture_t s_gesture = BOARD_AMOLED_1_64_GESTURE_NONE;
static uint32_t s_gesture_signal = 0;
static bool s_hold_reported = false;
static bool s_touch_raw_down = false;
static int64_t s_touch_raw_seen_us = 0;
static uint16_t s_touch_raw_x = 0;
static uint16_t s_touch_raw_y = 0;

static uint8_t s_brightness_percent = LCD_DEFAULT_BRIGHTNESS_PERCENT;
static uint8_t s_resume_brightness_percent = LCD_DEFAULT_BRIGHTNESS_PERCENT;
static uint8_t s_brightness_raw = 0xFF;
static bool s_display_enabled = true;
static bool s_display_orientation_loaded = false;
static taby_display_orientation_t s_display_orientation = TABY_DISPLAY_ORIENTATION_LEFT;
static taby_display_orientation_mode_t s_display_orientation_mode =
    TABY_DISPLAY_ORIENTATION_DEFAULT_MODE;
static bool s_touch_suppress_until_release = false;
static portMUX_TYPE s_orientation_state_lock = portMUX_INITIALIZER_UNLOCKED;
/* The QMI8658 is on the bus, but auto orientation is not calibrated for this
   board yet, so it is reported as unsupported rather than guessed. */
static taby_orientation_imu_diagnostics_t s_orientation_imu = {
    .supported = false,
    .available = false,
    .state = TABY_ORIENTATION_IMU_UNAVAILABLE,
};

static void board_record_gesture(board_amoled_1_64_gesture_t gesture);

/* ---------------------------------------------------------------- I2C --- */

static esp_err_t board_i2c_init(void) {
    if (!s_i2c_mutex) {
        s_i2c_mutex = xSemaphoreCreateMutex();
        if (!s_i2c_mutex) {
            return ESP_ERR_NO_MEM;
        }
    }
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = BOARD_I2C_SDA,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_io_num = BOARD_I2C_SCL,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = BOARD_I2C_FREQ_HZ,
        .clk_flags = 0,
    };
    ESP_RETURN_ON_ERROR(i2c_param_config(BOARD_I2C_PORT, &conf), TAG, "i2c_param_config failed");
    ESP_RETURN_ON_ERROR(i2c_driver_install(BOARD_I2C_PORT, conf.mode, 0, 0, 0), TAG, "i2c_driver_install failed");
    return ESP_OK;
}

static esp_err_t board_i2c_write(uint8_t addr, const uint8_t *data, size_t len) {
    if (!s_i2c_mutex || xSemaphoreTake(s_i2c_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = i2c_master_write_to_device(BOARD_I2C_PORT, addr, data, len, pdMS_TO_TICKS(100));
    xSemaphoreGive(s_i2c_mutex);
    return err;
}

static esp_err_t board_i2c_read(uint8_t addr, const uint8_t *reg, size_t reg_len,
                                uint8_t *data, size_t len) {
    if (!s_i2c_mutex || xSemaphoreTake(s_i2c_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = i2c_master_write_read_device(BOARD_I2C_PORT, addr, reg, reg_len, data, len,
                                                 pdMS_TO_TICKS(100));
    xSemaphoreGive(s_i2c_mutex);
    return err;
}

/* ------------------------------------------------------- IO expander --- */

static esp_err_t exio_write_outputs(void) {
    const uint8_t buf[2] = {TCA9554_REG_OUTPUT, s_exio_output};
    return board_i2c_write(TCA9554_ADDR, buf, sizeof(buf));
}

static esp_err_t exio_set(uint8_t mask, bool level) {
    if (level) {
        s_exio_output |= mask;
    } else {
        s_exio_output &= (uint8_t)~mask;
    }
    return exio_write_outputs();
}

static esp_err_t exio_init(void) {
    /* Drive the reset and SD-select lines high before they become outputs;
       EXIO4..8 stay inputs (the IMU drives two of them). */
    s_exio_output = EXIO_OUTPUTS;
    ESP_RETURN_ON_ERROR(exio_write_outputs(), TAG, "TCA9554 output write failed");
    const uint8_t config[2] = {TCA9554_REG_CONFIG, (uint8_t)~EXIO_OUTPUTS};
    return board_i2c_write(TCA9554_ADDR, config, sizeof(config));
}

/* ------------------------------------------------------------- Touch --- */

static esp_err_t touch_read(uint16_t reg, uint8_t *data, size_t len) {
    const uint8_t addr[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};
    return board_i2c_read(TOUCH_ADDR, addr, sizeof(addr), data, len);
}

static esp_err_t touch_command(uint16_t reg, uint8_t b0, uint8_t b1) {
    const uint8_t buf[4] = {(uint8_t)(reg >> 8), (uint8_t)reg, b0, b1};
    esp_err_t err = board_i2c_write(TOUCH_ADDR, buf, sizeof(buf));
    esp_rom_delay_us(200);
    return err;
}

#define touch_clear_int() touch_command(0x0200, 0x01, 0x00)
#define touch_cpu_start() touch_command(0x0400, 0x01, 0x00)
#define touch_point_mode() touch_command(0x5000, 0x00, 0x00)
#define touch_start() touch_command(0x4600, 0x00, 0x00)

/* One poll of the SPD2010 state machine; true with a point when a finger
   was reported in this poll. */
static bool spd2010_touch_poll(uint16_t *x, uint16_t *y) {
    uint8_t status[4] = {0};
    if (touch_read(0x2000, status, sizeof(status)) != ESP_OK) {
        return false;
    }
    esp_rom_delay_us(200);
    const bool pt_exist = status[0] & 0x01;
    const bool gesture = status[0] & 0x02;
    const bool aux = status[0] & 0x08;
    const bool in_bios = status[1] & 0x40;
    const bool in_cpu = status[1] & 0x20;
    const bool cpu_run = status[1] & 0x08;
    const uint16_t read_len = (uint16_t)status[3] << 8 | status[2];
#if TABY_LCD_1_46_TOUCH_DEBUG
    static uint32_t s_last_status = 0xFFFFFFFFU;
    const uint32_t packed = (uint32_t)status[0] | (uint32_t)status[1] << 8 | (uint32_t)read_len << 16;
    if (packed != s_last_status) {
        s_last_status = packed;
        ESP_LOGI(TAG, "touch status s0=0x%02x s1=0x%02x len=%u", status[0], status[1], (unsigned)read_len);
    }
#endif

    bool pressed = false;
    if (in_bios) {
        touch_clear_int();
        touch_cpu_start();
    } else if (in_cpu) {
        touch_point_mode();
        touch_start();
        touch_clear_int();
    } else if (cpu_run && read_len == 0) {
        touch_clear_int();
    } else if (pt_exist || gesture) {
        uint8_t packet[4 + 10 * 6] = {0};
        const size_t len = read_len > sizeof(packet) ? sizeof(packet) : read_len;
        if (len >= 10 && touch_read(0x0003, packet, len) == ESP_OK &&
            pt_exist && packet[4] <= 0x0A) {
            *x = (uint16_t)(((packet[7] & 0xF0) << 4) | packet[5]);
            *y = (uint16_t)(((packet[7] & 0x0F) << 8) | packet[6]);
            /* A report with weight 0 is the finger lifting. */
            pressed = packet[8] != 0;
            if (!pressed) {
                s_touch_raw_down = false;
            }
        }
#if TABY_LCD_1_46_TOUCH_DEBUG
        ESP_LOGI(TAG, "touch packet len=%u id=0x%02x x=%u y=%u w=%u pressed=%d", (unsigned)len, packet[4],
                 (unsigned)(((packet[7] & 0xF0) << 4) | packet[5]), (unsigned)(((packet[7] & 0x0F) << 8) | packet[6]),
                 packet[8], pressed);
#endif
        for (int i = 0; i < 4; ++i) {
            uint8_t hdp[8] = {0};
            if (touch_read(0xFC02, hdp, sizeof(hdp)) != ESP_OK) {
                break;
            }
            if (hdp[5] == 0x82) {
                touch_clear_int();
                break;
            }
            if (hdp[5] != 0x00) {
                break;
            }
            uint8_t rest[32];
            uint16_t next = (uint16_t)hdp[2] | (uint16_t)hdp[3] << 8;
            if (next == 0) {
                break;
            }
            touch_read(0x0003, rest, next > sizeof(rest) ? sizeof(rest) : next);
        }
    } else if (cpu_run && aux) {
        touch_clear_int();
    }
    return pressed;
}

static esp_err_t board_touch_init(void) {
    ESP_RETURN_ON_ERROR(exio_set(EXIO_TOUCH_RST, false), TAG, "touch reset low failed");
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_RETURN_ON_ERROR(exio_set(EXIO_TOUCH_RST, true), TAG, "touch reset high failed");
    vTaskDelay(pdMS_TO_TICKS(50));

    uint8_t version[18] = {0};
    if (touch_read(0x2600, version, sizeof(version)) != ESP_OK) {
        /* Taps stay off until the chip answers a poll; the face still works. */
        ESP_LOGW(TAG, "SPD2010 touch silent at start; polling continues");
        return ESP_OK;
    }
    ESP_LOGI(TAG, "SPD2010 touch dver=%u pid=0x%02x%02x%02x%02x",
             (unsigned)((version[5] << 8) | version[4]),
             version[9], version[8], version[7], version[6]);
    return ESP_OK;
}

static bool board_touch_read_raw(uint16_t *raw_x, uint16_t *raw_y) {
    uint16_t x = 0;
    uint16_t y = 0;
    const int64_t now_us = esp_timer_get_time();
    if (spd2010_touch_poll(&x, &y)) {
        s_touch_raw_down = true;
        s_touch_raw_seen_us = now_us;
        s_touch_raw_x = x;
        s_touch_raw_y = y;
    } else if (s_touch_raw_down && now_us - s_touch_raw_seen_us > TOUCH_RELEASE_GRACE_US) {
        s_touch_raw_down = false;
    }
    if (!s_touch_raw_down) {
        return false;
    }
    *raw_x = s_touch_raw_x;
    *raw_y = s_touch_raw_y;
    return true;
}

/* -------------------------------------------------------- Backlight --- */

static esp_err_t backlight_init(void) {
    const ledc_timer_config_t timer = {
        .speed_mode = BACKLIGHT_LEDC_MODE,
        .duty_resolution = BACKLIGHT_LEDC_RESOLUTION,
        .timer_num = BACKLIGHT_LEDC_TIMER,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight timer failed");
    const ledc_channel_config_t channel = {
        .gpio_num = PIN_NUM_LCD_BACKLIGHT,
        .speed_mode = BACKLIGHT_LEDC_MODE,
        .channel = BACKLIGHT_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = BACKLIGHT_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&channel), TAG, "backlight channel failed");
    s_backlight_ready = true;
    return ESP_OK;
}

static uint8_t brightness_raw_for_percent(uint8_t percent) {
    return (uint8_t)(((uint16_t)percent * 255U + 50U) / 100U);
}

static esp_err_t apply_brightness_raw(uint8_t raw) {
    if (!s_backlight_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    const uint32_t duty = ((uint32_t)raw * BACKLIGHT_LEDC_MAX_DUTY + 127U) / 255U;
    ESP_RETURN_ON_ERROR(ledc_set_duty(BACKLIGHT_LEDC_MODE, BACKLIGHT_LEDC_CHANNEL, duty), TAG, "set duty failed");
    ESP_RETURN_ON_ERROR(ledc_update_duty(BACKLIGHT_LEDC_MODE, BACKLIGHT_LEDC_CHANNEL), TAG, "update duty failed");
    s_brightness_raw = raw;
    return ESP_OK;
}

/* ------------------------------------------------------ Orientation --- */

static const char *display_orientation_name_for_value(taby_display_orientation_t orientation) {
    switch (orientation) {
        case TABY_DISPLAY_ORIENTATION_RIGHT:
            return "right";
        case TABY_DISPLAY_ORIENTATION_ROTATE_90:
            return "90";
        case TABY_DISPLAY_ORIENTATION_ROTATE_270:
            return "270";
        case TABY_DISPLAY_ORIENTATION_LEFT:
        default:
            return "left";
    }
}

static uint16_t display_rotation_degrees_for_value(taby_display_orientation_t orientation) {
    switch (orientation) {
        case TABY_DISPLAY_ORIENTATION_RIGHT:
            return 180U;
        case TABY_DISPLAY_ORIENTATION_ROTATE_90:
            return 90U;
        case TABY_DISPLAY_ORIENTATION_ROTATE_270:
            return 270U;
        case TABY_DISPLAY_ORIENTATION_LEFT:
        default:
            return 0U;
    }
}

static const char *display_orientation_mode_name_for_value(taby_display_orientation_mode_t mode) {
    switch (mode) {
        case TABY_DISPLAY_ORIENTATION_MODE_AUTO:
            return "auto";
        case TABY_DISPLAY_ORIENTATION_MODE_RIGHT:
            return "right";
        case TABY_DISPLAY_ORIENTATION_MODE_ROTATE_90:
            return "90";
        case TABY_DISPLAY_ORIENTATION_MODE_ROTATE_270:
            return "270";
        case TABY_DISPLAY_ORIENTATION_MODE_LEFT:
        default:
            return "left";
    }
}

static bool display_orientation_mode_is_valid(taby_display_orientation_mode_t mode) {
    return mode == TABY_DISPLAY_ORIENTATION_MODE_AUTO ||
           mode == TABY_DISPLAY_ORIENTATION_MODE_LEFT ||
           mode == TABY_DISPLAY_ORIENTATION_MODE_RIGHT ||
           mode == TABY_DISPLAY_ORIENTATION_MODE_ROTATE_90 ||
           mode == TABY_DISPLAY_ORIENTATION_MODE_ROTATE_270;
}

static bool display_orientation_mode_is_supported_for_target(taby_display_orientation_mode_t mode) {
    return mode != TABY_DISPLAY_ORIENTATION_MODE_AUTO;
}

static taby_display_orientation_t display_orientation_for_mode(
    taby_display_orientation_mode_t mode, taby_display_orientation_t fallback) {
    switch (mode) {
        case TABY_DISPLAY_ORIENTATION_MODE_LEFT:
            return TABY_DISPLAY_ORIENTATION_LEFT;
        case TABY_DISPLAY_ORIENTATION_MODE_RIGHT:
            return TABY_DISPLAY_ORIENTATION_RIGHT;
        case TABY_DISPLAY_ORIENTATION_MODE_ROTATE_90:
            return TABY_DISPLAY_ORIENTATION_ROTATE_90;
        case TABY_DISPLAY_ORIENTATION_MODE_ROTATE_270:
            return TABY_DISPLAY_ORIENTATION_ROTATE_270;
        case TABY_DISPLAY_ORIENTATION_MODE_AUTO:
        default:
            return fallback;
    }
}

static esp_err_t load_display_orientation(void) {
    if (s_display_orientation_loaded) {
        return ESP_OK;
    }
    s_display_orientation_mode = TABY_DISPLAY_ORIENTATION_DEFAULT_MODE;
    s_display_orientation = display_orientation_for_mode(
        TABY_DISPLAY_ORIENTATION_DEFAULT_MODE, TABY_DISPLAY_ORIENTATION_LEFT);

    nvs_handle_t handle;
    esp_err_t err = nvs_open(TABY_DISPLAY_PREFS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        s_display_orientation_loaded = true;
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(err, TAG, "display prefs nvs open failed");

    uint8_t stored_mode = (uint8_t)TABY_DISPLAY_ORIENTATION_DEFAULT_MODE;
    err = nvs_get_u8(handle, TABY_DISPLAY_ORIENTATION_KEY, &stored_mode);
    nvs_close(handle);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        return err;
    }
    if (err == ESP_OK &&
        display_orientation_mode_is_valid((taby_display_orientation_mode_t)stored_mode)) {
        taby_display_orientation_mode_t mode = (taby_display_orientation_mode_t)stored_mode;
        if (!display_orientation_mode_is_supported_for_target(mode)) {
            mode = TABY_DISPLAY_ORIENTATION_DEFAULT_MODE;
        }
        s_display_orientation_mode = mode;
        s_display_orientation = display_orientation_for_mode(mode, s_display_orientation);
    }
    s_display_orientation_loaded = true;
    ESP_LOGI(TAG, "display orientation mode=%s rotation=%u",
             display_orientation_mode_name_for_value(s_display_orientation_mode),
             display_rotation_degrees_for_value(s_display_orientation));
    return ESP_OK;
}

static esp_err_t persist_display_orientation_mode(taby_display_orientation_mode_t mode) {
    nvs_handle_t handle;
    ESP_RETURN_ON_ERROR(nvs_open(TABY_DISPLAY_PREFS_NAMESPACE, NVS_READWRITE, &handle),
                        TAG, "display prefs nvs open failed");
    esp_err_t err = nvs_set_u8(handle, TABY_DISPLAY_ORIENTATION_KEY, (uint8_t)mode);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

static esp_err_t erase_persisted_display_orientation(void) {
    nvs_handle_t handle;
    ESP_RETURN_ON_ERROR(nvs_open(TABY_DISPLAY_PREFS_NAMESPACE, NVS_READWRITE, &handle),
                        TAG, "display prefs nvs open failed");
    esp_err_t err = nvs_erase_key(handle, TABY_DISPLAY_ORIENTATION_KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

/* Rotation happens in lvgl_flush_cb, so applying one only redraws. */
static esp_err_t apply_display_orientation(taby_display_orientation_t orientation) {
    taskENTER_CRITICAL(&s_orientation_state_lock);
    s_display_orientation = orientation;
    s_touch_suppress_until_release = true;
    taskEXIT_CRITICAL(&s_orientation_state_lock);
    s_touch_press_active = false;
    s_touch_press_start_us = 0;
    s_last_touch.pressed = false;
    if (s_input_device) {
        lv_indev_reset(s_input_device, NULL);
    }
    if (s_display) {
        lv_obj_t *active_screen = lv_disp_get_scr_act(s_display);
        if (active_screen) {
            lv_obj_invalidate(active_screen);
            lv_refr_now(s_display);
        }
    }
    ESP_LOGI(TAG, "display orientation=%s rotation=%u",
             display_orientation_name_for_value(orientation),
             display_rotation_degrees_for_value(orientation));
    return ESP_OK;
}

static void restore_display_orientation_after_persistence_failure(
    taby_display_orientation_mode_t previous_mode,
    taby_display_orientation_t previous_orientation) {
    (void)apply_display_orientation(previous_orientation);
    taskENTER_CRITICAL(&s_orientation_state_lock);
    s_display_orientation_mode = previous_mode;
    taskEXIT_CRITICAL(&s_orientation_state_lock);
}

/* ------------------------------------------------------------- LVGL --- */

static void lvgl_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_map) {
    (void)drv;
    const taby_display_orientation_t orientation = board_amoled_1_64_display_orientation();
    const int w = area->x2 - area->x1 + 1;
    const int h = area->y2 - area->y1 + 1;

    if (orientation == TABY_DISPLAY_ORIENTATION_LEFT) {
        esp_lcd_panel_draw_bitmap(s_panel_handle, area->x1, area->y1,
                                  area->x2 + 1, area->y2 + 1, color_map);
        return;
    }

    assert(s_rotation_buf != NULL);
    assert((size_t)w * (size_t)h <= (size_t)DISP_W * DISP_DRAW_BUF_LINES);
    int px1;
    int py1;
    int pw;
    int ph;
    if (orientation == TABY_DISPLAY_ORIENTATION_RIGHT) {
        px1 = DISP_W - 1 - area->x2;
        py1 = DISP_H - 1 - area->y2;
        pw = w;
        ph = h;
        const size_t n = (size_t)w * (size_t)h;
        for (size_t i = 0; i < n; ++i) {
            s_rotation_buf[n - 1 - i] = color_map[i];
        }
    } else if (orientation == TABY_DISPLAY_ORIENTATION_ROTATE_90) {
        /* Logical (x, y) lands on panel (H-1-y, x). */
        px1 = DISP_H - 1 - area->y2;
        py1 = area->x1;
        pw = h;
        ph = w;
        for (int sy = 0; sy < h; ++sy) {
            for (int sx = 0; sx < w; ++sx) {
                s_rotation_buf[sx * h + (h - 1 - sy)] = color_map[sy * w + sx];
            }
        }
    } else {
        /* ROTATE_270: logical (x, y) lands on panel (y, W-1-x). */
        px1 = area->y1;
        py1 = DISP_W - 1 - area->x2;
        pw = h;
        ph = w;
        for (int sy = 0; sy < h; ++sy) {
            for (int sx = 0; sx < w; ++sx) {
                s_rotation_buf[(w - 1 - sx) * h + sy] = color_map[sy * w + sx];
            }
        }
    }
    esp_lcd_panel_draw_bitmap(s_panel_handle, px1, py1, px1 + pw, py1 + ph, s_rotation_buf);
}

static bool lvgl_flush_ready(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_io_event_data_t *edata,
                             void *user_ctx) {
    (void)panel_io;
    (void)edata;
    lv_disp_flush_ready((lv_disp_drv_t *)user_ctx);
    return false;
}

static void lvgl_rounder_cb(struct _lv_disp_drv_t *disp_drv, lv_area_t *area) {
    (void)disp_drv;
    area->x1 = (area->x1 >> 2) << 2;
    area->y1 = (area->y1 >> 2) << 2;
    area->x2 = ((area->x2 >> 2) << 2) + 3;
    area->y2 = ((area->y2 >> 2) << 2) + 3;
}

static void lvgl_tick_cb(void *arg) {
    (void)arg;
    lv_tick_inc(2);
}

static void lvgl_touch_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    (void)drv;
    uint16_t raw_x = 0;
    uint16_t raw_y = 0;
    if (!board_touch_read_raw(&raw_x, &raw_y)) {
        taskENTER_CRITICAL(&s_orientation_state_lock);
        s_touch_suppress_until_release = false;
        taskEXIT_CRITICAL(&s_orientation_state_lock);
        if (s_touch_press_active) {
            const int64_t now_us = esp_timer_get_time();
            const int64_t press_us = now_us - s_touch_press_start_us;
            const int64_t since_last_tap_us = now_us - s_touch_last_tap_us;
            s_touch_press_active = false;
            if (s_hold_reported) {
                s_hold_reported = false;
                board_record_gesture(BOARD_AMOLED_1_64_GESTURE_HOLD_END);
            } else if (press_us >= TOUCH_TAP_MIN_US && press_us <= TOUCH_TAP_MAX_US + TOUCH_RELEASE_GRACE_US &&
                       since_last_tap_us >= TOUCH_TAP_REARM_US) {
                s_touch_last_tap_us = now_us;
                taskENTER_CRITICAL(&s_touch_signal_lock);
                s_touch_signal += 1U;
                taskEXIT_CRITICAL(&s_touch_signal_lock);
                board_record_gesture(BOARD_AMOLED_1_64_GESTURE_TAP);
            }
        }
        s_last_touch.pressed = false;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    bool suppress_touch;
    taskENTER_CRITICAL(&s_orientation_state_lock);
    suppress_touch = s_touch_suppress_until_release;
    taskEXIT_CRITICAL(&s_orientation_state_lock);
    if (suppress_touch) {
        if (s_hold_reported) {
            s_hold_reported = false;
            board_record_gesture(BOARD_AMOLED_1_64_GESTURE_HOLD_END);
        }
        s_touch_press_active = false;
        s_last_touch.pressed = false;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    if (!s_touch_press_active) {
        s_touch_press_active = true;
        s_touch_press_start_us = esp_timer_get_time();
        s_hold_reported = false;
    } else if (!s_hold_reported && esp_timer_get_time() - s_touch_press_start_us >= TOUCH_HOLD_US) {
        s_hold_reported = true;
        board_record_gesture(BOARD_AMOLED_1_64_GESTURE_HOLD_START);
    }

    uint16_t mapped_x = raw_x < DISP_W ? raw_x : DISP_W - 1;
    uint16_t mapped_y = raw_y < DISP_H ? raw_y : DISP_H - 1;
    uint16_t logical_x = mapped_x;
    uint16_t logical_y = mapped_y;
    switch (board_amoled_1_64_display_orientation()) {
        case TABY_DISPLAY_ORIENTATION_RIGHT:
            logical_x = DISP_W - 1U - mapped_x;
            logical_y = DISP_H - 1U - mapped_y;
            break;
        case TABY_DISPLAY_ORIENTATION_ROTATE_90:
            logical_x = mapped_y;
            logical_y = DISP_H - 1U - mapped_x;
            break;
        case TABY_DISPLAY_ORIENTATION_ROTATE_270:
            logical_x = DISP_W - 1U - mapped_y;
            logical_y = mapped_x;
            break;
        case TABY_DISPLAY_ORIENTATION_LEFT:
        default:
            break;
    }
    s_last_touch.x = logical_x;
    s_last_touch.y = logical_y;
    s_last_touch.pressed = true;
    data->point.x = logical_x;
    data->point.y = logical_y;
    data->state = LV_INDEV_STATE_PRESSED;
}

static void lvgl_task(void *arg) {
    (void)arg;
    while (true) {
        if (board_amoled_1_64_lock(10)) {
            uint32_t delay_ms = lv_timer_handler();
            board_amoled_1_64_unlock();
            if (delay_ms > 500) delay_ms = 500;
            if (delay_ms < 1) delay_ms = 1;
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* ------------------------------------------------------- Public API --- */

bool board_amoled_1_64_lock(int timeout_ms) {
    if (!s_lvgl_mutex) {
        return true;
    }
    TickType_t timeout = (timeout_ms < 0) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTake(s_lvgl_mutex, timeout) == pdTRUE;
}

void board_amoled_1_64_unlock(void) {
    if (s_lvgl_mutex) {
        xSemaphoreGive(s_lvgl_mutex);
    }
}

lv_disp_t *board_amoled_1_64_display(void) {
    return s_display;
}

void board_amoled_1_64_last_touch(board_amoled_1_64_touch_sample_t *sample) {
    if (sample) {
        *sample = s_last_touch;
    }
}

static void board_record_gesture(board_amoled_1_64_gesture_t gesture) {
    taskENTER_CRITICAL(&s_touch_signal_lock);
    s_gesture = gesture;
    s_gesture_signal += 1U;
    taskEXIT_CRITICAL(&s_touch_signal_lock);
}

void board_amoled_1_64_gesture_signal(board_amoled_1_64_gesture_state_t *state) {
    if (!state) {
        return;
    }
    taskENTER_CRITICAL(&s_touch_signal_lock);
    state->signal = s_gesture_signal;
    state->gesture = s_gesture;
    taskEXIT_CRITICAL(&s_touch_signal_lock);
}

uint32_t board_amoled_1_64_touch_signal(void) {
    uint32_t signal;
    taskENTER_CRITICAL(&s_touch_signal_lock);
    signal = s_touch_signal;
    taskEXIT_CRITICAL(&s_touch_signal_lock);
    return signal;
}

uint16_t board_amoled_1_64_width(void) {
    return DISP_W;
}

uint16_t board_amoled_1_64_height(void) {
    return DISP_H;
}

uint8_t board_amoled_1_64_brightness_percent(void) {
    return s_brightness_percent;
}

uint8_t board_amoled_1_64_brightness_raw(void) {
    return s_brightness_raw;
}

esp_err_t board_amoled_1_64_set_brightness_percent(uint8_t percent) {
    if (!s_panel_io_handle) {
        return ESP_ERR_INVALID_STATE;
    }
    if (percent > 100) {
        percent = 100;
    }
    if (percent > 0) {
        s_resume_brightness_percent = percent;
        s_display_enabled = true;
    } else {
        s_display_enabled = false;
    }
    uint8_t raw = s_display_enabled ? brightness_raw_for_percent(percent) : 0;
    esp_err_t err = apply_brightness_raw(raw);
    if (err == ESP_OK) {
        s_brightness_percent = percent;
    }
    return err;
}

esp_err_t board_amoled_1_64_set_display_enabled(bool enabled) {
    if (!s_panel_io_handle) {
        return ESP_ERR_INVALID_STATE;
    }
    if (enabled && s_brightness_percent == 0) {
        s_brightness_percent = s_resume_brightness_percent > 0
            ? s_resume_brightness_percent
            : LCD_DEFAULT_BRIGHTNESS_PERCENT;
    }
    uint8_t raw = enabled ? brightness_raw_for_percent(s_brightness_percent) : 0;
    esp_err_t err = apply_brightness_raw(raw);
    if (err == ESP_OK) {
        s_display_enabled = enabled;
    }
    return err;
}

bool board_amoled_1_64_display_enabled(void) {
    return s_display_enabled;
}

taby_display_orientation_t board_amoled_1_64_display_orientation(void) {
    taby_display_orientation_t orientation;
    taskENTER_CRITICAL(&s_orientation_state_lock);
    orientation = s_display_orientation;
    taskEXIT_CRITICAL(&s_orientation_state_lock);
    return orientation;
}

const char *board_amoled_1_64_display_orientation_name(void) {
    return display_orientation_name_for_value(board_amoled_1_64_display_orientation());
}

uint16_t board_amoled_1_64_display_rotation_degrees(void) {
    return display_rotation_degrees_for_value(board_amoled_1_64_display_orientation());
}

taby_display_orientation_mode_t board_amoled_1_64_display_orientation_mode(void) {
    taby_display_orientation_mode_t mode;
    taskENTER_CRITICAL(&s_orientation_state_lock);
    mode = s_display_orientation_mode;
    taskEXIT_CRITICAL(&s_orientation_state_lock);
    return mode;
}

const char *board_amoled_1_64_display_orientation_mode_name(void) {
    return display_orientation_mode_name_for_value(board_amoled_1_64_display_orientation_mode());
}

bool board_amoled_1_64_display_orientation_auto_supported(void) {
    return false;
}

void board_amoled_1_64_display_orientation_status(taby_display_orientation_status_t *status) {
    if (!status) {
        return;
    }
    taskENTER_CRITICAL(&s_orientation_state_lock);
    status->mode = s_display_orientation_mode;
    status->orientation = s_display_orientation;
    taskEXIT_CRITICAL(&s_orientation_state_lock);
    status->mode_name = display_orientation_mode_name_for_value(status->mode);
    status->orientation_name = display_orientation_name_for_value(status->orientation);
    status->rotation_degrees = display_rotation_degrees_for_value(status->orientation);
    status->auto_supported = false;
}

bool board_amoled_1_64_parse_display_orientation_mode(const char *value,
                                                      taby_display_orientation_mode_t *out_mode) {
    if (!value || !out_mode) {
        return false;
    }
    while (*value && isspace((unsigned char)*value)) {
        value++;
    }
    size_t len = strlen(value);
    while (len > 0 && isspace((unsigned char)value[len - 1])) {
        len--;
    }
    if ((len == 4 && strncasecmp(value, "left", len) == 0) || (len == 1 && value[0] == '0')) {
        *out_mode = TABY_DISPLAY_ORIENTATION_MODE_LEFT;
        return true;
    }
    if ((len == 5 && strncasecmp(value, "right", len) == 0) || (len == 3 && strncmp(value, "180", len) == 0)) {
        *out_mode = TABY_DISPLAY_ORIENTATION_MODE_RIGHT;
        return true;
    }
    if (len == 2 && strncmp(value, "90", len) == 0) {
        *out_mode = TABY_DISPLAY_ORIENTATION_MODE_ROTATE_90;
        return true;
    }
    if (len == 3 && strncmp(value, "270", len) == 0) {
        *out_mode = TABY_DISPLAY_ORIENTATION_MODE_ROTATE_270;
        return true;
    }
    if (len == 4 && strncasecmp(value, "auto", len) == 0) {
        *out_mode = TABY_DISPLAY_ORIENTATION_MODE_AUTO;
        return true;
    }
    return false;
}

esp_err_t board_amoled_1_64_set_display_orientation_mode(taby_display_orientation_mode_t mode) {
    if (!display_orientation_mode_is_valid(mode)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!display_orientation_mode_is_supported_for_target(mode)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    ESP_RETURN_ON_ERROR(load_display_orientation(), TAG, "load display orientation failed");
    taby_display_orientation_mode_t previous_mode;
    taby_display_orientation_t previous_orientation;
    taskENTER_CRITICAL(&s_orientation_state_lock);
    previous_mode = s_display_orientation_mode;
    previous_orientation = s_display_orientation;
    taskEXIT_CRITICAL(&s_orientation_state_lock);

    taby_display_orientation_t desired = display_orientation_for_mode(mode, previous_orientation);
    if (mode == previous_mode && desired == previous_orientation) {
        return ESP_OK;
    }
    if (desired != previous_orientation) {
        ESP_RETURN_ON_ERROR(apply_display_orientation(desired), TAG, "apply display orientation failed");
    }
    if (mode != previous_mode) {
        esp_err_t persist_err = persist_display_orientation_mode(mode);
        if (persist_err != ESP_OK) {
            restore_display_orientation_after_persistence_failure(previous_mode, previous_orientation);
            return persist_err;
        }
    }
    taskENTER_CRITICAL(&s_orientation_state_lock);
    s_display_orientation_mode = mode;
    taskEXIT_CRITICAL(&s_orientation_state_lock);
    return ESP_OK;
}

esp_err_t board_amoled_1_64_reset_display_orientation(void) {
    taby_display_orientation_mode_t previous_mode;
    taby_display_orientation_t previous_orientation;
    taskENTER_CRITICAL(&s_orientation_state_lock);
    previous_mode = s_display_orientation_mode;
    previous_orientation = s_display_orientation;
    taskEXIT_CRITICAL(&s_orientation_state_lock);

    const taby_display_orientation_t default_orientation = display_orientation_for_mode(
        TABY_DISPLAY_ORIENTATION_DEFAULT_MODE, TABY_DISPLAY_ORIENTATION_LEFT);
    if (previous_orientation != default_orientation) {
        ESP_RETURN_ON_ERROR(apply_display_orientation(default_orientation), TAG,
                            "apply default display orientation failed");
    }
    esp_err_t erase_err = erase_persisted_display_orientation();
    if (erase_err != ESP_OK) {
        restore_display_orientation_after_persistence_failure(previous_mode, previous_orientation);
        return erase_err;
    }
    taskENTER_CRITICAL(&s_orientation_state_lock);
    s_display_orientation_mode = TABY_DISPLAY_ORIENTATION_DEFAULT_MODE;
    s_display_orientation = default_orientation;
    s_display_orientation_loaded = true;
    taskEXIT_CRITICAL(&s_orientation_state_lock);
    return ESP_OK;
}

void board_amoled_1_64_orientation_imu_diagnostics(taby_orientation_imu_diagnostics_t *diagnostics) {
    if (!diagnostics) {
        return;
    }
    taskENTER_CRITICAL(&s_orientation_state_lock);
    *diagnostics = s_orientation_imu;
    taskEXIT_CRITICAL(&s_orientation_state_lock);
    diagnostics->sample_age_ms = UINT32_MAX;
}

const char *board_amoled_1_64_orientation_imu_state_name(taby_orientation_imu_state_t state) {
    switch (state) {
        case TABY_ORIENTATION_IMU_READ_ERROR:
            return "read_error";
        case TABY_ORIENTATION_IMU_MOVING:
            return "moving";
        case TABY_ORIENTATION_IMU_FLAT:
            return "flat";
        case TABY_ORIENTATION_IMU_AMBIGUOUS:
            return "ambiguous";
        case TABY_ORIENTATION_IMU_STABILIZING:
            return "stabilizing";
        case TABY_ORIENTATION_IMU_STABLE:
            return "stable";
        case TABY_ORIENTATION_IMU_UNAVAILABLE:
        default:
            return "unavailable";
    }
}

esp_err_t board_amoled_1_64_init(void) {
    if (s_display) {
        return ESP_OK;
    }

    static lv_color_t *buf1 = NULL;
    static lv_color_t *buf2 = NULL;
    ESP_RETURN_ON_ERROR(load_display_orientation(), TAG, "load display orientation failed");
    s_touch_press_active = false;
    s_touch_press_start_us = 0;
    s_touch_last_tap_us = 0;
    taskENTER_CRITICAL(&s_touch_signal_lock);
    s_touch_signal = 0;
    taskEXIT_CRITICAL(&s_touch_signal_lock);

    /* Keeps the board on when it runs from its battery. */
    const gpio_config_t system_power_config = {
        .pin_bit_mask = 1ULL << PIN_NUM_SYSTEM_POWER,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&system_power_config), TAG, "system power gpio config failed");
    gpio_set_level(PIN_NUM_SYSTEM_POWER, 1);

    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight init failed");
    ESP_RETURN_ON_ERROR(board_i2c_init(), TAG, "board_i2c_init failed");
    ESP_RETURN_ON_ERROR(exio_init(), TAG, "TCA9554 init failed");

    ESP_RETURN_ON_ERROR(exio_set(EXIO_LCD_RST, false), TAG, "lcd reset low failed");
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_RETURN_ON_ERROR(exio_set(EXIO_LCD_RST, true), TAG, "lcd reset high failed");
    vTaskDelay(pdMS_TO_TICKS(100));

    const spi_bus_config_t bus_cfg = SPD2010_PANEL_BUS_QSPI_CONFIG(
        PIN_NUM_LCD_PCLK, PIN_NUM_LCD_DATA0, PIN_NUM_LCD_DATA1, PIN_NUM_LCD_DATA2, PIN_NUM_LCD_DATA3,
        DISP_W * DISP_DRAW_BUF_LINES * LCD_BIT_PER_PIXEL / 8);
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_HOST, &bus_cfg, SPI_DMA_CH_AUTO), TAG, "spi_bus_initialize failed");

    const esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = PIN_NUM_LCD_CS,
        .dc_gpio_num = -1,
        .spi_mode = 0,
        .pclk_hz = LCD_PCLK_HZ,
        .trans_queue_depth = 10,
        .on_color_trans_done = lvgl_flush_ready,
        .user_ctx = &s_disp_drv,
        .lcd_cmd_bits = 32,
        .lcd_param_bits = 8,
        .flags = {
            .quad_mode = true,
        },
    };
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_config, &s_panel_io_handle),
        TAG, "esp_lcd_new_panel_io_spi failed");

    spd2010_vendor_config_t vendor_config = {
        .flags = {
            .use_qspi_interface = 1,
        },
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = -1, /* the hardware reset went through EXIO2 above */
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = LCD_BIT_PER_PIXEL,
        .vendor_config = &vendor_config,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_spd2010(s_panel_io_handle, &panel_config, &s_panel_handle),
                        TAG, "new panel failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel_handle), TAG, "panel reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel_handle), TAG, "panel init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel_handle, true), TAG, "panel on failed");

    ESP_RETURN_ON_ERROR(board_touch_init(), TAG, "board_touch_init failed");

    lv_init();

    buf1 = heap_caps_malloc(DISP_W * DISP_DRAW_BUF_LINES * sizeof(lv_color_t), MALLOC_CAP_DMA);
    buf2 = heap_caps_malloc(DISP_W * DISP_DRAW_BUF_LINES * sizeof(lv_color_t), MALLOC_CAP_DMA);
    s_rotation_buf = heap_caps_malloc(DISP_W * DISP_DRAW_BUF_LINES * sizeof(lv_color_t), MALLOC_CAP_DMA);
    if (!buf1 || !buf2 || !s_rotation_buf) {
        return ESP_ERR_NO_MEM;
    }
    lv_disp_draw_buf_init(&s_draw_buf, buf1, buf2, DISP_W * DISP_DRAW_BUF_LINES);

    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res = DISP_W;
    s_disp_drv.ver_res = DISP_H;
    s_disp_drv.flush_cb = lvgl_flush_cb;
    s_disp_drv.rounder_cb = lvgl_rounder_cb;
    s_disp_drv.draw_buf = &s_draw_buf;
    s_disp_drv.user_data = s_panel_handle;
    s_display = lv_disp_drv_register(&s_disp_drv);

    lv_indev_drv_init(&s_indev_drv);
    s_indev_drv.type = LV_INDEV_TYPE_POINTER;
    s_indev_drv.disp = s_display;
    s_indev_drv.read_cb = lvgl_touch_read_cb;
    s_input_device = lv_indev_drv_register(&s_indev_drv);
    if (!s_input_device) {
        return ESP_FAIL;
    }

    const esp_timer_create_args_t tick_args = {
        .callback = &lvgl_tick_cb,
        .name = "taby_lvgl_tick",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&tick_args, &s_tick_timer), TAG, "tick timer create failed");
    ESP_RETURN_ON_ERROR(esp_timer_start_periodic(s_tick_timer, 2 * 1000), TAG, "tick timer start failed");

    s_lvgl_mutex = xSemaphoreCreateMutex();
    if (!s_lvgl_mutex) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(lvgl_task, "taby_lvgl", 12 * 1024, NULL, 2, NULL) != pdPASS) {
        return ESP_FAIL;
    }

    /* The backlight stays dark until here, so the panel's power-on RAM
       never shows. */
    ESP_RETURN_ON_ERROR(board_amoled_1_64_set_brightness_percent(LCD_DEFAULT_BRIGHTNESS_PERCENT),
                        TAG, "set default brightness failed");

    ESP_LOGI(TAG, "%s board bring-up complete", BOARD_MODEL_LOG);
    return ESP_OK;
}
