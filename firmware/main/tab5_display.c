/* LVGL 10 display and touch for the Tab5.
 *
 * Partial rendering into two bands of 36 lines (24 if internal RAM is
 * short) in internal RAM, much faster
 * to draw into than the PSRAM, if that leaves at least INTERNAL_MARGIN of
 * it (0.3.1 took internal RAM for granted and restarted in a loop; since
 * 0.3.6 LVGL's own heap is in PSRAM); otherwise two screen-sized buffers in
 * PSRAM.
 * Each area LVGL draws is turned 90° and written into the panel's frame
 * buffer by the PPA (the P4's 2D accelerator) in one hardware pass. Before
 * 0.3.5 the CPU turned it into a third buffer that DMA2D then copied: many
 * strided PSRAM accesses per pixel, the main cost of a refresh, and enough
 * PSRAM traffic for the panel to run short of data and flash cyan. If the
 * PPA is unavailable, that older path stays as a fallback:
 * each area LVGL draws is turned 90°
 * (lv_draw_rotate) into a third buffer and copied to the panel's frame
 * buffer by esp_lcd (DMA2D). The copy being asynchronous, the panel's
 * "colour transfer done" event tells LVGL the area is flushed.
 * Pattern of Espressif's esp_lvgl_port (software rotation, MIPI-DSI).
 *
 * 0.3.8 froze for good in the Options: an end-of-transfer interrupt never
 * came and LVGL spun in wait_for_flushing() (task watchdog every 5 s).
 * Since 0.3.9 LVGL waits on a semaphore (flush_wait), which also leaves the
 * CPU to other tasks during a transfer; after FLUSH_TIMEOUT_MS the transfer
 * counts as lost, it is logged with its area, and from then on the CPU turns
 * the areas straight into the frame buffer (no PPA, no DMA2D), and the
 * whole screen is drawn again. */
#include "tab5_display.h"
#include "tab5_board.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "driver/ppa.h"
#include "esp_timer.h"
#include "esp_cache.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "app/meshcore_touch.h"
#include <string.h>

static const char *TAG = "tab5-lvgl";

/* ../lv_conf.h must have loaded lv_conf_tab5.h (not the simulator's values). */
#if LV_COLOR_DEPTH != 16 || LV_USE_SDL || LV_USE_STDLIB_MALLOC != LV_STDLIB_CUSTOM
#error "LVGL is not configured for the Tab5: check ../lv_conf.h and lv_conf_tab5.h"
#endif

#define ROTATION LV_ROTATION_90
#define BUFFER_ALIGN 64 /* cache line of the PSRAM; DMA2D reads it */
/* Band height, of the 720 landscape lines. LVGL walks every object of the
 * area again for each band: on the Options list (0.6.3, a few hundred
 * objects) that walk costs more than the pixels. 36 lines (90 KB a buffer)
 * instead of 24 (60 KB): about a quarter less per scrolled frame, measured
 * on the PC build; 48 brings almost nothing more. */
#define BAND_LINES 36
#define BAND_LINES_SHORT 24
#define INTERNAL_MARGIN (160U * 1024U) /* internal RAM to leave free after the bands */
#define FLUSH_TIMEOUT_MS 100           /* a band takes a few ms: 100 ms means lost */
#define PPA_RETRY_MS 15000             /* after a loss, the PPA is tried again this much later */
#define PPA_RETRIES 3                  /* ... this many times, then the CPU keeps turning */
#define STUCK_TOUCH_MS 1500            /* bit-identical touch reports: a stuck controller */

typedef struct {
    esp_lcd_panel_handle_t panel;
    esp_lcd_touch_handle_t touch;
    bool short_touch;        /* ST7121/ST7123: our short read (st712x_poll) */
    uint8_t *turned; /* fallback: the area turned to the panel's orientation */
    ppa_client_handle_t ppa; /* NULL: CPU rotation and DMA2D copy */
    void *fb;                /* the panel's frame buffer, which the PPA writes */
    lv_display_t *display;   /* for the PPA's end-of-transfer interrupt */
    int64_t ppa_start;       /* when the pending PPA transfer was started */
    size_t fb_size;
    int64_t refr_start;
    size_t buffer_size;      /* of each LVGL buffer, for the fallback buffer */
    SemaphoreHandle_t done;  /* given when the pending transfer is out */
    volatile bool pending;   /* a PPA or DMA2D transfer is out */
    bool direct;             /* after a lost transfer: the CPU writes the frame buffer */
    ppa_client_handle_t ppa_saved; /* the PPA, while the CPU stands in for it */
    int64_t lost_at;         /* when the last transfer was lost */
    unsigned int retries;    /* PPA tried again after a loss (at most PPA_RETRIES) */
    lv_area_t last;          /* panel area of the pending transfer, for the log */
    /* Interface scale (0.9.0): LVGL draws 100/scale of the panel (1024 x
     * 576 at 125 %) and the PPA enlarges each area as it turns it. Areas
     * are kept on a grid of align pixels so their enlarged edges fall on
     * whole panel pixels (4 at 125 %: 4 -> 5): no seam between them. */
    unsigned int scale, align;
} glue_t;

static glue_t glue;
static tab5_display_stats_t stats;

void tab5_display_stats(tab5_display_stats_t *out)
{
    if (out != NULL)
        *out = stats;
}

/* End of a transfer (interrupt): LVGL may reuse the buffer. A transfer
 * already given up as lost (flush_wait) is ignored. */
static bool transfer_done(void)
{
    if (!glue.pending)
        return false;
    glue.pending = false;
    lv_display_flush_ready(glue.display);
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(glue.done, &woken);
    return woken == pdTRUE;
}

static bool copied(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *data, void *user)
{
    (void)panel;
    (void)data;
    (void)user;
    return transfer_done();
}

/* The area (logical, w x h, rows of stride bytes) turned 90° counter-
 * clockwise into the frame buffer at the rotated area a: LVGL's
 * LV_ROTATION_90 sends the logical pixel (x, y) to the panel's
 * (y, 1279 - x), so the block's top row becomes its left column. */
static bool ppa_turn(const uint8_t *pixels, int32_t w, int32_t h, uint32_t stride, const lv_area_t *a)
{
    ppa_srm_oper_config_t op = {
        .in = {.buffer = pixels,
               .pic_w = stride / 2,
               .pic_h = (uint32_t)h,
               .block_w = (uint32_t)w,
               .block_h = (uint32_t)h,
               .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .out = {.buffer = glue.fb,
                .buffer_size = glue.fb_size,
                .pic_w = TAB5_PANEL_WIDTH,
                .pic_h = TAB5_PANEL_HEIGHT,
                .block_offset_x = (uint32_t)a->x1 * glue.scale / 100U,
                .block_offset_y = (uint32_t)a->y1 * glue.scale / 100U,
                .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_90,
        .scale_x = (float)glue.scale / 100.0f, /* 1.25: a multiple of the PPA's 1/16 */
        .scale_y = (float)glue.scale / 100.0f,
        /* Asynchronous: LVGL draws the next band into its other buffer while
         * the PPA turns this one; ppa_done() tells LVGL the area is out. The
         * PPA writes the input's cache back before it starts. */
        .mode = PPA_TRANS_MODE_NON_BLOCKING,
    };
    glue.ppa_start = esp_timer_get_time();
    glue.pending = true;
    esp_err_t err = ppa_do_scale_rotate_mirror(glue.ppa, &op);
    if (err == ESP_OK)
        return true;
    glue.pending = false;
    ESP_LOGW(TAG, "PPA rotation failed (%s): back to the CPU", esp_err_to_name(err));
    glue.ppa = NULL; /* the client stays registered: harmless */
    return false;
}

/* Time LVGL spends on each refresh (layout, rendering, flushing). */
static void refresh_event(lv_event_t *e)
{
    static uint32_t pixels_at_start;
    static int64_t render_start;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_REFR_START) {
        glue.refr_start = esp_timer_get_time();
        pixels_at_start = stats.pixels;
    } else if (code == LV_EVENT_RENDER_START) { /* layouts done, drawing begins */
        render_start = esp_timer_get_time();
        if (glue.refr_start != 0)
            stats.layout_us += (uint32_t)(render_start - glue.refr_start);
    } else if (code == LV_EVENT_RENDER_READY) {
        if (render_start != 0)
            stats.render_us += (uint32_t)(esp_timer_get_time() - render_start);
        render_start = 0;
    } else if (glue.refr_start != 0) {
        stats.refresh_us += (uint32_t)(esp_timer_get_time() - glue.refr_start);
        glue.refr_start = 0;
        if (stats.pixels != pixels_at_start) /* a refresh that drew something */
            ++stats.frames;
    }
}

/* PPA transfer finished (interrupt): the buffer is free again. */
static bool ppa_done(ppa_client_handle_t client, ppa_event_data_t *event, void *user_data)
{
    (void)client;
    (void)event;
    (void)user_data;
    if (glue.pending)
        stats.flush_us += (uint32_t)(esp_timer_get_time() - glue.ppa_start);
    return transfer_done();
}

/* The area (logical, w x h, rows of stride bytes) turned by the CPU straight
 * into the frame buffer at the panel area a, then written back from the
 * cache: no PPA, no DMA2D, nothing to wait for. */
static void cpu_turn(const uint8_t *pixels, int32_t w, int32_t h, uint32_t stride, const lv_area_t *a,
                     lv_color_format_t cf)
{
    const uint32_t fb_stride = TAB5_PANEL_WIDTH * 2;
    if (glue.scale == 100U) {
        uint8_t *dest = (uint8_t *)glue.fb + (size_t)a->y1 * fb_stride + (size_t)a->x1 * 2;
        lv_draw_rotate(pixels, dest, w, h, (int32_t)stride, (int32_t)fb_stride, ROTATION, cf);
        uint8_t *first = (uint8_t *)glue.fb + (size_t)a->y1 * fb_stride;
        size_t len = (size_t)lv_area_get_height(a) * fb_stride;
        esp_cache_msync(first, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
        return;
    }
    /* Enlarged: turned into the spare buffer, then each panel pixel takes
     * its nearest source pixel (slow, only while the PPA stands aside). */
    if (glue.turned == NULL)
        glue.turned = heap_caps_aligned_calloc(BUFFER_ALIGN, 1, glue.buffer_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (glue.turned == NULL)
        return;
    int32_t tw = lv_area_get_width(a), th = lv_area_get_height(a); /* turned: h x w */
    uint32_t t_stride = lv_draw_buf_width_to_stride((uint32_t)tw, cf);
    lv_draw_rotate(pixels, glue.turned, w, h, (int32_t)stride, (int32_t)t_stride, ROTATION, cf);
    int32_t x0 = a->x1 * (int32_t)glue.scale / 100, x1 = (a->x2 + 1) * (int32_t)glue.scale / 100;
    int32_t y0 = a->y1 * (int32_t)glue.scale / 100, y1 = (a->y2 + 1) * (int32_t)glue.scale / 100;
    for (int32_t y = y0; y < y1 && y < TAB5_PANEL_HEIGHT; ++y) {
        int32_t sy = LV_CLAMP(0, y * 100 / (int32_t)glue.scale - a->y1, th - 1);
        const uint16_t *src = (const uint16_t *)(glue.turned + (size_t)sy * t_stride);
        uint16_t *dst = (uint16_t *)((uint8_t *)glue.fb + (size_t)y * fb_stride);
        for (int32_t x = x0; x < x1 && x < TAB5_PANEL_WIDTH; ++x)
            dst[x] = src[LV_CLAMP(0, x * 100 / (int32_t)glue.scale - a->x1, tw - 1)];
    }
    uint8_t *first = (uint8_t *)glue.fb + (size_t)y0 * fb_stride;
    esp_cache_msync(first, (size_t)(y1 - y0) * fb_stride, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

/* LVGL areas on the alignment grid (see glue_t.align). */
static void round_area(lv_event_t *e)
{
    lv_area_t *a = lv_event_get_param(e);
    if (a == NULL || glue.align <= 1U)
        return;
    int32_t k = (int32_t)glue.align;
    a->x1 -= a->x1 % k;
    a->y1 -= a->y1 % k;
    a->x2 += k - 1 - a->x2 % k;
    a->y2 += k - 1 - a->y2 % k;
}

static void redraw_all(void *user)
{
    lv_obj_invalidate(lv_display_get_screen_active((lv_display_t *)user));
}

/* A PPA rotation client writing into the frame buffer; a shorter burst than
 * its maximum leaves PSRAM bandwidth to the panel. */
static esp_err_t ppa_open(ppa_client_handle_t *out)
{
    const ppa_client_config_t config = {.oper_type = PPA_OPERATION_SRM,
                                        .max_pending_trans_num = 1,
                                        .data_burst_length = PPA_DATA_BURST_LENGTH_64};
    const ppa_event_callbacks_t events = {.on_trans_done = ppa_done};
    ppa_client_handle_t c = NULL;
    esp_err_t err = ppa_register_client(&config, &c);
    if (err == ESP_OK && (err = ppa_client_register_event_callbacks(c, &events)) != ESP_OK)
        ppa_unregister_client(c);
    *out = err == ESP_OK ? c : NULL;
    return err;
}

/* LVGL waits here, instead of spinning, for the pending transfer. */
static void flush_wait(lv_display_t *display)
{
    if (xSemaphoreTake(glue.done, pdMS_TO_TICKS(FLUSH_TIMEOUT_MS)) == pdTRUE)
        return;
    if (!glue.pending) /* it ended just now */
        return;
    glue.pending = false;
    ++stats.lost;
    ESP_LOGE(TAG, "transfer lost: no end after %d ms (%s, panel area %d,%d %dx%d); the CPU turns the areas for now",
             FLUSH_TIMEOUT_MS, glue.ppa != NULL ? "PPA" : "DMA2D copy", (int)glue.last.x1, (int)glue.last.y1,
             (int)lv_area_get_width(&glue.last), (int)lv_area_get_height(&glue.last));
    if (glue.ppa != NULL)
        glue.ppa_saved = glue.ppa;
    glue.ppa = NULL;
    glue.lost_at = esp_timer_get_time();
    if (glue.fb != NULL)
        glue.direct = true;
    /* The lost area may be missing: draw everything again, after this refresh
     * (invalidating during one is not allowed). */
    lv_async_call(redraw_all, display);
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    int64_t t0 = esp_timer_get_time();
    lv_area_t a = *area;
    int32_t w = lv_area_get_width(&a), h = lv_area_get_height(&a);
    lv_color_format_t cf = lv_display_get_color_format(display);
    uint32_t w_stride = lv_draw_buf_width_to_stride((uint32_t)w, cf);
    uint32_t h_stride = lv_draw_buf_width_to_stride((uint32_t)h, cf);
    lv_display_rotate_area(display, &a);
    stats.pixels += (uint32_t)(w * h);
    glue.last = a;
    xSemaphoreTake(glue.done, 0); /* no stale "done" from an earlier transfer */
    /* 0.5.3: one lost PPA transfer left the CPU turning for good (up to
     * 450 ms a frame). The PPA gets another chance a little later. */
    if (glue.direct && glue.ppa_saved != NULL && glue.retries < PPA_RETRIES &&
        t0 - glue.lost_at > (int64_t)PPA_RETRY_MS * 1000) {
        ++glue.retries;
        /* The lost transfer still counts as pending in the old client (0.6.1:
         * "exceed maximum pending transactions"): it is released if it has
         * ended since, else left aside and a new client is opened. If the
         * PPA itself stays stuck, the next transfer is lost too and the CPU
         * takes over again (PPA_RETRIES times at most). */
        if (ppa_unregister_client(glue.ppa_saved) == ESP_OK)
            ESP_LOGI(TAG, "lost PPA transfer ended since; client released");
        glue.ppa_saved = NULL;
        esp_err_t err = ppa_open(&glue.ppa);
        glue.direct = err != ESP_OK;
        ESP_LOGW(TAG, "PPA tried again (%u/%d) after a lost transfer, new client: %s", glue.retries, PPA_RETRIES,
                 esp_err_to_name(err));
    }
    if (glue.direct) {
        cpu_turn(pixels, w, h, w_stride, &a, cf);
        stats.flush_us += (uint32_t)(esp_timer_get_time() - t0);
        lv_display_flush_ready(display);
        return;
    }
    if (glue.ppa != NULL && ppa_turn(pixels, w, h, w_stride, &a))
        return; /* ppa_done() calls lv_display_flush_ready() */
    if (glue.scale != 100U) { /* enlarged without the PPA: the CPU, straight into the frame buffer */
        cpu_turn(pixels, w, h, w_stride, &a, cf);
        stats.flush_us += (uint32_t)(esp_timer_get_time() - t0);
        lv_display_flush_ready(display);
        return;
    }
    if (glue.turned == NULL) /* CPU fallback: its buffer, on first need */
        glue.turned = heap_caps_aligned_calloc(BUFFER_ALIGN, 1, glue.buffer_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (glue.turned == NULL) { /* no memory: drop the area rather than stall */
        lv_display_flush_ready(display);
        return;
    }
    lv_draw_rotate(pixels, glue.turned, w, h, (int32_t)w_stride, (int32_t)h_stride, ROTATION, cf);
    stats.flush_us += (uint32_t)(esp_timer_get_time() - t0);
    glue.pending = true;
    esp_err_t err = esp_lcd_panel_draw_bitmap(glue.panel, a.x1, a.y1, a.x2 + 1, a.y2 + 1, glue.turned);
    if (err != ESP_OK) { /* no transfer: no event coming either */
        glue.pending = false;
        ESP_LOGW(TAG, "draw_bitmap: %s", esp_err_to_name(err));
        lv_display_flush_ready(display);
    }
}

/* Touch: a task of its own reads the panel every TOUCH_POLL_MS and queues
 * every press and release (src/app/meshcore_touch.c); LVGL takes them all,
 * in order. Until 0.6.4 LVGL read the panel itself, once per frame: about
 * 22 reads a second, fewer during long frames, and a quick tap between two
 * reads was a lost key ("des ratés, comme des misclics"). */
#define TOUCH_POLL_MS 10
#define TOUCH_IDLE_READ 10 /* INT high and no finger: read the panel anyway every 10th poll */
static meshcore_touch_tracker_t touch_tracker;
static meshcore_touch_queue_t touch_queue;
static portMUX_TYPE touch_lock = portMUX_INITIALIZER_UNLOCKED;

/* ST7121/ST7123 touch. Layout of esp_lcd_touch_st7123.c: status 0x0010
 * (bit 3: reports present), then 10 reports of 7 bytes from 0x0014 (bit 7
 * of the first byte: valid; x 14 bits, y 16 bits, area).
 *
 * The driver reads the 10 reports on every poll, even when the status says
 * there are none: 200 to 220 ms of every second at 100 kHz in 0.4.1. CORE5
 * reads the status byte first and the reports only when there are some.
 * 0.4.2 read the first report only and saw no finger at all: the panel puts
 * a new contact in another slot. And a slot can stay "valid" with the same
 * bytes after the finger left (0.3.9: a finger held on "Accueil" for 75 s):
 * a slot unchanged for STUCK_TOUCH_MS is stale, and the tracker never
 * follows it (meshcore_touch_tracker_pick: the newest finger wins). */
static esp_err_t st712x_poll(meshcore_touch_slot_t slots[MESHCORE_TOUCH_SLOTS])
{
    static uint8_t last[MESHCORE_TOUCH_SLOTS][5];
    static int64_t since[MESHCORE_TOUCH_SLOTS];
    static bool stale[MESHCORE_TOUCH_SLOTS];
    uint8_t status = 0, reports[MESHCORE_TOUCH_SLOTS][7];
    memset(slots, 0, sizeof(meshcore_touch_slot_t) * MESHCORE_TOUCH_SLOTS);
    esp_err_t err = esp_lcd_panel_io_rx_param(glue.touch->io, 0x0010, &status, 1);
    if (err != ESP_OK)
        return err;
    if ((status & 0x08) == 0) {
        memset(reports, 0, sizeof(reports)); /* no report: every slot empty */
    } else {
        err = esp_lcd_panel_io_rx_param(glue.touch->io, 0x0014, reports, sizeof(reports));
        if (err != ESP_OK)
            return err;
    }
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < MESHCORE_TOUCH_SLOTS; ++i) {
        const uint8_t *r = reports[i];
        if ((r[0] & 0x80) == 0) {
            stale[i] = false;
            last[i][4] = 0xFF; /* the next valid report starts a new run */
            continue;
        }
        if (memcmp(last[i], r, 5) != 0) {
            memcpy(last[i], r, 5);
            since[i] = now;
            stale[i] = false;
        } else if (!stale[i] && now - since[i] > (int64_t)STUCK_TOUCH_MS * 1000) {
            stale[i] = true;
            ++stats.touch_stuck;
            ESP_LOGW(TAG, "touch: slot %d unchanged for %d ms: skipped until it changes", i, STUCK_TOUCH_MS);
        }
        uint16_t x = (uint16_t)(((r[0] & 0x3F) << 8) | r[1]), y = (uint16_t)((r[2] << 8) | r[3]);
        if (x >= TAB5_PANEL_WIDTH || y >= TAB5_PANEL_HEIGHT)
            continue;
        slots[i] = (meshcore_touch_slot_t){.x = x, .y = y, .valid = true, .stale = stale[i]};
    }
    return ESP_OK;
}

/* GT911 (ILI9881C screens): one point through esp_lcd_touch. 0.3.9 on
 * Pierre's Tab5: the controller kept reporting the same point (no new press
 * for 75 s); a real finger never gives bit-identical reports for long, so a
 * report unchanged for STUCK_TOUCH_MS counts as a release until it changes. */
static esp_err_t gt911_poll(int *slot, uint16_t *x, uint16_t *y)
{
    static esp_lcd_touch_point_data_t last;
    static int64_t same_since;
    static bool stuck;
    esp_lcd_touch_point_data_t point = {0};
    uint8_t count = 0;
    *slot = -1;
    esp_err_t err = esp_lcd_touch_read_data(glue.touch);
    if (err != ESP_OK)
        return err;
    bool touched = esp_lcd_touch_get_data(glue.touch, &point, &count, 1) == ESP_OK && count > 0;
    if (!touched) {
        stuck = false;
        last.strength = 0xFFFF; /* the next report starts a new run */
        return ESP_OK;
    }
    int64_t now = esp_timer_get_time();
    if (point.x != last.x || point.y != last.y || point.strength != last.strength) {
        last = point;
        same_since = now;
        stuck = false;
    } else if (!stuck && now - same_since > (int64_t)STUCK_TOUCH_MS * 1000) {
        stuck = true;
        ++stats.touch_stuck;
        ESP_LOGW(TAG, "touch: same report for %d ms at panel %u,%u (strength %u): treated as released",
                 STUCK_TOUCH_MS, (unsigned)point.x, (unsigned)point.y, (unsigned)point.strength);
    }
    if (!stuck) {
        *slot = 0;
        *x = point.x;
        *y = point.y;
    }
    return ESP_OK;
}

static void touch_poll(void)
{
    static bool down;
    static unsigned int idle_polls;
    int slot = -1;
    uint16_t x = 0, y = 0;
    esp_err_t err;
    if (glue.short_touch) {
        /* The INT line is low while a finger is there (0.6.4: 99 % of the
         * polls with a finger): no I2C read while it is high and nothing is
         * down, except every TOUCH_IDLE_READ polls in case it is not wired
         * the same on every panel. */
        int level = tab5_board_touch_int_level();
        ++stats.int_polls;
        stats.int_low += level == 0;
        if (level != 0 && !down && ++idle_polls < TOUCH_IDLE_READ)
            return;
        idle_polls = 0;
        meshcore_touch_slot_t slots[MESHCORE_TOUCH_SLOTS];
        err = st712x_poll(slots);
        if (err == ESP_OK) {
            slot = meshcore_touch_tracker_pick(&touch_tracker, slots);
            if (slot >= 0) {
                x = slots[slot].x;
                y = slots[slot].y;
                if (level == 0)
                    ++stats.touch_int_low;
                else
                    ++stats.touch_int_high;
            }
        }
    } else {
        err = gt911_poll(&slot, &x, &y);
    }
    if (err != ESP_OK) {
        if (stats.touch_errors++ == 0)
            ESP_LOGW(TAG, "touch: read failed (%s)", esp_err_to_name(err));
        return; /* nothing known: the state stays as it was */
    }
    if (slot >= 0 && !down && stats.presses++ < 5) /* the first ones: is the finger where it should be? */
        ESP_LOGI(TAG, "touch: finger at panel %u,%u (slot %d)", (unsigned)x, (unsigned)y, slot);
    down = slot >= 0;
    stats.pressed = down;
    portENTER_CRITICAL(&touch_lock);
    meshcore_touch_queue_report(&touch_queue, slot, x, y);
    portEXIT_CRITICAL(&touch_lock);
}

static void touch_task(void *arg)
{
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        int64_t t0 = esp_timer_get_time();
        touch_poll();
        stats.touch_us += (uint32_t)(esp_timer_get_time() - t0);
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(TOUCH_POLL_MS));
    }
}

/* LVGL: the next queued event (panel coordinates: LVGL applies the
 * rotation), and the following ones in the same read. */
static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    meshcore_touch_event_t event;
    portENTER_CRITICAL(&touch_lock);
    bool more = meshcore_touch_queue_next(&touch_queue, &event);
    portEXIT_CRITICAL(&touch_lock);
    /* Panel pixels to the (smaller) drawn screen when enlarged. */
    data->point.x = (int32_t)event.x * 100 / (int32_t)glue.scale;
    data->point.y = (int32_t)event.y * 100 / (int32_t)glue.scale;
    data->state = event.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = more;
}

static void *buffer(size_t size, bool internal)
{
    if (internal)
        return heap_caps_aligned_calloc(BUFFER_ALIGN, 1, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    void *p = heap_caps_aligned_calloc(BUFFER_ALIGN, 1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (p == NULL)
        p = heap_caps_aligned_calloc(BUFFER_ALIGN, 1, size, MALLOC_CAP_SPIRAM);
    return p;
}

/* Three buffers of size bytes, all in the same memory; false if one fails. */
static bool buffers(size_t size, bool internal, void **a, void **b)
{
    *a = buffer(size, internal);
    *b = buffer(size, internal);
    if (*a != NULL && *b != NULL)
        return true;
    heap_caps_free(*a);
    heap_caps_free(*b);
    *a = *b = NULL;
    return false;
}

lv_display_t *tab5_display_start(esp_lcd_panel_handle_t panel, esp_lcd_touch_handle_t touch, unsigned int scale)
{
    /* Enlarged only through the frame buffer (the PPA, or the CPU after a
     * lost transfer): without it, 100 %. */
    void *fb_probe = NULL;
    if (scale != 125U || esp_lcd_dpi_panel_get_frame_buffer(panel, 1, &fb_probe) != ESP_OK || fb_probe == NULL) {
        if (scale != 100U)
            ESP_LOGW(TAG, "interface scale %u %%: not possible here, 100 %%", scale);
        scale = 100U;
    }
    glue.scale = scale;
    glue.align = scale == 125U ? 4U : 1U;
    /* RGB565; the landscape lines are the panel's height. */
    static const int heights[] = {BAND_LINES, BAND_LINES_SHORT};
    int lines = 0;
    size_t bytes = 0;
    bool internal = false;
    void *a = NULL, *b = NULL;
    for (size_t i = 0; i < sizeof(heights) / sizeof(heights[0]) && !internal; ++i) {
        lines = heights[i];
        bytes = (size_t)TAB5_PANEL_HEIGHT * (size_t)lines * 2;
        internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= 2 * bytes + INTERNAL_MARGIN &&
                   buffers(bytes, true, &a, &b);
    }
    if (!internal) {
        internal = false;
        bytes = (size_t)TAB5_PANEL_WIDTH * TAB5_PANEL_HEIGHT * 2;
        if (!buffers(bytes, false, &a, &b)) {
            ESP_LOGE(TAG, "no memory for the display buffers");
            return NULL;
        }
    }
    glue.panel = panel;
    glue.touch = touch;
    glue.short_touch = touch != NULL && tab5_board_screen() != TAB5_SCREEN_ILI9881C;
    glue.buffer_size = bytes;
    glue.done = xSemaphoreCreateBinary();
    if (glue.done == NULL) {
        ESP_LOGE(TAG, "no memory for the display semaphore");
        heap_caps_free(a);
        heap_caps_free(b);
        return NULL;
    }
    lv_display_t *display = lv_display_create(TAB5_PANEL_WIDTH * 100 / (int32_t)scale,
                                              TAB5_PANEL_HEIGHT * 100 / (int32_t)scale);
    if (display == NULL) {
        ESP_LOGE(TAG, "no memory for the display");
        heap_caps_free(a);
        heap_caps_free(b);
        return NULL;
    }
    glue.display = display;
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, a, b, (uint32_t)bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_flush_wait_cb(display, flush_wait);
    lv_display_set_rotation(display, ROTATION);
    if (glue.align > 1U)
        lv_display_add_event_cb(display, round_area, LV_EVENT_INVALIDATE_AREA, NULL);
    lv_display_add_event_cb(display, refresh_event, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(display, refresh_event, LV_EVENT_REFR_READY, NULL);
    lv_display_add_event_cb(display, refresh_event, LV_EVENT_RENDER_START, NULL);
    lv_display_add_event_cb(display, refresh_event, LV_EVENT_RENDER_READY, NULL);

    /* The PPA writes the turned areas straight into the frame buffer. */
    glue.fb_size = (size_t)TAB5_PANEL_WIDTH * TAB5_PANEL_HEIGHT * 2;
    /* The PPA checks the frame buffer's alignment itself (cache line); in
     * 0.3.5 a stricter check of ours (128 bytes) refused it. */
    esp_err_t ppa_err = esp_lcd_dpi_panel_get_frame_buffer(panel, 1, &glue.fb);
    if (ppa_err == ESP_OK && glue.fb == NULL)
        ppa_err = ESP_ERR_INVALID_STATE;
    if (ppa_err == ESP_OK)
        ppa_err = ppa_open(&glue.ppa);
    if (ppa_err != ESP_OK) {
        glue.ppa = NULL;
        ESP_LOGW(TAG, "PPA unavailable (%s): rotation by the CPU (slower)", esp_err_to_name(ppa_err));
    }

    const esp_lcd_dpi_panel_event_callbacks_t events = {.on_color_trans_done = copied};
    if (esp_lcd_dpi_panel_register_event_callbacks(panel, &events, display) != ESP_OK)
        ESP_LOGW(TAG, "no transfer event: flushes may stall");
    if (touch != NULL) {
        lv_indev_t *indev = lv_indev_create();
        if (indev != NULL) {
            lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
            lv_indev_set_read_cb(indev, touch_read);
            lv_indev_set_display(indev, display);
            /* The queue costs nothing to read: every 10 ms instead of 33. */
            lv_timer_set_period(lv_indev_get_read_timer(indev), TOUCH_POLL_MS);
            meshcore_touch_tracker_init(&touch_tracker);
            meshcore_touch_queue_init(&touch_queue);
            /* Core 1, above the camera (3): a read takes a few ms of I2C at most. */
            if (xTaskCreatePinnedToCore(touch_task, "touch", 4096, NULL, 5, NULL, 1) != pdPASS)
                ESP_LOGE(TAG, "touch: no memory for the polling task: no touch input");
        }
    }
    ESP_LOGI(TAG, "internal RAM left: %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    ESP_LOGI(TAG, "rotation: %s (frame buffer at %p)",
             glue.ppa != NULL ? "PPA, straight into the frame buffer" : "CPU, then DMA2D copy", glue.fb);
    if (scale != 100U)
        ESP_LOGI(TAG, "interface scale %u %%: LVGL draws %dx%d, the PPA enlarges it to the panel", scale,
                 (int)lv_display_get_horizontal_resolution(display), (int)lv_display_get_vertical_resolution(display));
    if (internal)
        ESP_LOGI(TAG, "LVGL %dx%d (turned 90°), buffers in internal RAM: two bands of %d lines, %u KB each",
                 (int)lv_display_get_horizontal_resolution(display), (int)lv_display_get_vertical_resolution(display),
                 lines, (unsigned)(bytes / 1024));
    else
        ESP_LOGI(TAG, "LVGL %dx%d (turned 90°), whole-screen buffers in PSRAM (internal RAM short)",
                 (int)lv_display_get_horizontal_resolution(display), (int)lv_display_get_vertical_resolution(display));
    return display;
}
