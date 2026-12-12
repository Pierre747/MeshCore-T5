#include "meshcore_statusbar.h"
#include "meshcore_typography.h"
#include "meshcore_options_icons.h"
#include <stdio.h>

#define LIT 0xD9B8FFU
#define DIM 0x4A3D5EU
#define TEXT 0xEEE5FFU
#define SECONDARY 0xB4A7C8U
#define LOW 0xFF7A8AU

static bool clock_24h = true;

void meshcore_statusbar_set_24h(bool twenty_four) { clock_24h = twenty_four; }

void meshcore_statusbar_clock_text(const meshcore_device_status_t *d, char out[MESHCORE_STATUSBAR_CLOCK_SIZE])
{
    if (d != NULL && d->has_clock && d->hour < 24 && d->minute < 60 && clock_24h)
        snprintf(out, MESHCORE_STATUSBAR_CLOCK_SIZE, "%02u:%02u", (unsigned int)d->hour, (unsigned int)d->minute);
    else if (d != NULL && d->has_clock && d->hour < 24 && d->minute < 60)
        snprintf(out, MESHCORE_STATUSBAR_CLOCK_SIZE, "%u:%02u %s", (unsigned int)(d->hour % 12U == 0 ? 12U : d->hour % 12U),
                 (unsigned int)d->minute, d->hour < 12 ? "AM" : "PM");
    else
        snprintf(out, MESHCORE_STATUSBAR_CLOCK_SIZE, "--:--");
}

void meshcore_statusbar_battery_text(const meshcore_device_status_t *d, char out[MESHCORE_STATUSBAR_BATTERY_SIZE])
{
    if (d != NULL && d->has_battery && d->battery_percent <= 100)
        snprintf(out, MESHCORE_STATUSBAR_BATTERY_SIZE, "%u %%", (unsigned int)d->battery_percent);
    else
        snprintf(out, MESHCORE_STATUSBAR_BATTERY_SIZE, "—");
}

unsigned int meshcore_statusbar_wifi_bars(const meshcore_device_status_t *d)
{
    if (d == NULL || d->wifi != MESHCORE_WIFI_CONNECTED || !d->has_wifi_rssi)
        return 0;
    return d->wifi_rssi_dbm >= -60 ? 3U : d->wifi_rssi_dbm >= -70 ? 2U : 1U;
}

bool meshcore_statusbar_battery_low(const meshcore_device_status_t *d)
{
    return d != NULL && d->has_battery && !d->charging && d->battery_percent <= 15;
}

static int32_t text_width(const char *text, const lv_font_t *font, int32_t spacing)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font, spacing, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

static void text(lv_layer_t *layer, const char *value, int32_t x, int32_t cy, const lv_font_t *font,
                 uint32_t color, int32_t spacing)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = font;
    d.text = value;
    d.color = lv_color_hex(color);
    d.letter_space = spacing;
    /* value is a stack buffer: LVGL must copy it (text_local). The Tab5
     * draws later, in its draw threads, after this frame is gone: before
     * 0.4.2 the clock lost its last digit and the battery its "%". */
    d.text_local = 1;
    int32_t w = text_width(value, font, spacing);
    int32_t top = cy - font->line_height / 2;
    lv_area_t a = {x, top, x + w, top + font->line_height};
    lv_draw_label(layer, &d, &a);
}

static void line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t color, int32_t width)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.width = width;
    d.round_start = 1;
    d.round_end = 1;
    d.p1.x = x1;
    d.p1.y = y1;
    d.p2.x = x2;
    d.p2.y = y2;
    lv_draw_line(layer, &d);
}

static void rect(lv_layer_t *layer, const lv_area_t *a, uint32_t fill, lv_opa_t fill_opa, uint32_t border,
                 int32_t border_width, int32_t radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(fill);
    d.bg_opa = fill_opa;
    d.border_color = lv_color_hex(border);
    d.border_width = border_width;
    d.border_opa = border_width > 0 ? LV_OPA_COVER : LV_OPA_TRANSP;
    d.radius = radius;
    lv_draw_rect(layer, &d, a);
}

/* Fan of three arcs over a dot, centre at the dot. */
static void wifi(lv_layer_t *layer, int32_t cx, int32_t cy, const meshcore_device_status_t *d, int32_t scale)
{
    unsigned int bars = meshcore_statusbar_wifi_bars(d);
    bool connected = d != NULL && d->wifi == MESHCORE_WIFI_CONNECTED;
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.center = (lv_point_t){cx, cy};
    arc.start_angle = 225;
    arc.end_angle = 315;
    arc.width = scale > 1 ? 3 : 2;
    arc.rounded = 1;
    for (unsigned int i = 1; i <= 3; ++i) {
        arc.radius = (uint16_t)(i * (scale > 1 ? 7U : 4U));
        arc.color = lv_color_hex(i <= bars ? LIT : DIM);
        lv_draw_arc(layer, &arc);
    }
    int32_t r = scale > 1 ? 3 : 2;
    lv_area_t dot = {cx - r, cy - r, cx + r, cy + r};
    rect(layer, &dot, connected || (d != NULL && d->wifi == MESHCORE_WIFI_CONNECTING) ? LIT : DIM, LV_OPA_COVER,
         0, 0, LV_RADIUS_CIRCLE);
    if (d != NULL && (d->wifi == MESHCORE_WIFI_OFF || d->wifi == MESHCORE_WIFI_DISCONNECTED)) {
        int32_t s = scale > 1 ? 12 : 7;
        line(layer, cx - s, cy - 2 * s + 2, cx + s, cy + 2, SECONDARY, 2); /* crossed out */
    }
}

bool meshcore_statusbar_cable(const meshcore_device_status_t *d)
{
    return d != NULL && (d->external_power || (d->has_battery && d->charging));
}

static void triangle(lv_layer_t *layer, lv_point_t a, lv_point_t b, lv_point_t c, uint32_t color)
{
    lv_draw_triangle_dsc_t t;
    lv_draw_triangle_dsc_init(&t);
    t.p[0].x = a.x;
    t.p[0].y = a.y;
    t.p[1].x = b.x;
    t.p[1].y = b.y;
    t.p[2].x = c.x;
    t.p[2].y = c.y;
    t.color = lv_color_hex(color);
    t.opa = LV_OPA_COVER;
    lv_draw_triangle(layer, &t);
}

/* Filled lightning bolt centred on (cx, cy), h pixels tall, drawn as two
 * overlapping triangles. grow > 0 draws a larger copy for the outline. */
static void bolt(lv_layer_t *layer, int32_t cx, int32_t cy, int32_t h, int32_t grow, uint32_t color)
{
    int32_t u = h / 2, g = grow;
    triangle(layer, (lv_point_t){cx + u * 2 / 5 + g, cy - u - g}, (lv_point_t){cx - u * 3 / 5 - g, cy + u / 6 + g},
             (lv_point_t){cx + u / 6 + g, cy + u / 6 + g}, color);
    triangle(layer, (lv_point_t){cx - u / 6 - g, cy - u / 6 - g}, (lv_point_t){cx + u * 3 / 5 + g, cy - u / 6 - g},
             (lv_point_t){cx - u * 2 / 5 - g, cy + u + g}, color);
}

static void battery(lv_layer_t *layer, int32_t x2, int32_t cy, const meshcore_device_status_t *d, int32_t scale)
{
    int32_t w = scale > 1 ? 40 : 18, h = scale > 1 ? 20 : 9;
    bool known = d != NULL && d->has_battery && d->battery_percent <= 100;
    uint32_t frame = known ? SECONDARY : DIM;
    lv_area_t body = {x2 - w - 3, cy - h / 2, x2 - 4, cy + h / 2};
    rect(layer, &body, 0, LV_OPA_TRANSP, frame, scale > 1 ? 2 : 1, 3);
    lv_area_t nub = {x2 - 3, cy - h / 4, x2 - 1, cy + h / 4};
    rect(layer, &nub, frame, LV_OPA_COVER, 0, 0, 1);
    bool cable = meshcore_statusbar_cable(d);
    if (!known && !cable)
        return;
    int32_t pad = scale > 1 ? 4 : 2;
    int32_t inner = lv_area_get_width(&body) - 2 * pad;
    int32_t fill = known ? inner * d->battery_percent / 100 : 0;
    if (fill > 0) {
        lv_area_t level = {body.x1 + pad, body.y1 + pad, body.x1 + pad + fill - 1, body.y2 - pad};
        rect(layer, &level, meshcore_statusbar_battery_low(d) ? LOW : LIT, LV_OPA_COVER, 0, 0, 1);
    }
    if (cable) {
        /* Bolt inside the battery, as on a phone: dark outline, light core. */
        int32_t bx = (body.x1 + body.x2) / 2, bh = h + (scale > 1 ? 4 : 2);
        bolt(layer, bx, cy, bh, scale > 1 ? 2 : 1, 0x080711U);
        bolt(layer, bx, cy, bh, 0, TEXT);
    }
}

/* The clock, centred: its text, font, spacing and left edge. */
static int32_t clock_place(const lv_area_t *band, const meshcore_device_status_t *d, bool compact,
                           char clock[MESHCORE_STATUSBAR_CLOCK_SIZE], int32_t *width)
{
    meshcore_statusbar_clock_text(d, clock);
    *width = text_width(clock, meshcore_typography_brand(), compact ? 1 : 4);
    return (band->x1 + band->x2 - *width) / 2;
}

unsigned int meshcore_statusbar_mode_areas(const lv_area_t *band, const meshcore_device_status_t *d, bool compact,
                                           unsigned int modes, lv_area_t out[2])
{
    if (band == NULL || out == NULL)
        return 0;
    char clock[MESHCORE_STATUSBAR_CLOCK_SIZE];
    int32_t width, x = clock_place(band, d, compact, clock, &width) + width;
    int32_t size = compact ? 18 : 28, gap = compact ? 6 : 12, cy = (band->y1 + band->y2) / 2;
    unsigned int n = 0;
    static const unsigned int order[] = {MESHCORE_STATUSBAR_DND, MESHCORE_STATUSBAR_OFFLINE};
    for (unsigned int i = 0; i < 2; ++i) {
        if ((modes & order[i]) == 0)
            continue;
        x += n == 0 ? (compact ? 8 : 18) : gap;
        out[n++] = (lv_area_t){x, cy - size / 2, x + size - 1, cy - size / 2 + size - 1};
        x += size;
    }
    return n;
}

void meshcore_statusbar_draw(lv_layer_t *layer, const lv_area_t *band, const meshcore_device_status_t *d,
                             bool compact, unsigned int modes)
{
    if (layer == NULL || band == NULL)
        return;
    int32_t cy = (band->y1 + band->y2) / 2;
    char clock[MESHCORE_STATUSBAR_CLOCK_SIZE];
    int32_t width, spacing = compact ? 1 : 4;
    int32_t left = clock_place(band, d, compact, clock, &width);
    text(layer, clock, left, cy, meshcore_typography_brand(), d != NULL && d->has_clock ? TEXT : SECONDARY, spacing);
    lv_area_t icons[2];
    unsigned int n = meshcore_statusbar_mode_areas(band, d, compact, modes, icons);
    bool dnd = (modes & MESHCORE_STATUSBAR_DND) != 0;
    for (unsigned int i = 0; i < n; ++i)
        meshcore_options_icon_draw(layer,
                                   i == 0 && dnd ? MESHCORE_OPTIONS_ICON_BELL_OFF : MESHCORE_OPTIONS_ICON_CLOUD_OFF,
                                   (icons[i].x1 + icons[i].x2) / 2, (icons[i].y1 + icons[i].y2) / 2,
                                   lv_area_get_width(&icons[i]), 2, LIT);

    int32_t scale = compact ? 1 : 2;
    int32_t right = band->x2 - (compact ? 10 : 38);
    battery(layer, right, cy, d, scale);
    int32_t x = right - (compact ? 18 : 40) - 3; /* left edge of the battery body */
    if (!compact) {
        char level[MESHCORE_STATUSBAR_BATTERY_SIZE];
        meshcore_statusbar_battery_text(d, level);
        const lv_font_t *font = meshcore_typography_terminal();
        /* Fixed slot, right-aligned, so the Wi-Fi icon never moves. */
        int32_t slot = text_width("100 %", font, 1), w = text_width(level, font, 1);
        x -= 10 + slot;
        text(layer, level, x + slot - w, cy, font, meshcore_statusbar_battery_low(d) ? LOW : SECONDARY, 1);
    }
    /* The fan rises 3 arcs above its dot: centre it vertically. */
    int32_t fan = compact ? 12 : 21;
    wifi(layer, x - (compact ? 14 : 30), cy + fan / 2, d, scale);
}
