# SPD2010 QSPI panel driver (Espressif, Apache-2.0), as shipped in Waveshare's
# ESP32-S3-Touch-LCD-1.46 ESP-IDF example. Used only by the lcd-1.46 target.
idf_component_register(SRCS "esp_lcd_spd2010.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_lcd driver)
