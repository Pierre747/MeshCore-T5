/* M5Stack Tab5 board bring-up for CORE5.
 *
 * Adapted from Espressif's espressif/m5stack_tab5 BSP (esp-bsp,
 * bsp/m5stack_tab5/src: bsp_display.c, bsp_feature_en.c, bsp_i2c.c,
 * bsp_storage.c), SPDX-License-Identifier: Apache-2.0, Copyright Espressif
 * Systems (Shanghai) CO LTD. The 5 V of the M5-Bus (EXT 5V: expander 0x43,
 * pin P2) comes from M5Stack's M5Tab5-UserDemo (bsp_set_ext_5v_en). */
#include "tab5_board.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/sdmmc_host.h"
#include "hal/axi_icm_ll.h"
#include "esp_check.h"
#include "esp_io_expander_pi4ioe5v6408.h"
#include "esp_lcd_ili9881c.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_st7123.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lcd_touch_st7123.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

#include "tab5_init_ili9881c.h"
#include "tab5_init_st7121.h"
#include "tab5_init_st7123.h"

static const char *TAG = "tab5";

#define I2C_PORT        1
#define I2C_SDA         GPIO_NUM_31
#define I2C_SCL         GPIO_NUM_32
#define BACKLIGHT_GPIO  GPIO_NUM_22
#define BACKLIGHT_CH    LEDC_CHANNEL_1
#define TOUCH_INT_GPIO  GPIO_NUM_23
/* Expander 0x43 */
#define PIN_SPEAKER_EN  IO_EXPANDER_PIN_NUM_1 /* NS4150B amplifier (BSP: BSP_SPEAKER_EN) */
#define PIN_EXT_5V      IO_EXPANDER_PIN_NUM_2
/* Expander 0x44 (M5Tab5-UserDemo, bsp_io_expander_pi4ioe_init). Not driven
 * before 0.4.1: charging stayed disabled (the IP2326 only charges once the
 * Tab5 enables it). */
#define PIN_WLAN_PWR    IO_EXPANDER_PIN_NUM_0 /* power of the ESP32-C6 (Wi-Fi) */
#define PIN_QC_EN_N     IO_EXPANDER_PIN_NUM_5 /* quick charge, active low */
#define PIN_USB_C_DET   IO_EXPANDER_PIN_NUM_6 /* input: USB-C power present */
#define PIN_CHG_EN      IO_EXPANDER_PIN_NUM_7 /* battery charging enabled */
/* INA226 power monitor on the pack (5 mΩ shunt). */
#define INA226_ADDR     0x41
#define INA226_CONFIG   0x4527 /* 16 averages, 1.1 ms bus and shunt, continuous */
#define PIN_LCD_EN      IO_EXPANDER_PIN_NUM_4
#define PIN_TOUCH_EN    IO_EXPANDER_PIN_NUM_5
#define PIN_CAM_RST     IO_EXPANDER_PIN_NUM_6 /* camera sensor: low holds it in reset */
/* MIPI-DSI */
#define DSI_LANES       2
#define DSI_LANE_MBPS   1000
#define DSI_LANE_MBPS_ST7121 965
#define DSI_PHY_LDO_CHAN 3   /* LDO_VO3 feeds VDD_MIPI_DPHY */
#define DSI_PHY_LDO_MV  2500
/* microSD */
#define SD_LDO_CHAN     4

static i2c_master_bus_handle_t i2c;
static esp_io_expander_handle_t expander;
static esp_io_expander_handle_t expander2;   /* 0x44: charge and USB-C */
static i2c_master_dev_handle_t ina226;
static esp_ldo_channel_handle_t dsi_phy_ldo;
static tab5_screen_t screen = TAB5_SCREEN_UNKNOWN;

static esp_err_t detect_screen(void)
{
    if (i2c_master_probe(i2c, ESP_LCD_TOUCH_IO_I2C_ST7123_ADDRESS, 100) == ESP_OK) {
        esp_lcd_panel_io_handle_t io = NULL;
        esp_lcd_panel_io_i2c_config_t io_config = ESP_LCD_TOUCH_IO_I2C_ST7123_CONFIG();
        uint8_t firmware = 0;
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(i2c, &io_config, &io), TAG, "ST712x touch IO");
        esp_err_t err = esp_lcd_panel_io_rx_param(io, 0x0000, &firmware, sizeof(firmware));
        esp_lcd_panel_io_del(io);
        ESP_RETURN_ON_ERROR(err, TAG, "ST712x touch firmware version");
        if (firmware == 1)
            screen = TAB5_SCREEN_ST7121;
        else if (firmware == 3)
            screen = TAB5_SCREEN_ST7123;
        else {
            ESP_LOGE(TAG, "ST712x touch firmware %u not known", firmware);
            return ESP_ERR_NOT_SUPPORTED;
        }
    } else if (i2c_master_probe(i2c, ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP, 100) == ESP_OK) {
        screen = TAB5_SCREEN_ILI9881C;
    } else {
        ESP_LOGE(TAG, "no touch controller answers: screen unknown");
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "screen: %s", tab5_board_screen_name());
    return ESP_OK;
}

esp_err_t tab5_board_init(void)
{
    if (i2c != NULL)
        return ESP_OK;
    const i2c_master_bus_config_t bus = {
        .i2c_port = I2C_PORT,
        .sda_io_num = I2C_SDA,
        .scl_io_num = I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus, &i2c), TAG, "I2C");
    ESP_RETURN_ON_ERROR(esp_io_expander_new_i2c_pi4ioe5v6408(i2c, ESP_IO_EXPANDER_I2C_PI4IOE5V6408_ADDRESS_LOW, &expander),
                        TAG, "I/O expander 0x43");
    esp_err_t err = ESP_OK;
    /* Screen: LCD_EN released by a pull-up, as the BSP does (no 3.3 V push on
     * the panel's reset). */
    err |= esp_io_expander_set_pullupdown(expander, PIN_LCD_EN, IO_EXPANDER_PULL_UP);
    err |= esp_io_expander_set_dir(expander, PIN_LCD_EN, IO_EXPANDER_INPUT);
    err |= esp_io_expander_set_output_mode(expander, PIN_LCD_EN, IO_EXPANDER_OUTPUT_MODE_OPEN_DRAIN);
    /* Touch powered. */
    err |= esp_io_expander_set_dir(expander, PIN_TOUCH_EN, IO_EXPANDER_OUTPUT);
    err |= esp_io_expander_set_level(expander, PIN_TOUCH_EN, 1);
    err |= esp_io_expander_set_output_mode(expander, PIN_TOUCH_EN, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
    ESP_RETURN_ON_ERROR(err, TAG, "screen and touch power");
    ESP_RETURN_ON_ERROR(tab5_board_ext_5v(true), TAG, "M5-Bus 5 V");
    vTaskDelay(pdMS_TO_TICKS(500)); /* the touch controller wakes up */
    return detect_screen();
}

tab5_screen_t tab5_board_screen(void) { return screen; }

int tab5_board_touch_int_level(void) { return gpio_get_level(TOUCH_INT_GPIO); }

const char *tab5_board_screen_name(void)
{
    switch (screen) {
    case TAB5_SCREEN_ILI9881C: return "ILI9881C + GT911";
    case TAB5_SCREEN_ST7123: return "ST7123";
    case TAB5_SCREEN_ST7121: return "ST7121";
    default: return "inconnu";
    }
}

i2c_master_bus_handle_t tab5_board_i2c(void) { return i2c; }

esp_err_t tab5_board_speaker(bool on)
{
    ESP_RETURN_ON_FALSE(expander != NULL, ESP_ERR_INVALID_STATE, TAG, "board not initialised");
    esp_err_t err = esp_io_expander_set_dir(expander, PIN_SPEAKER_EN, IO_EXPANDER_OUTPUT);
    err |= esp_io_expander_set_output_mode(expander, PIN_SPEAKER_EN, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
    err |= esp_io_expander_set_level(expander, PIN_SPEAKER_EN, on ? 1 : 0);
    return err == ESP_OK ? ESP_OK : ESP_FAIL;
}

esp_err_t tab5_board_camera_enable(bool on)
{
    ESP_RETURN_ON_FALSE(expander != NULL, ESP_ERR_INVALID_STATE, TAG, "board not initialised");
    esp_err_t err = esp_io_expander_set_dir(expander, PIN_CAM_RST, IO_EXPANDER_OUTPUT);
    err |= esp_io_expander_set_output_mode(expander, PIN_CAM_RST, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
    err |= esp_io_expander_set_level(expander, PIN_CAM_RST, on ? 1 : 0);
    if (err == ESP_OK)
        ESP_LOGI(TAG, "camera sensor %s", on ? "out of reset" : "held in reset");
    return err;
}

esp_err_t tab5_board_ext_5v(bool on)
{
    ESP_RETURN_ON_FALSE(expander != NULL, ESP_ERR_INVALID_STATE, TAG, "board not initialised");
    esp_err_t err = esp_io_expander_set_dir(expander, PIN_EXT_5V, IO_EXPANDER_OUTPUT);
    err |= esp_io_expander_set_output_mode(expander, PIN_EXT_5V, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
    err |= esp_io_expander_set_level(expander, PIN_EXT_5V, on ? 1 : 0);
    if (err == ESP_OK)
        ESP_LOGI(TAG, "M5-Bus 5 V %s", on ? "on" : "off");
    return err;
}

static esp_err_t ina226_write(uint8_t reg, uint16_t value)
{
    uint8_t data[3] = {reg, (uint8_t)(value >> 8), (uint8_t)value};
    return i2c_master_transmit(ina226, data, sizeof(data), 50);
}

static esp_err_t ina226_read(uint8_t reg, uint16_t *value)
{
    uint8_t data[2];
    esp_err_t err = i2c_master_transmit_receive(ina226, &reg, 1, data, sizeof(data), 50);
    if (err == ESP_OK)
        *value = (uint16_t)((data[0] << 8) | data[1]);
    return err;
}

/* The second expander (0x44), made once: charge, USB-C, power of the C6. */
static esp_err_t expander2_ready(void)
{
    ESP_RETURN_ON_FALSE(i2c != NULL, ESP_ERR_INVALID_STATE, TAG, "board not initialised");
    if (expander2 != NULL)
        return ESP_OK;
    return esp_io_expander_new_i2c_pi4ioe5v6408(i2c, ESP_IO_EXPANDER_I2C_PI4IOE5V6408_ADDRESS_HIGH, &expander2);
}

esp_err_t tab5_board_wifi_power(bool on)
{
    ESP_RETURN_ON_ERROR(expander2_ready(), TAG, "I/O expander 0x44");
    esp_err_t err = esp_io_expander_set_dir(expander2, PIN_WLAN_PWR, IO_EXPANDER_OUTPUT);
    err |= esp_io_expander_set_output_mode(expander2, PIN_WLAN_PWR, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
    err |= esp_io_expander_set_level(expander2, PIN_WLAN_PWR, on ? 1 : 0);
    if (err == ESP_OK)
        ESP_LOGI(TAG, "ESP32-C6 (Wi-Fi) power %s", on ? "on" : "off");
    return err;
}

int tab5_board_wifi_power_level(void)
{
    uint32_t levels = 0;
    if (expander2_ready() != ESP_OK || esp_io_expander_get_level(expander2, PIN_WLAN_PWR, &levels) != ESP_OK)
        return -1;
    return (levels & PIN_WLAN_PWR) != 0;
}

esp_err_t tab5_board_power_init(void)
{
    ESP_RETURN_ON_FALSE(i2c != NULL, ESP_ERR_INVALID_STATE, TAG, "board not initialised");
    static bool charge_set;
    if (!charge_set) {
        ESP_RETURN_ON_ERROR(expander2_ready(), TAG, "I/O expander 0x44");
        charge_set = true;
        esp_err_t err = ESP_OK;
        err |= esp_io_expander_set_pullupdown(expander2, PIN_USB_C_DET, IO_EXPANDER_PULL_DOWN);
        err |= esp_io_expander_set_dir(expander2, PIN_USB_C_DET, IO_EXPANDER_INPUT);
        /* As M5Stack's own firmware: quick charge allowed, charging on. The
         * IP2326 manages the pack itself (trickle, current, end of charge). */
        err |= esp_io_expander_set_dir(expander2, PIN_QC_EN_N, IO_EXPANDER_OUTPUT);
        err |= esp_io_expander_set_output_mode(expander2, PIN_QC_EN_N, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
        err |= esp_io_expander_set_level(expander2, PIN_QC_EN_N, 0);
        vTaskDelay(pdMS_TO_TICKS(50));
        err |= esp_io_expander_set_dir(expander2, PIN_CHG_EN, IO_EXPANDER_OUTPUT);
        err |= esp_io_expander_set_output_mode(expander2, PIN_CHG_EN, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
        err |= esp_io_expander_set_level(expander2, PIN_CHG_EN, 1);
        ESP_RETURN_ON_ERROR(err, TAG, "charge control");
        ESP_LOGI(TAG, "battery charging enabled (quick charge allowed)");
    }
    if (ina226 == NULL) {
        const i2c_device_config_t dev = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = INA226_ADDR,
            .scl_speed_hz = 400000,
        };
        ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(i2c, &dev, &ina226), TAG, "INA226");
        esp_err_t err = ina226_write(0x00, INA226_CONFIG);
        if (err != ESP_OK) {
            i2c_master_bus_rm_device(ina226);
            ina226 = NULL;
            ESP_RETURN_ON_ERROR(err, TAG, "INA226 not answering");
        }
    }
    return ESP_OK;
}

esp_err_t tab5_board_power_read(uint32_t *pack_mv, int32_t *shunt_uv, bool *usb_c)
{
    ESP_RETURN_ON_FALSE(ina226 != NULL && expander2 != NULL, ESP_ERR_INVALID_STATE, TAG, "power not initialised");
    uint16_t bus = 0, shunt = 0;
    ESP_RETURN_ON_ERROR(ina226_read(0x02, &bus), TAG, "INA226 bus voltage");
    ESP_RETURN_ON_ERROR(ina226_read(0x01, &shunt), TAG, "INA226 shunt voltage");
    uint32_t levels = 0;
    ESP_RETURN_ON_ERROR(esp_io_expander_get_level(expander2, PIN_USB_C_DET, &levels), TAG, "USB-C detect");
    if (pack_mv != NULL)
        *pack_mv = (uint32_t)bus * 125U / 100U; /* 1.25 mV per bit */
    if (shunt_uv != NULL)
        *shunt_uv = (int32_t)(int16_t)shunt * 5 / 2; /* 2.5 µV per bit, signed */
    if (usb_c != NULL)
        *usb_c = (levels & PIN_USB_C_DET) != 0;
    return ESP_OK;
}

static esp_err_t backlight_init(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t channel = {
        .gpio_num = BACKLIGHT_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = BACKLIGHT_CH,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight timer");
    return ledc_channel_config(&channel);
}

esp_err_t tab5_board_backlight(unsigned int percent)
{
    if (percent > 100)
        percent = 100;
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, BACKLIGHT_CH, 1023U * percent / 100U), TAG, "backlight");
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, BACKLIGHT_CH);
}

esp_err_t tab5_board_display(esp_lcd_panel_handle_t *panel)
{
    ESP_RETURN_ON_FALSE(panel != NULL && screen != TAB5_SCREEN_UNKNOWN, ESP_ERR_INVALID_STATE, TAG, "screen unknown");
    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight");
    if (dsi_phy_ldo == NULL) {
        const esp_ldo_channel_config_t ldo = {.chan_id = DSI_PHY_LDO_CHAN, .voltage_mv = DSI_PHY_LDO_MV};
        ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo, &dsi_phy_ldo), TAG, "DSI PHY power");
    }
    esp_lcd_dsi_bus_handle_t bus = NULL;
    const esp_lcd_dsi_bus_config_t bus_config = {
        .bus_id = 0,
        .num_data_lanes = DSI_LANES,
        .phy_clk_src = 0, /* the driver's default */
        .lane_bit_rate_mbps = screen == TAB5_SCREEN_ST7121 ? DSI_LANE_MBPS_ST7121 : DSI_LANE_MBPS,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_config, &bus), TAG, "DSI bus");
    esp_lcd_panel_io_handle_t io = NULL;
    const esp_lcd_dbi_io_config_t dbi = {.virtual_channel = 0, .lcd_cmd_bits = 8, .lcd_param_bits = 8};
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(bus, &dbi, &io), TAG, "DSI command IO");

    /* Timings of the BSP for each screen. One frame buffer: CORE5 renders in
     * parts and copies them in (DMA2D). */
    esp_lcd_dpi_panel_config_t dpi = {
        .virtual_channel = 0,
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .num_fbs = 1,
        .video_timing = {.h_size = TAB5_PANEL_WIDTH, .v_size = TAB5_PANEL_HEIGHT},
        .flags.use_dma2d = true,
    };
    if (screen == TAB5_SCREEN_ILI9881C) {
        dpi.dpi_clock_freq_mhz = 60;
        dpi.video_timing.hsync_back_porch = 140;
        dpi.video_timing.hsync_pulse_width = 40;
        dpi.video_timing.hsync_front_porch = 40;
        dpi.video_timing.vsync_back_porch = 20;
        dpi.video_timing.vsync_pulse_width = 4;
        dpi.video_timing.vsync_front_porch = 20;
    } else if (screen == TAB5_SCREEN_ST7123) {
        dpi.dpi_clock_freq_mhz = 70;
        dpi.video_timing.hsync_back_porch = 40;
        dpi.video_timing.hsync_pulse_width = 2;
        dpi.video_timing.hsync_front_porch = 40;
        dpi.video_timing.vsync_back_porch = 8;
        dpi.video_timing.vsync_pulse_width = 2;
        dpi.video_timing.vsync_front_porch = 220;
    } else {
        dpi.dpi_clock_freq_mhz = 70;
        dpi.video_timing.hsync_back_porch = 40;
        dpi.video_timing.hsync_pulse_width = 2;
        dpi.video_timing.hsync_front_porch = 40;
        dpi.video_timing.vsync_back_porch = 24;
        dpi.video_timing.vsync_pulse_width = 20;
        dpi.video_timing.vsync_front_porch = 200;
    }
    const ili9881c_vendor_config_t ili9881c = {
        .init_cmds = disp_init_data_ili9881c,
        .init_cmds_size = sizeof(disp_init_data_ili9881c) / sizeof(disp_init_data_ili9881c[0]),
        .mipi_config = {.dsi_bus = bus, .dpi_config = &dpi, .lane_num = DSI_LANES},
    };
    const st7123_vendor_config_t st7123 = {
        .init_cmds = disp_init_data_st7123,
        .init_cmds_size = sizeof(disp_init_data_st7123) / sizeof(disp_init_data_st7123[0]),
        .mipi_config = {.dsi_bus = bus, .dpi_config = &dpi},
    };
    const st7123_vendor_config_t st7121 = {
        .init_cmds = disp_init_data_st7121,
        .init_cmds_size = sizeof(disp_init_data_st7121) / sizeof(disp_init_data_st7121[0]),
        .mipi_config = {.dsi_bus = bus, .dpi_config = &dpi},
    };
    const esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = GPIO_NUM_NC,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = screen == TAB5_SCREEN_ILI9881C ? (void *)&ili9881c
                         : screen == TAB5_SCREEN_ST7123 ? (void *)&st7123
                                                        : (void *)&st7121,
    };
    if (screen == TAB5_SCREEN_ILI9881C)
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9881c(io, &dev, panel), TAG, "ILI9881C panel");
    else
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7123(io, &dev, panel), TAG, "ST712x panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(*panel), TAG, "panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(*panel), TAG, "panel init");
    esp_lcd_panel_invert_color(*panel, false);
    esp_lcd_panel_mirror(*panel, false, false);
    esp_lcd_panel_disp_on_off(*panel, true);
    /* The screen reads its frame buffer from PSRAM without pause (DW-GDMA,
     * about 140 MB/s at 70 MHz): first served on the AXI bus, so that the
     * PPA, the caches and network buffers never make it wait. An underrun
     * shows a blue screen (ESP-IDF's DPI driver). Reads only; the others
     * keep the default priority 0. */
    axi_icm_ll_set_dw_gdma_qos_arbiter_prio(0, 0, 15);
    axi_icm_ll_set_dw_gdma_qos_arbiter_prio(1, 0, 15);
    /* DMA2D (PPA) stays at the default 0, written explicitly because a
     * software reset keeps these registers. 0.6.0 raised it to 8: with the
     * screen at 15 the CPU caches came last, their reads timed out and the
     * Tab5 crashed within seconds (instruction and load access faults on
     * valid flash, ROM and PSRAM addresses). A lost PPA transfer is handled
     * by tab5_display.c (CPU rotation, PPA tried again). */
    axi_icm_ll_set_dma2d_qos_arbiter_prio(0, 0);
    ESP_LOGI(TAG, "panel %dx%d ready", TAB5_PANEL_WIDTH, TAB5_PANEL_HEIGHT);
    return ESP_OK;
}

esp_err_t tab5_board_touch(esp_lcd_touch_handle_t *touch)
{
    ESP_RETURN_ON_FALSE(touch != NULL && screen != TAB5_SCREEN_UNKNOWN, ESP_ERR_INVALID_STATE, TAG, "screen unknown");
    esp_lcd_touch_config_t config = {
        .x_max = TAB5_PANEL_WIDTH,
        .y_max = TAB5_PANEL_HEIGHT,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = TOUCH_INT_GPIO,
    };
    esp_lcd_panel_io_handle_t io = NULL;
    if (screen == TAB5_SCREEN_ILI9881C) {
        /* The GT911 needs its interrupt line held low (a pull-up to 3.3 V on
         * the first Tab5 blocks it): read by polling. */
        const gpio_config_t pin = {
            .mode = GPIO_MODE_OUTPUT,
            .intr_type = GPIO_INTR_DISABLE,
            .pull_up_en = 1,
            .pin_bit_mask = BIT64(TOUCH_INT_GPIO),
        };
        gpio_config(&pin);
        gpio_set_level(TOUCH_INT_GPIO, 0);
        config.int_gpio_num = GPIO_NUM_NC;
        esp_lcd_panel_io_i2c_config_t io_config = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
        io_config.dev_addr = ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP;
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(i2c, &io_config, &io), TAG, "GT911 IO");
        return esp_lcd_touch_new_i2c_gt911(io, &config, touch);
    }
    esp_lcd_panel_io_i2c_config_t io_config = ESP_LCD_TOUCH_IO_I2C_ST7123_CONFIG();
    /* 400 kHz as the expanders and the INA226 on this bus (the driver's
     * default is 100 kHz): the panel must be read in full (70 bytes) on
     * every poll, about 180 ms of every second at 100 kHz (0.4.3). */
    io_config.scl_speed_hz = 400000;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(i2c, &io_config, &io), TAG, "ST712x touch IO");
    return esp_lcd_touch_new_i2c_st7123(io, &config, touch);
}

esp_err_t tab5_board_sdcard(const char *mount_point)
{
    static sd_pwr_ctrl_handle_t power;
    static sdmmc_card_t *card;
    if (card != NULL)
        return ESP_OK;
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    if (power == NULL) {
        const sd_pwr_ctrl_ldo_config_t ldo = {.ldo_chan_id = SD_LDO_CHAN};
        ESP_RETURN_ON_ERROR(sd_pwr_ctrl_new_on_chip_ldo(&ldo, &power), TAG, "microSD power");
    }
    host.pwr_ctrl_handle = power;
    sdmmc_slot_config_t slot = {
        .clk = GPIO_NUM_43,
        .cmd = GPIO_NUM_44,
        .d0 = GPIO_NUM_39,
        .d1 = GPIO_NUM_40,
        .d2 = GPIO_NUM_41,
        .d3 = GPIO_NUM_42,
        .cd = SDMMC_SLOT_NO_CD,
        .wp = SDMMC_SLOT_NO_WP,
        .width = 4,
    };
    const esp_vfs_fat_sdmmc_mount_config_t mount = {
        .format_if_mount_failed = false, /* never erase someone's card */
        .max_files = 8,
        .allocation_unit_size = 16 * 1024,
    };
    esp_err_t err = esp_vfs_fat_sdmmc_mount(mount_point, &host, &slot, &mount, &card);
    if (err == ESP_OK)
        ESP_LOGI(TAG, "microSD: %s, %llu Mio", card->cid.name,
                 (unsigned long long)card->csd.capacity * card->csd.sector_size / (1024 * 1024));
    else
        ESP_LOGW(TAG, "no microSD card (%s)", esp_err_to_name(err));
    return err;
}
