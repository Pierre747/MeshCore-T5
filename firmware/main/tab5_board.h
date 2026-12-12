#ifndef TAB5_BOARD_H
#define TAB5_BOARD_H
/* M5Stack Tab5: what CORE5 needs of the board. The steps and values follow
 * Espressif's espressif/m5stack_tab5 BSP (Apache-2.0), without its LVGL
 * port (CORE5 runs LVGL 10 with its own glue, tab5_display.c), its camera,
 * audio and USB.
 *
 * The three screens the Tab5 has shipped with are found by the touch
 * controller answering on I2C: ILI9881C + GT911, ST7123 (touch firmware 3),
 * ST7121 (touch firmware 1). The panel is 720 × 1280 portrait; CORE5 turns
 * it to 1280 × 720 landscape. */
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"
#include <stdbool.h>

#define TAB5_PANEL_WIDTH  720
#define TAB5_PANEL_HEIGHT 1280

/* The M5-Bus serial port of the GPS module (M5Stack GPS v2.1, switches 2 and
 * 7 on): the Tab5 receives on G7 and sends on G6, 115 200 bauds 8N1. */
#define TAB5_GPS_RX_PIN   7
#define TAB5_GPS_TX_PIN   6
#define TAB5_GPS_BAUD     115200

typedef enum {
    TAB5_SCREEN_UNKNOWN = 0,
    TAB5_SCREEN_ILI9881C,
    TAB5_SCREEN_ST7123,
    TAB5_SCREEN_ST7121,
} tab5_screen_t;

/* I2C, the two PI4IOE5V6408 I/O expanders, power of the screen and touch,
 * and the 5 V of the M5-Bus (the GPS module). */
esp_err_t tab5_board_init(void);
/* Which screen this Tab5 has (after tab5_board_init). */
tab5_screen_t tab5_board_screen(void);
const char *tab5_board_screen_name(void);
/* The MIPI-DSI panel, RGB565, initialised and on (backlight still off). */
esp_err_t tab5_board_display(esp_lcd_panel_handle_t *panel);
esp_err_t tab5_board_touch(esp_lcd_touch_handle_t *touch);
/* Level of the touch controller's interrupt line (diagnostic). */
int tab5_board_touch_int_level(void);
/* Backlight 0..100 %. */
esp_err_t tab5_board_backlight(unsigned int percent);
/* 5 V on the M5-Bus (EXT 5V): the GPS module and others take power there. */
esp_err_t tab5_board_ext_5v(bool on);
/* Power of the ESP32-C6 that carries the Wi-Fi (expander 0x44, P0). */
esp_err_t tab5_board_wifi_power(bool on);
/* Camera sensor out of reset (expander 0x43, P6), or held in it. */
esp_err_t tab5_board_camera_enable(bool on);
/* Speaker amplifier (NS4150B, expander 0x43, P1): on only while a sound
 * plays (no hiss, no current at rest). */
esp_err_t tab5_board_speaker(bool on);
/* The system I2C bus (GPIO 31/32): expanders, touch, INA226, camera SCCB, ES8388. */
i2c_master_bus_handle_t tab5_board_i2c(void);
/* Level read back on the C6 power pin (expander 0x44, P0): 1 on, 0 off, -1 unreadable. */
int tab5_board_wifi_power_level(void);
/* Power: enables battery charging (expander 0x44, as M5Stack's firmware)
 * and the INA226 monitor of the NP-F550 pack. */
esp_err_t tab5_board_power_init(void);
/* Pack voltage (mV), shunt voltage (µV, 5 mΩ: 1 mA per 5 µV, positive
 * while the pack discharges) and USB-C power present. */
esp_err_t tab5_board_power_read(uint32_t *pack_mv, int32_t *shunt_uv, bool *usb_c);
/* The microSD card (SDMMC, 4 bits), FAT, at mount_point. */
esp_err_t tab5_board_sdcard(const char *mount_point);
#endif
