#include "meshcore_map_nodes.h"
#include "meshcore_home.h" /* meshcore_home_format_age */
#include "meshcore_typography.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define OUTLINE 0x0A0812
#define STALE_OPA 120

const char *meshcore_map_node_kind(meshcore_node_type_t type)
{
    switch (type) {
    case MESHCORE_NODE_CHAT: return "COMPAGNON";
    case MESHCORE_NODE_REPEATER: return "RÉPÉTEUR";
    case MESHCORE_NODE_ROOM: return "ROOM";
    case MESHCORE_NODE_SENSOR: return "CAPTEUR";
    default: return "NŒUD";
    }
}

uint32_t meshcore_map_node_color(meshcore_node_type_t type)
{
    switch (type) {
    case MESHCORE_NODE_CHAT: return 0x5FD3FF;
    case MESHCORE_NODE_REPEATER: return 0xFFB347;
    case MESHCORE_NODE_ROOM: return 0x8CF59B;
    case MESHCORE_NODE_SENSOR: return 0xFF7AD9;
    default: return 0xB8A9D9;
    }
}

int32_t meshcore_map_node_radius(bool compact) { return compact ? 6 : 9; }

static void disc(lv_layer_t *layer, int32_t x, int32_t y, int32_t r, int32_t radius, uint32_t color, lv_opa_t opa)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.bg_opa = opa;
    d.radius = radius;
    lv_area_t a = {x - r, y - r, x + r, y + r};
    lv_draw_rect(layer, &d, &a);
}

static void tri(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t x3, int32_t y3,
                uint32_t color, lv_opa_t opa)
{
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.opa = opa;
    d.p[0].x = x1;
    d.p[0].y = y1;
    d.p[1].x = x2;
    d.p[1].y = y2;
    d.p[2].x = x3;
    d.p[2].y = y3;
    lv_draw_triangle(layer, &d);
}

/* One shape at half-size r. */
static void shape(lv_layer_t *layer, meshcore_node_type_t type, int32_t x, int32_t y, int32_t r, uint32_t color,
                  lv_opa_t opa)
{
    if (r <= 0)
        return;
    switch (type) {
    case MESHCORE_NODE_REPEATER: /* diamond: two triangles */
        tri(layer, x - r - 1, y, x + r + 1, y, x, y - r - 2, color, opa);
        tri(layer, x - r - 1, y, x + r + 1, y, x, y + r + 2, color, opa);
        break;
    case MESHCORE_NODE_ROOM:
        disc(layer, x, y, r, 3, color, opa);
        break;
    case MESHCORE_NODE_SENSOR: /* point up */
        tri(layer, x - r - 1, y + r, x + r + 1, y + r, x, y - r - 2, color, opa);
        break;
    default:
        disc(layer, x, y, r, LV_RADIUS_CIRCLE, color, opa);
        break;
    }
}

void meshcore_map_node_marker(lv_layer_t *layer, int32_t x, int32_t y, meshcore_node_type_t type, bool compact,
                              bool pending, bool stale, bool selected)
{
    int32_t r = meshcore_map_node_radius(compact);
    lv_opa_t opa = stale ? STALE_OPA : LV_OPA_COVER;
    uint32_t color = meshcore_map_node_color(type);
    if (selected) { /* the node of the open card: a light halo */
        lv_draw_rect_dsc_t ring;
        lv_draw_rect_dsc_init(&ring);
        ring.bg_opa = LV_OPA_TRANSP;
        ring.border_color = lv_color_hex(0xF0E8FF);
        ring.border_width = 2;
        ring.radius = LV_RADIUS_CIRCLE;
        lv_area_t a = {x - r - 7, y - r - 7, x + r + 7, y + r + 7};
        lv_draw_rect(layer, &ring, &a);
    }
    if (pending) { /* hollow: heard, not in the radio's contacts */
        shape(layer, type, x, y, r + 1, color, opa);
        shape(layer, type, x, y, r - 2, OUTLINE, opa);
    } else {
        shape(layer, type, x, y, r + 2, OUTLINE, opa);
        shape(layer, type, x, y, r, color, opa);
    }
}

static bool overlaps(const lv_area_t *a, const lv_area_t *b)
{
    return a->x1 <= b->x2 && b->x1 <= a->x2 && a->y1 <= b->y2 && b->y1 <= a->y2;
}

bool meshcore_map_node_label_place(int32_t x, int32_t y, const char *name, bool compact, lv_area_t *placed,
                                   unsigned int *count, unsigned int max, const lv_area_t *clip,
                                   char text[MESHCORE_MAP_NODES_LABEL_SIZE], lv_area_t *out)
{
    if (name == NULL || name[0] == '\0' || placed == NULL || count == NULL || *count >= max || text == NULL ||
        out == NULL)
        return false;
    const lv_font_t *font = compact ? meshcore_typography_micro() : meshcore_typography_mono();
    /* One line: a name too wide loses its end, "…" in its place. */
    int32_t widest = compact ? 140 : 220;
    snprintf(text, MESHCORE_MAP_NODES_LABEL_SIZE, "%s", name);
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    size_t len = strlen(text);
    while (size.x > widest && len > 1) {
        do /* back over one UTF-8 character */
            --len;
        while (len > 0 && ((unsigned char)text[len] & 0xC0) == 0x80);
        memcpy(text + len, "…", sizeof("…"));
        lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    }
    int32_t pad = compact ? 2 : 3, gap = meshcore_map_node_radius(compact) + (compact ? 4 : 6);
    lv_area_t box = {x + gap - pad, y - size.y / 2 - pad, x + gap + size.x + pad, y + size.y / 2 + pad};
    if (clip != NULL && (box.x1 < clip->x1 || box.x2 > clip->x2 || box.y1 < clip->y1 || box.y2 > clip->y2))
        return false;
    for (unsigned int i = 0; i < *count; ++i)
        if (overlaps(&box, &placed[i]))
            return false;
    placed[(*count)++] = box;
    *out = box;
    return true;
}

void meshcore_map_node_label_draw(lv_layer_t *layer, const lv_area_t *box, const char *text, bool compact, bool stale)
{
    if (layer == NULL || box == NULL || text == NULL)
        return;
    int32_t pad = compact ? 2 : 3;
    lv_draw_rect_dsc_t bg;
    lv_draw_rect_dsc_init(&bg);
    bg.bg_color = lv_color_hex(OUTLINE);
    bg.bg_opa = stale ? 120 : 190;
    bg.radius = 4;
    lv_draw_rect(layer, &bg, box);
    lv_draw_label_dsc_t l;
    lv_draw_label_dsc_init(&l);
    l.font = compact ? meshcore_typography_micro() : meshcore_typography_mono();
    l.color = lv_color_hex(0xECE4FB);
    l.opa = stale ? 150 : LV_OPA_COVER;
    l.text = text;
    l.text_local = 1;
    lv_area_t where = {box->x1 + pad, box->y1 + pad, box->x2 - pad, box->y2 - pad};
    lv_draw_label(layer, &l, &where);
}

bool meshcore_map_node_label(lv_layer_t *layer, int32_t x, int32_t y, const char *name, bool compact, bool stale,
                             lv_area_t *placed, unsigned int *count, unsigned int max, const lv_area_t *clip)
{
    char text[MESHCORE_MAP_NODES_LABEL_SIZE];
    lv_area_t box;
    if (!meshcore_map_node_label_place(x, y, name, compact, placed, count, max, clip, text, &box))
        return false;
    meshcore_map_node_label_draw(layer, &box, text, compact, stale);
    return true;
}

double meshcore_map_distance_m(meshcore_geo_point_t a, meshcore_geo_point_t b)
{
    const double rad = 3.14159265358979323846 / 180.0, earth = 6371008.8;
    double dlat = (b.latitude - a.latitude) * rad, dlon = (b.longitude - a.longitude) * rad;
    double h = sin(dlat / 2) * sin(dlat / 2) + cos(a.latitude * rad) * cos(b.latitude * rad) * sin(dlon / 2) * sin(dlon / 2);
    if (h > 1.0)
        h = 1.0;
    return 2.0 * earth * asin(sqrt(h));
}

void meshcore_map_distance_text(double m, char *out, size_t size)
{
    if (out == NULL || size == 0)
        return;
    if (!(m >= 0)) /* NaN */
        m = 0;
    if (m < 1000.0) {
        snprintf(out, size, "à %d m", (int)lround(m < 10.0 ? m : round(m / 10.0) * 10.0));
    } else if (m < 100000.0) {
        long tenths = lround(m / 100.0);
        snprintf(out, size, "à %ld,%ld km", tenths / 10, tenths % 10);
    } else {
        snprintf(out, size, "à %ld km", lround(m / 1000.0));
    }
}

static void append(char *out, size_t size, const char *part)
{
    size_t n = strlen(out);
    if (n + 1 >= size)
        return;
    snprintf(out + n, size - n, "%s%s", n > 0 ? " • " : "", part);
}

void meshcore_map_node_details(const meshcore_node_t *node, bool have_now, uint32_t now_ms,
                               const meshcore_geo_point_t *self, char *out, size_t size)
{
    if (out == NULL || size == 0)
        return;
    out[0] = '\0';
    if (node == NULL)
        return;
    char part[MESHCORE_HOME_TEXT_SIZE + 16];
    if (have_now) {
        char age[MESHCORE_HOME_TEXT_SIZE];
        meshcore_home_format_age((int32_t)(now_ms - node->last_heard_ms) < 0 ? 0U : now_ms - node->last_heard_ms, age);
        snprintf(part, sizeof(part), "Entendu %s", age);
        append(out, size, part);
    }
    if (self != NULL && node->has_location && meshcore_geo_valid(*self)) {
        meshcore_geo_point_t g = {node->latitude_e6 / 1e6, node->longitude_e6 / 1e6};
        char d[32];
        meshcore_map_distance_text(meshcore_map_distance_m(*self, g), d, sizeof(d));
        snprintf(part, sizeof(part), "%s de toi", d);
        append(out, size, part);
    }
    if (node->has_signal) {
        int t = node->snr_tenth_db, a = t < 0 ? -t : t;
        snprintf(part, sizeof(part), "SNR %s%d,%d dB", t < 0 ? "−" : "", a / 10, a % 10);
        append(out, size, part);
    }
    if (node->has_battery) {
        snprintf(part, sizeof(part), "batterie %u %%", (unsigned int)node->battery_percent);
        append(out, size, part);
    }
    if (node->pending)
        append(out, size, "pas dans tes contacts");
}
