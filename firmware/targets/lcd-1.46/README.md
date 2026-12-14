# Taby lcd-1.46 firmware target (community port, untested by TRIIIS-LABS)

- Waveshare ESP32-S3-Touch-LCD-1.46 (412x412 round IPS, cover glass)
- SPD2010 QSPI display and SPD2010 touch (I2C 0x53), TCA9554 IO expander (0x20)
- 16MB flash and 8MB octal PSRAM; uses the shared 16MB `partitions.csv`
- the `assets/lcd-1.46` pack, generated from `assets/round-1.32` by
  `tools/make_lcd_1_46_assets.py` (GIFs scaled 466 -> 412)

Board code: `main/board_lcd_1_46.c`. Driver: `components/esp_lcd_spd2010`.
