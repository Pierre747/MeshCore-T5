#ifndef TAB5_DISPLAY_H
#define TAB5_DISPLAY_H
/* LVGL 10 on the Tab5: the 720 × 1280 portrait panel turned to the 1280 × 720
 * landscape CORE5 is designed for (90°, as M5Stack's own firmware does), and
 * the touch controller as a pointer. LVGL turns the touch points itself. */
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"
#include "lvgl/lvgl.h"

/* What the display and touch did since start, for the serial log. */
typedef struct {
    uint32_t frames;       /* refreshes that drew something */
    uint32_t pixels;       /* drawn, turned and copied */
    uint32_t presses;      /* finger put down */
    uint32_t touch_errors; /* failed reads of the touch controller */
    uint32_t touch_stuck;  /* reports frozen on one point, treated as released */
    uint32_t refresh_us;   /* spent in LVGL refreshes (layout, rendering, flushing) */
    uint32_t flush_us;     /* of which turning and writing to the panel */
    uint32_t layout_us;    /* of which updating layouts (before drawing) */
    uint32_t render_us;    /* of which drawing (all the areas) */
    uint32_t touch_us;     /* reading the touch controller (I2C) */
    uint32_t int_polls, int_low;              /* polls, and those with the INT line low */
    uint32_t touch_int_low, touch_int_high;   /* polls with a finger, by INT level */
    uint32_t lost;         /* transfers whose end never came (given up) */
    bool pressed;
} tab5_display_stats_t;
void tab5_display_stats(tab5_display_stats_t *out);

/* After lv_init(). NULL on failure (no memory). */
/* scale: interface scale in percent, 100 or 125 (0.9.0; anything else, or
 * no frame buffer to enlarge into: 100). */
lv_display_t *tab5_display_start(esp_lcd_panel_handle_t panel, esp_lcd_touch_handle_t touch, unsigned int scale);
#endif
