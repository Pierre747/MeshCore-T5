#include "meshcore_chrome.h"
#include "meshcore_statusbar.h"
#include "meshcore_typography.h"
#include "meshcore_ui_common.h"
#include <stdint.h>
static void line(lv_layer_t *layer, int32_t x, int32_t y, int32_t xx, int32_t yy, uint32_t color,
                 lv_opa_t opa)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.opa = opa;
    d.width = 1;
    d.p1.x = x;
    d.p1.y = y;
    d.p2.x = xx;
    d.p2.y = yy;
    lv_draw_line(layer, &d);
}
static void text(lv_layer_t *layer, const char *value, int32_t x, int32_t y, int32_t w, const lv_font_t *font,
                 uint32_t color, int32_t space)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = font;
    d.text = value;
    d.color = lv_color_hex(color);
    d.letter_space = space;
    d.text_static = 1;
    lv_area_t a = {x, y, x + w - 1, y + font->line_height + 1};
    lv_draw_label(layer, &d, &a);
}
struct meshcore_chrome {
    lv_obj_t *navigation;
    const meshcore_model_t *model; /* borrowed; may be NULL */
    meshcore_device_status_t shown;
    unsigned int modes; /* MESHCORE_STATUSBAR_DND | _OFFLINE */
};
static int32_t top_height(lv_obj_t *nav) { return meshcore_ui_compact(nav) ? 52 : 73; }
static void invalidate_status(meshcore_chrome_t *c)
{
    lv_area_t band;
    lv_obj_get_coords(c->navigation, &band);
    band.y2 = band.y1 + top_height(c->navigation) - 1;
    lv_obj_invalidate_area(c->navigation, &band);
}
/* Redraw the top band only when a shown value changed. */
void meshcore_chrome_refresh(meshcore_chrome_t *c)
{
    if (c == NULL || c->model == NULL)
        return;
    const meshcore_device_status_t *device = meshcore_model_device(c->model);
    if (meshcore_model_device_equal(device, &c->shown))
        return;
    c->shown = *device;
    invalidate_status(c);
}
void meshcore_chrome_set_modes(meshcore_chrome_t *c, unsigned int modes)
{
    if (c == NULL || c->modes == modes)
        return;
    c->modes = modes;
    invalidate_status(c);
}
unsigned int meshcore_chrome_modes(const meshcore_chrome_t *c) { return c != NULL ? c->modes : 0U; }
/* lv_area_intersect() is private in this LVGL. */
static bool crosses(const lv_area_t *a, const lv_area_t *b)
{
    return LV_MAX(a->x1, b->x1) <= LV_MIN(a->x2, b->x2) && LV_MAX(a->y1, b->y1) <= LV_MIN(a->y2, b->y2);
}

static void draw_chrome(lv_event_t *e, meshcore_chrome_t *c)
{
    lv_obj_t *nav = c->navigation;
    lv_layer_t *l = lv_event_get_layer(e);
    if (!l)
        return;
    lv_area_t a;
    lv_obj_get_coords(nav, &a);
    int32_t w = lv_area_get_width(&a);
    bool compact = meshcore_ui_compact(nav);
    int32_t top = top_height(nav);
    /* LVGL draws the screen in bands of lines and calls this for each: only
     * when the band crosses the top bar (0.6.3: the whole chrome every band,
     * a quarter of the cost of scrolling Options). No footer since 0.6.9: its
     * room went to the pages. */
    const lv_area_t *clip = &l->_clip_area;
    lv_area_t top_part = {a.x1, a.y1, a.x2, a.y1 + top + 2};
    if (!crosses(clip, &top_part))
        return;
    lv_draw_rect_dsc_t bg;
    lv_draw_rect_dsc_init(&bg);
    bg.bg_color = lv_color_hex(0x080711);
    bg.bg_opa = 100;
    lv_area_t b = {a.x1, a.y1, a.x2, a.y1 + top - 1};
    lv_draw_rect(l, &bg, &b);
    line(l, a.x1, a.y1 + top, a.x2, a.y1 + top, 0x55436B, 119);
    int32_t cx = a.x1 + (compact ? 22 : 52), cy = a.y1 + top / 2, r = compact ? 11 : 18;
    line(l, cx, cy - r, cx + r, cy, 0xAE72FD, 255);
    line(l, cx + r, cy, cx, cy + r, 0xAE72FD, 255);
    line(l, cx, cy + r, cx - r, cy, 0xAE72FD, 255);
    line(l, cx - r, cy, cx, cy - r, 0xAE72FD, 255);
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.radius = LV_RADIUS_CIRCLE;
    dot.bg_color = lv_color_hex(0xAD79FF);
    dot.shadow_color = lv_color_hex(0x8933FF);
    dot.shadow_width = 18;
    dot.shadow_opa = 80;
    b = (lv_area_t){cx - 4, cy - 4, cx + 4, cy + 4};
    lv_draw_rect(l, &dot, &b);
    text(l, "CORE5", a.x1 + (compact ? 42 : 78), a.y1 + (compact ? 14 : 17), w - 80,
         meshcore_typography_brand(), 0xEEE5FF, compact ? 1 : 5);
    lv_area_t band = {a.x1, a.y1, a.x2, a.y1 + top - 1};
    meshcore_statusbar_draw(l, &band, c->model ? meshcore_model_device(c->model) : NULL, compact, c->modes);
    if (!compact) /* the compact bar keeps the centre free for the clock */
        text(l, "MESHCORE • TAB5", a.x1 + 78, a.y1 + 43, 200, meshcore_typography_mono(), 0xB4A7C8, 1);
}
static void icon(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    if (lv_event_get_target(e) != obj)
        return;
    lv_layer_t *l = lv_event_get_layer(e);
    if (!l)
        return;
    unsigned int index = (unsigned int)(uintptr_t)lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    /* With a visible name below, the icon sits in the upper part of the tile. */
    lv_obj_t *name = lv_obj_get_child(obj, 0);
    bool labelled = name != NULL && !lv_obj_is_hidden(name);
    /* Short tiles (smaller screens, 0.9.0): the icon higher, over a smaller name. */
    int32_t cx = (a.x1 + a.x2) / 2, cy = labelled ? a.y1 + (lv_area_get_height(&a) < 70 ? 18 : 27) : (a.y1 + a.y2) / 2;
    int32_t mid = (a.y1 + a.y2) / 2;
    uint32_t color = lv_obj_has_state(obj, LV_STATE_CHECKED) ? 0xD9B8FF : 0x8F82A9;
    if (lv_obj_has_state(obj, LV_STATE_CHECKED))
        line(l, a.x1 - (labelled ? 4 : 8), mid - 12, a.x1 - (labelled ? 4 : 8), mid + 12, 0xC99AFF, 255);
    if (index == 0) {
        for (int32_t j = 0; j < 4; ++j) {
            int32_t x = cx - 8 + (j % 2) * 10, y = cy - 8 + (j / 2) * 10;
            line(l, x, y, x + 6, y, color, 255);
            line(l, x, y + 6, x + 6, y + 6, color, 255);
            line(l, x, y, x, y + 6, color, 255);
            line(l, x + 6, y, x + 6, y + 6, color, 255);
        }
    } else if (index == 1) {
        line(l, cx - 9, cy - 7, cx + 9, cy - 7, color, 255);
        line(l, cx - 9, cy - 7, cx - 9, cy + 5, color, 255);
        line(l, cx + 9, cy - 7, cx + 9, cy + 5, color, 255);
        line(l, cx + 9, cy + 5, cx - 2, cy + 5, color, 255);
        line(l, cx - 2, cy + 5, cx - 7, cy + 9, color, 255);
        line(l, cx - 7, cy + 9, cx - 7, cy + 5, color, 255);
        line(l, cx - 5, cy - 2, cx + 5, cy - 2, color, 255);
    } else if (index == 2) {
        lv_draw_arc_dsc_t d;
        lv_draw_arc_dsc_init(&d);
        d.center = (lv_point_t){cx, cy - 5};
        d.radius = 4;
        d.start_angle = 0;
        d.end_angle = 360;
        d.width = 1;
        d.color = lv_color_hex(color);
        lv_draw_arc(l, &d);
        d.center.y = cy + 7;
        d.radius = 8;
        d.start_angle = 180;
        d.end_angle = 360;
        lv_draw_arc(l, &d);
        line(l, cx - 8, cy + 7, cx + 8, cy + 7, color, 255);
    } else if (index == 3) {
        const int32_t xs[] = {-8, -3, 3, 8}, ys[] = {-7, -9, -7, -9};
        for (int i = 0; i < 4; ++i)
            line(l, cx + xs[i], cy + ys[i], cx + xs[i], cy + ys[i] + 16, color, 255);
        for (int i = 0; i < 3; ++i) {
            line(l, cx + xs[i], cy + ys[i], cx + xs[i + 1], cy + ys[i + 1], color, 255);
            line(l, cx + xs[i], cy + ys[i] + 16, cx + xs[i + 1], cy + ys[i + 1] + 16, color, 255);
        }
    } else {
        for (int32_t i = 0; i < 3; ++i) {
            int32_t y = cy - 6 + i * 6;
            line(l, cx - 9, y, cx + 9, y, color, 255);
            lv_draw_rect_dsc_t d;
            lv_draw_rect_dsc_init(&d);
            d.bg_color = lv_color_hex(0x080811);
            d.bg_opa = 255;
            d.border_width = 1;
            d.border_color = lv_color_hex(color);
            d.radius = LV_RADIUS_CIRCLE;
            int32_t x = cx + (i == 1 ? 4 : -4);
            lv_area_t b = {x - 2, y - 2, x + 2, y + 2};
            lv_draw_rect(l, &d, &b);
        }
    }
}
static void chrome_event(lv_event_t *e)
{
    meshcore_chrome_t *c = lv_event_get_user_data(e);
    if (lv_event_get_target(e) != c->navigation)
        return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DRAW_POST)
        draw_chrome(e, c);
    else if (code == LV_EVENT_DELETE)
        lv_free(c);
}
meshcore_chrome_t *meshcore_chrome_attach(lv_obj_t *navigation)
{
    if (!navigation)
        return NULL;
    meshcore_chrome_t *c = lv_zalloc(sizeof(*c));
    if (!c)
        return NULL;
    c->navigation = navigation;
    if (lv_obj_add_event_cb(navigation, chrome_event, LV_EVENT_ALL, c) == NULL) {
        lv_free(c);
        return NULL;
    }
    return c;
}
bool meshcore_chrome_bind_model(meshcore_chrome_t *c, const meshcore_model_t *model)
{
    if (!c)
        return false;
    if (model == c->model)
        return true;
    c->model = model;
    if (model)
        c->shown = *meshcore_model_device(model);
    invalidate_status(c);
    return true;
}
bool meshcore_chrome_style_button(lv_obj_t *b, unsigned int index)
{
    if (!b || index >= 5)
        return false;
    lv_obj_set_overflow_visible(b, true);
    return lv_obj_add_event_cb(b, icon, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)index) != NULL;
}
