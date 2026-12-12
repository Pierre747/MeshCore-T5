#include "meshcore_radar.h"
#include "meshcore_motion.h"
#include "meshcore_typography.h"
#include "meshcore_ui_common.h"
#include <string.h>
#include <math.h>
#include "lvgl/src/misc/cache/instance/lv_image_cache.h"

typedef struct {
    uint32_t bearing_ms;
    uint32_t detections;
    uint16_t age_ms;
} radar_echo_t;

typedef struct {
    lv_obj_t * object;
    lv_timer_t * timer;
    uint32_t period; /* of timer, which LVGL does not report */
    meshcore_radar_node_t nodes[MESHCORE_RADAR_MAX_NODES];
    radar_echo_t echoes[MESHCORE_RADAR_MAX_NODES];
    size_t count;
    uint32_t phase_ms;
    uint32_t last_tick;
    uint32_t updates;
    bool vector_style;
    lv_opa_t opacity;
    uint8_t * decor;
    lv_image_dsc_t decor_image;
    /* SITREP contacts: the pool, the tracks shown, the next appearance. */
    meshcore_radar_contact_t contacts[MESHCORE_RADAR_MAX_CONTACTS];
    size_t contact_count;
    struct {
        size_t contact;
        int16_t x, y;
        uint32_t age_ms, life_ms;
        bool used;
    } tracks[MESHCORE_RADAR_MAX_TRACKS];
    uint32_t spawn_in_ms;
    uint32_t noise;
    /* Real plot (0.9.0). */
    bool plot_on;
    meshcore_radar_plot_t plots[MESHCORE_RADAR_MAX_PLOTS];
    size_t plot_count;
    char range[16], note[MESHCORE_RADAR_NOTE_SIZE];
} radar_state_t;

static const meshcore_radar_node_t demo_nodes[] = {
    {-650, -220}, {-180, 460}, {350, -500}, {520, 210}, {120, -750}
};

static void echo_envelope(const radar_echo_t * echo, meshcore_radar_echo_snapshot_t * output)
{
    *output = (meshcore_radar_echo_snapshot_t){0};
    output->detections = echo->detections;
    output->age_ms = echo->age_ms;
    output->active = echo->age_ms < MESHCORE_RADAR_ECHO_MS;
    output->brightness = 12; /* Almost invisible at rest; no permanent halo. */
    if(output->active) {
        uint32_t remaining = MESHCORE_RADAR_ECHO_MS - echo->age_ms;
        output->brightness = (lv_opa_t)(12U + 243U * remaining * remaining /
            (MESHCORE_RADAR_ECHO_MS * MESHCORE_RADAR_ECHO_MS));
    }
    uint32_t wave_age = LV_MIN(echo->age_ms, MESHCORE_RADAR_WAVE_MS);
    output->wave_progress = (uint16_t)(wave_age * 1000U / MESHCORE_RADAR_WAVE_MS);
    output->wave_opacity = (lv_opa_t)(110U * (MESHCORE_RADAR_WAVE_MS - wave_age) /
                                     MESHCORE_RADAR_WAVE_MS);
}

static void advance_echoes(radar_state_t * state, uint32_t elapsed)
{
    for(size_t i = 0; i < state->count; ++i) {
        radar_echo_t * echo = &state->echoes[i];
        uint32_t distance = (echo->bearing_ms + MESHCORE_RADAR_REVOLUTION_MS -
                             state->phase_ms) % MESHCORE_RADAR_REVOLUTION_MS;
        /* Exclude an already-detected start point, so a hit never retriggers
         * on the following tick. A newly added node under the beam can hit once. */
        if(distance == 0 && echo->detections != 0) distance = MESHCORE_RADAR_REVOLUTION_MS;
        if(elapsed != 0 && elapsed >= distance) {
            uint32_t after_first = elapsed - distance;
            uint32_t hits = 1U + after_first / MESHCORE_RADAR_REVOLUTION_MS;
            echo->detections = UINT32_MAX - echo->detections < hits ? UINT32_MAX : echo->detections + hits;
            echo->age_ms = (uint16_t)LV_MIN(after_first % MESHCORE_RADAR_REVOLUTION_MS,
                                           MESHCORE_RADAR_ECHO_MS);
        }
        else {
            /* Saturating age also handles long delays without overflow. */
            uint32_t remaining = MESHCORE_RADAR_ECHO_MS - echo->age_ms;
            echo->age_ms += (uint16_t)LV_MIN(elapsed, remaining);
        }
    }
}

/* ---- SITREP contacts ------------------------------------------------------- */

static uint32_t noise(radar_state_t * s)
{
    uint32_t x = s->noise != 0 ? s->noise : 0x6D2B79F5U;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    s->noise = x;
    return x;
}
static uint32_t between(radar_state_t * s, uint32_t low, uint32_t high) { return low + noise(s) % (high - low + 1U); }

static size_t tracks_shown(const radar_state_t * s)
{
    size_t n = 0;
    for(size_t i = 0; i < MESHCORE_RADAR_MAX_TRACKS; ++i) n += s->tracks[i].used;
    return n;
}

/* A contact not on screen, at a free random place. */
static void spawn(radar_state_t * s)
{
    size_t slot = MESHCORE_RADAR_MAX_TRACKS;
    for(size_t i = 0; i < MESHCORE_RADAR_MAX_TRACKS && slot == MESHCORE_RADAR_MAX_TRACKS; ++i)
        if(!s->tracks[i].used) slot = i;
    if(slot == MESHCORE_RADAR_MAX_TRACKS || s->contact_count == 0) return;
    size_t contact = s->contact_count;
    for(int tries = 0; tries < 12 && contact == s->contact_count; ++tries) {
        size_t c = noise(s) % s->contact_count;
        bool shown = false;
        for(size_t i = 0; i < MESHCORE_RADAR_MAX_TRACKS; ++i) shown = shown || (s->tracks[i].used && s->tracks[i].contact == c);
        if(!shown) contact = c;
    }
    if(contact == s->contact_count) return; /* every contact is already shown */
    for(int tries = 0; tries < 10; ++tries) {
        int32_t angle = (int32_t)between(s, 0, 359), r = (int32_t)between(s, 300, 860);
        int32_t x = lv_trigo_cos((int16_t)angle) * r / LV_TRIGO_SIN_MAX;
        int32_t y = lv_trigo_sin((int16_t)angle) * r / LV_TRIGO_SIN_MAX;
        /* Apart, and tags apart too: a tag is wide and short. */
        bool clear = true;
        for(size_t i = 0; i < MESHCORE_RADAR_MAX_TRACKS && clear; ++i) {
            if(!s->tracks[i].used) continue;
            int32_t dx = x - s->tracks[i].x, dy = y - s->tracks[i].y;
            clear = dx * dx + dy * dy > 330 * 330 && (LV_ABS(dy) > 300 || LV_ABS(dx) > 760);
        }
        if(clear || tries == 9) {
            if(!clear) return; /* crowded: try again later */
            /* (spawn keeps at most 4 tags on a small radar) */
            s->tracks[slot].contact = contact;
            s->tracks[slot].x = (int16_t)x;
            s->tracks[slot].y = (int16_t)y;
            s->tracks[slot].age_ms = 0;
            s->tracks[slot].life_ms = between(s, 4500, 8500);
            s->tracks[slot].used = true;
            return;
        }
    }
}

static void advance_tracks(radar_state_t * s, uint32_t elapsed)
{
    for(size_t i = 0; i < MESHCORE_RADAR_MAX_TRACKS; ++i) {
        if(!s->tracks[i].used) continue;
        s->tracks[i].age_ms += LV_MIN(elapsed, s->tracks[i].life_ms);
        if(s->tracks[i].age_ms >= s->tracks[i].life_ms) s->tracks[i].used = false;
    }
    if(s->contact_count == 0) return;
    if(s->spawn_in_ms > elapsed) {
        s->spawn_in_ms -= elapsed;
        return;
    }
    size_t target = LV_MIN(s->contact_count, (size_t)(2 + noise(s) % 3U)); /* 2 to 4 at a time */
    if(tracks_shown(s) < target) spawn(s);
    /* First contacts come quickly, then one every 0.7-2 s. */
    s->spawn_in_ms = tracks_shown(s) < 2 ? 350U : between(s, 700, 2000);
}

static lv_opa_t track_opacity(uint32_t age, uint32_t life)
{
    if(age < MESHCORE_RADAR_TRACK_APPEAR_MS) return (age / 70U) % 2U ? 255 : 70; /* acquisition flicker */
    if(age + MESHCORE_RADAR_TRACK_FADE_MS >= life)
        return (lv_opa_t)(255U * (life - LV_MIN(age, life)) / MESHCORE_RADAR_TRACK_FADE_MS);
    return 255;
}

static int32_t text_width(const char * text, const lv_font_t * font)
{
    int32_t glyphs = 0;
    for(const unsigned char * p = (const unsigned char *)text; *p; ++p) glyphs += (*p & 0xC0) != 0x80;
    return glyphs * lv_font_get_glyph_width(font, 'M', 0);
}

static lv_point_t polar(lv_point_t center, int32_t radius, int32_t angle)
{
    angle = (angle % 360 + 360) % 360;
    lv_point_t point = {
        center.x + (int32_t)((int64_t)lv_trigo_cos((int16_t)angle) * radius / LV_TRIGO_SIN_MAX),
        center.y + (int32_t)((int64_t)lv_trigo_sin((int16_t)angle) * radius / LV_TRIGO_SIN_MAX)
    };
    return point;
}

static void line(lv_layer_t * layer, radar_state_t * state, lv_point_t a, lv_point_t b, lv_opa_t opacity, int32_t width)
{
    lv_draw_line_dsc_t descriptor;
    lv_draw_line_dsc_init(&descriptor);
    descriptor.p1.x = a.x; descriptor.p1.y = a.y;
    descriptor.p2.x = b.x; descriptor.p2.y = b.y;
    descriptor.color = lv_color_hex(0x9865FF);
    descriptor.opa = (lv_opa_t)((uint32_t)opacity * state->opacity / 255);
    descriptor.width = width;
    lv_draw_line(layer, &descriptor);
}

static void dot(lv_layer_t * layer, radar_state_t * state, lv_point_t point, int32_t radius, lv_opa_t opacity)
{
    lv_draw_rect_dsc_t descriptor;
    lv_draw_rect_dsc_init(&descriptor);
    descriptor.bg_color = lv_color_hex(0x9865FF);
    descriptor.bg_opa = (lv_opa_t)((uint32_t)opacity * state->opacity / 255);
    descriptor.radius = LV_RADIUS_CIRCLE;
    lv_area_t area = {point.x - radius, point.y - radius, point.x + radius, point.y + radius};
    lv_draw_rect(layer, &descriptor, &area);
}

/* Each contact: ping ring at acquisition, dot, target box corners, a
 * leader line and its tag (callsign, then name), flipped to stay inside. */
static void draw_tracks(radar_state_t * state, lv_layer_t * layer, const lv_area_t * area, lv_point_t center,
                        int32_t radius)
{
    const lv_font_t * big = meshcore_typography_mono(), * small = meshcore_typography_micro();
    int32_t big_h = lv_font_get_line_height(big), small_h = lv_font_get_line_height(small);
    for(size_t i = 0; i < MESHCORE_RADAR_MAX_TRACKS; ++i) {
        if(!state->tracks[i].used) continue;
        const meshcore_radar_contact_t * c = &state->contacts[state->tracks[i].contact];
        uint32_t age = state->tracks[i].age_ms;
        lv_opa_t opa = (lv_opa_t)((uint32_t)track_opacity(age, state->tracks[i].life_ms) * state->opacity / 255U);
        if(opa == 0) continue;
        lv_point_t p = {center.x + state->tracks[i].x * radius / 1000, center.y + state->tracks[i].y * radius / 1000};
        if(age < 900U) { /* ping */
            lv_draw_arc_dsc_t ring;
            lv_draw_arc_dsc_init(&ring);
            ring.center = p; ring.start_angle = 0; ring.end_angle = 360; ring.width = 1;
            ring.color = lv_color_hex(0xC99AFF);
            ring.radius = (uint16_t)(4 + 16 * age / 900U);
            ring.opa = (lv_opa_t)((uint32_t)opa * (900U - age) / 900U / 2U);
            lv_draw_arc(layer, &ring);
        }
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.radius = LV_RADIUS_CIRCLE;
        d.bg_color = lv_color_hex(0xE2CCFF);
        d.bg_opa = (lv_opa_t)(opa / 5U);
        lv_area_t halo = {p.x - 7, p.y - 7, p.x + 7, p.y + 7};
        lv_draw_rect(layer, &d, &halo);
        d.bg_opa = opa;
        lv_area_t core = {p.x - 3, p.y - 3, p.x + 3, p.y + 3};
        lv_draw_rect(layer, &d, &core);
        /* Target box: four corners. */
        lv_draw_line_dsc_t l;
        lv_draw_line_dsc_init(&l);
        l.color = lv_color_hex(0xC99AFF);
        l.opa = opa;
        l.width = 1;
        const int32_t b = 10, k = 4;
        for(int sx = -1; sx <= 1; sx += 2)
            for(int sy = -1; sy <= 1; sy += 2) {
                l.p1.x = p.x + sx * b; l.p1.y = p.y + sy * b;
                l.p2.x = p.x + sx * (b - k); l.p2.y = p.y + sy * b;
                lv_draw_line(layer, &l);
                l.p2.x = p.x + sx * b; l.p2.y = p.y + sy * (b - k);
                lv_draw_line(layer, &l);
            }
        /* Tag: right and up, flipped near the edges of the module. */
        int32_t w = LV_MAX(text_width(c->callsign, big), text_width(c->name, small));
        int32_t h = big_h + small_h;
        int32_t dir_x = p.x + 18 + 10 + w > area->x2 - 4 ? -1 : 1;
        int32_t dir_y = p.y - 18 - h < area->y1 + 4 ? 1 : -1;
        lv_point_t elbow = {p.x + dir_x * 18, p.y + dir_y * 18};
        l.color = lv_color_hex(0x9A6BE8);
        l.p1.x = p.x + dir_x * b; l.p1.y = p.y + dir_y * b;
        l.p2.x = elbow.x; l.p2.y = elbow.y;
        lv_draw_line(layer, &l);
        l.p1.x = elbow.x; l.p1.y = elbow.y;
        l.p2.x = elbow.x + dir_x * 8; l.p2.y = elbow.y;
        lv_draw_line(layer, &l);
        int32_t tx = dir_x > 0 ? elbow.x + 11 : elbow.x - 11 - w;
        int32_t ty = elbow.y - big_h + (dir_y > 0 ? big_h / 2 : -small_h / 2 + 2);
        tx = LV_CLAMP(area->x1 + 2, tx, area->x2 - 2 - w);
        ty = LV_CLAMP(area->y1 + 2, ty, area->y2 - 2 - h);
        lv_draw_label_dsc_t t;
        lv_draw_label_dsc_init(&t);
        t.font = big;
        t.color = lv_color_hex(0xEFE6FF);
        t.opa = opa;
        t.text = c->callsign;
        t.letter_space = 1;
        lv_area_t a1 = {tx, ty, tx + w + 8, ty + big_h - 1};
        lv_draw_label(layer, &t, &a1);
        t.font = small;
        t.color = lv_color_hex(0xB7A3CF);
        t.letter_space = 0;
        t.text = c->name;
        lv_area_t a2 = {tx, ty + big_h, tx + w + 8, ty + h - 1};
        lv_draw_label(layer, &t, &a2);
    }
}

static int32_t measured(const char * text, const lv_font_t * font, int32_t letter_space)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font, letter_space, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
    return size.x;
}

static bool overlaps(const lv_area_t * a, const lv_area_t * b)
{
    return a->x1 <= b->x2 && b->x1 <= a->x2 && a->y1 <= b->y2 && b->y1 <= a->y2;
}

/* Rings labelled with their distance, then each node: located, a filled dot
 * in a target box; unknown, a hollow ring on the edge. Tags go where they
 * neither leave the scope's box nor cover another tag (first free of four
 * places), else they are left out: the dot stays. */
static void draw_plot(radar_state_t * state, lv_layer_t * layer, const lv_area_t * area, lv_point_t center,
                      int32_t radius)
{
    const lv_font_t * big = meshcore_typography_mono(), * small = meshcore_typography_micro();
    int32_t big_h = lv_font_get_line_height(big), small_h = lv_font_get_line_height(small);
    lv_draw_label_dsc_t t;
    lv_draw_label_dsc_init(&t);
    { /* north up: "N" over the top of the outer ring */
        t.font = small;
        t.color = lv_color_hex(0xE2CCFF);
        t.opa = state->opacity;
        t.text = "N";
        t.align = LV_TEXT_ALIGN_CENTER;
        lv_area_t a = {center.x - 10, center.y - radius - small_h - 3, center.x + 10, center.y - radius - 4};
        if(a.y1 < area->y1) lv_area_move(&a, 0, area->y1 - a.y1);
        lv_draw_label(layer, &t, &a);
        t.align = LV_TEXT_ALIGN_AUTO;
    }
    if(state->range[0]) { /* the outer ring's distance, at its top right */
        t.font = small;
        t.color = lv_color_hex(0xB7A3CF);
        t.opa = state->opacity;
        t.text = state->range;
        lv_point_t at = polar(center, radius, -60);
        int32_t w = text_width(state->range, small);
        lv_area_t a = {at.x + 6, at.y - small_h, at.x + 6 + w + 8, at.y - 1};
        if(a.x2 > area->x2 - 2) lv_area_move(&a, area->x2 - 2 - a.x2, 0);
        lv_draw_label(layer, &t, &a);
    }
    if(state->note[0]) { /* under the scope */
        t.font = small;
        t.color = lv_color_hex(0xB7A3CF);
        t.opa = state->opacity;
        t.text = state->note;
        t.align = LV_TEXT_ALIGN_CENTER;
        lv_area_t a = {area->x1 + 4, area->y2 - small_h - 2, area->x2 - 4, area->y2 - 2};
        lv_draw_label(layer, &t, &a);
        t.align = LV_TEXT_ALIGN_AUTO;
    }
    /* Tags stay clear of the radar's own header line and of the note. */
    lv_area_t room = *area;
    room.y1 += 26;
    if(state->note[0]) room.y2 -= small_h + 4;
    area = &room;
    lv_area_t taken[MESHCORE_RADAR_MAX_PLOTS];
    size_t used = 0;
    for(size_t i = 0; i < state->plot_count; ++i) {
        const meshcore_radar_plot_t * pl = &state->plots[i];
        lv_point_t p = {center.x + pl->x * radius / 1000, center.y + pl->y * radius / 1000};
        lv_opa_t opa = (lv_opa_t)((uint32_t)(pl->located ? 255 : 150) * state->opacity / 255U);
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.radius = LV_RADIUS_CIRCLE;
        if(pl->located) {
            d.bg_color = lv_color_hex(0xE2CCFF);
            d.bg_opa = (lv_opa_t)(opa / 5U);
            lv_area_t halo = {p.x - 7, p.y - 7, p.x + 7, p.y + 7};
            lv_draw_rect(layer, &d, &halo);
            d.bg_opa = opa;
            lv_area_t core = {p.x - 3, p.y - 3, p.x + 3, p.y + 3};
            lv_draw_rect(layer, &d, &core);
        }
        else {
            d.bg_opa = LV_OPA_TRANSP;
            d.border_color = lv_color_hex(0xB7A3CF);
            d.border_opa = opa;
            d.border_width = 1;
            lv_area_t ring = {p.x - 4, p.y - 4, p.x + 4, p.y + 4};
            lv_draw_rect(layer, &d, &ring);
        }
        int32_t w = LV_MAX(measured(pl->name, big, 1), measured(pl->detail, small, 0)) + 4;
        int32_t h = big_h + small_h;
        static const int8_t dirs[4][2] = {{1, -1}, {1, 1}, {-1, -1}, {-1, 1}};
        for(int k = 0; k < 4; ++k) {
            int32_t dx = dirs[k][0], dy = dirs[k][1];
            lv_point_t elbow = {p.x + dx * 14, p.y + dy * 14};
            int32_t tx = dx > 0 ? elbow.x + 8 : elbow.x - 8 - w;
            int32_t ty = dy < 0 ? elbow.y - h + small_h / 2 : elbow.y - small_h / 2;
            lv_area_t box = {tx, ty, tx + w, ty + h - 1};
            if(box.x1 < area->x1 + 2 || box.x2 > area->x2 - 2 || box.y1 < area->y1 + 2 || box.y2 > area->y2 - 2) continue;
            bool clear = true;
            for(size_t j = 0; j < used && clear; ++j) clear = !overlaps(&box, &taken[j]);
            if(!clear) continue;
            taken[used++] = box;
            lv_draw_line_dsc_t l;
            lv_draw_line_dsc_init(&l);
            l.color = lv_color_hex(0x9A6BE8);
            l.opa = opa;
            l.width = 1;
            l.p1.x = p.x + dx * 5; l.p1.y = p.y + dy * 5;
            l.p2.x = elbow.x; l.p2.y = elbow.y;
            lv_draw_line(layer, &l);
            l.p1 = l.p2;
            l.p2.x = elbow.x + dx * 6;
            lv_draw_line(layer, &l);
            t.font = big;
            t.color = lv_color_hex(pl->located ? 0xEFE6FF : 0xC9BDE0);
            t.opa = opa;
            t.text = pl->name;
            t.letter_space = 1;
            t.flag = LV_TEXT_FLAG_EXPAND; /* one line each, never wrapped over the other */
            lv_area_t a1 = {box.x1, box.y1, box.x2, box.y1 + big_h - 1};
            lv_draw_label(layer, &t, &a1);
            t.font = small;
            t.color = lv_color_hex(0xB7A3CF);
            t.letter_space = 0;
            t.text = pl->detail;
            lv_area_t a2 = {box.x1, box.y1 + big_h, box.x2, box.y2};
            lv_draw_label(layer, &t, &a2);
            break;
        }
    }
}

static void draw_radar(lv_obj_t * object, radar_state_t * state, lv_layer_t * layer)
{
    lv_area_t area;
    lv_obj_get_content_coords(object, &area);
    int32_t width = lv_area_get_width(&area), height = lv_area_get_height(&area);
    int32_t radius = LV_MIN(LV_MIN(width, height) / 2 - 18, 32000);
    if(radius < 12 || layer == NULL) return;
    lv_point_t center = {(area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2};
    int32_t angle = (int32_t)(state->phase_ms * 360U / MESHCORE_RADAR_REVOLUTION_MS);

    /* Four quiet rings, crosshair and clock-like geometry, all stack descriptors. */
    lv_draw_arc_dsc_t ring;
    lv_draw_arc_dsc_init(&ring);
    ring.center = center;
    ring.color = lv_color_hex(0x9865FF);
    ring.width = 1;
    ring.start_angle = 0; ring.end_angle = 360;
    if(state->vector_style) {
        lv_draw_image_dsc_t d;lv_draw_image_dsc_init(&d);
        d.src=&state->decor_image;d.recolor=lv_color_hex(0x9868FF);d.recolor_opa=255;
        d.opa=state->opacity;d.scale_x=radius*256/118;d.scale_y=d.scale_x;
        d.pivot=(lv_point_t){0,0};d.antialias=true;
        int32_t offset=128*d.scale_x/256;
        lv_area_t bounds={center.x-offset,center.y-offset,center.x-offset+255,center.y-offset+255};
        lv_draw_image(layer,&d,&bounds);
    }
    else {
        for(int32_t i=1;i<=4;++i) {
            ring.radius=(uint16_t)(radius*i/4);ring.opa=(lv_opa_t)((uint32_t)(i==4?110:45)*state->opacity/255);lv_draw_arc(layer,&ring);
        }
        for(int32_t a=0;a<360;a+=15) line(layer, state,polar(center,radius+5,a),polar(center,radius+(a%90==0?12:8),a),100,1);
    }
    line(layer, state,polar(center,radius,0),polar(center,radius,180),38,1);
    line(layer, state,polar(center,radius,90),polar(center,radius,270),38,1);

    if(!meshcore_motion_animated()) {
        /* Without animations (the Tab5): a still scope, no sweep, the nodes
         * as plain dots; nothing to redraw until they change. */
        if(state->plot_on) {
            dot(layer, state, center, 2, 100);
            draw_plot(state, layer, &area, center, radius);
            return;
        }
        for(size_t i = 0; i < state->count; ++i) {
            lv_point_t point = {center.x + state->nodes[i].x * radius / 1000,
                                center.y + state->nodes[i].y * radius / 1000};
            dot(layer, state, point, 3, 200);
        }
        dot(layer, state, center, 2, 100);
        return;
    }
    /* Discrete decay behind a brighter leading ray, without textures or shadows. */
    static const lv_opa_t trail[] = {60, 48, 36, 26, 18, 12, 7, 4};
    for(size_t slice = 0; slice < sizeof(trail) / sizeof(trail[0]); ++slice) {
        lv_draw_triangle_dsc_t triangle;
        lv_draw_triangle_dsc_init(&triangle);
        lv_point_t a = polar(center, radius - 2, angle - 4 * (int32_t)slice);
        lv_point_t b = polar(center, radius - 2, angle - 4 * (int32_t)(slice + 1));
        triangle.p[0].x = center.x; triangle.p[0].y = center.y;
        triangle.p[1].x = a.x; triangle.p[1].y = a.y;
        triangle.p[2].x = b.x; triangle.p[2].y = b.y;
        triangle.color = lv_color_hex(0x9865FF);
        triangle.opa = (lv_opa_t)((uint32_t)trail[slice]*state->opacity/255);
        lv_draw_triangle(layer, &triangle);
    }
    line(layer, state, center, polar(center, radius - 2, angle), 28, 5);
    line(layer, state, center, polar(center, radius - 2, angle), 245, 2);
    for(size_t i = 0; i < (state->plot_on ? 0U : state->count); ++i) {
        lv_point_t point = {center.x + state->nodes[i].x * radius / 1000,
                            center.y + state->nodes[i].y * radius / 1000};
        meshcore_radar_echo_snapshot_t echo;
        echo_envelope(&state->echoes[i], &echo);
        if(echo.wave_opacity != LV_OPA_TRANSP) {
            lv_draw_arc_dsc_t wave;
            lv_draw_arc_dsc_init(&wave);
            wave.center = point;
            wave.color = lv_color_hex(0x9865FF);
            wave.start_angle = 0; wave.end_angle = 360;
            wave.width = 1;
            wave.opa = (lv_opa_t)((uint32_t)echo.wave_opacity*state->opacity/255);
            /* Smaller waves on compact layouts; keep the entire ring inside
             * the object even if an input node lies on the disc's edge. */
            int32_t limit = 4 + LV_CLAMP(8, radius / 10, 24);
            limit = LV_MIN(limit, LV_MIN(point.x - area.x1, area.x2 - point.x) - 1);
            limit = LV_MIN(limit, LV_MIN(point.y - area.y1, area.y2 - point.y) - 1);
            if(limit > 3) {
                wave.radius = (uint16_t)(3 + (limit - 3) * echo.wave_progress / 1000);
                lv_draw_arc(layer, &wave);
            }
        }
        if(echo.active) dot(layer, state, point, 7, (lv_opa_t)(echo.brightness / 6));
        dot(layer, state, point, echo.active ? 3 : 2, echo.brightness);
    }
    dot(layer, state, center, 2, 100);
    if(state->plot_on) draw_plot(state, layer, &area, center, radius);
    else draw_tracks(state, layer, &area, center, radius);
}

static void tick(lv_timer_t * timer)
{
    radar_state_t * state = lv_timer_get_user_data(timer);
    if(state == NULL) return;
    if(!lv_obj_is_visible(state->object)) {
        lv_timer_pause(timer);
        return;
    }
    uint32_t period = meshcore_motion_animated() ? MESHCORE_RADAR_PERIOD_MS : MESHCORE_RADAR_STILL_PERIOD_MS;
    if(state->period != period) {
        lv_timer_set_period(timer, period);
        state->period = period;
    }
    uint32_t now = lv_tick_get();
    uint32_t elapsed = now - state->last_tick;
    state->last_tick = now;
    advance_echoes(state, elapsed);
    advance_tracks(state, elapsed);
    state->phase_ms = (state->phase_ms + elapsed % MESHCORE_RADAR_REVOLUTION_MS) %
                      MESHCORE_RADAR_REVOLUTION_MS;
    ++state->updates;
    /* Only the radar's bounds are invalidated, not the header, sidebar or
     * tabs; without animations the still scope needs no redraw. */
    if(meshcore_motion_animated()) lv_obj_invalidate(state->object);
}

static void radar_event(lv_event_t * event)
{
    lv_obj_t * object = lv_event_get_current_target(event);
    if(lv_event_get_target(event) != object) return;
    radar_state_t * state = lv_obj_get_user_data(object);
    if(state == NULL) return;
    if(lv_event_get_code(event) == LV_EVENT_DELETE) {
        lv_obj_set_user_data(object, NULL);
        lv_timer_delete(state->timer);
        if(state->decor) {lv_image_cache_drop(&state->decor_image);lv_free(state->decor);}
        state->timer = NULL;
        state->object = NULL;
        lv_free(state);
    }
    else if(lv_event_get_code(event) == LV_EVENT_DRAW_MAIN) {
        draw_radar(object, state, lv_event_get_layer(event));
    }
}

lv_obj_t * meshcore_radar_create(lv_obj_t * parent)
{
    if(parent == NULL) {
        LV_LOG_ERROR("Radar requires a live parent");
        return NULL;
    }
    lv_obj_t * object = meshcore_ui_panel(parent);
    if(object == NULL) return NULL;
    radar_state_t * state = lv_zalloc(sizeof(*state));
    if(state == NULL) {
        LV_LOG_ERROR("Cannot allocate radar state");
        lv_obj_delete(object);
        return NULL;
    }
    state->object = object;
    state->opacity = 255;
    lv_obj_set_user_data(object, state);
    if(lv_obj_add_event_cb(object, radar_event, LV_EVENT_ALL, NULL) == NULL) {
        lv_obj_set_user_data(object, NULL);
        lv_free(state);
        lv_obj_delete(object);
        LV_LOG_ERROR("Cannot register radar lifetime callback");
        return NULL;
    }
    state->timer = lv_timer_create(tick, MESHCORE_RADAR_PERIOD_MS, state);
    state->period = MESHCORE_RADAR_PERIOD_MS;
    if(state->timer == NULL) {
        LV_LOG_ERROR("Cannot allocate radar timer");
        lv_obj_delete(object);
        return NULL;
    }
    lv_timer_pause(state->timer);
    if(!meshcore_radar_set_nodes(object, demo_nodes, sizeof(demo_nodes) / sizeof(demo_nodes[0]))) {
        lv_obj_delete(object);
        return NULL;
    }
    return object;
}

void meshcore_radar_set_active(lv_obj_t * object, bool active)
{
    if(object == NULL) return;
    radar_state_t * state = lv_obj_get_user_data(object);
    if(state == NULL || state->timer == NULL) return;
    if(!active) lv_timer_pause(state->timer);
    else if(lv_timer_get_paused(state->timer)) {
        state->last_tick = lv_tick_get();
        lv_timer_reset(state->timer);
        lv_timer_resume(state->timer);
    }
}

bool meshcore_radar_set_nodes(lv_obj_t * object, const meshcore_radar_node_t * nodes, size_t count)
{
    if(object == NULL || count > MESHCORE_RADAR_MAX_NODES || (count != 0 && nodes == NULL)) return false;
    radar_state_t * state = lv_obj_get_user_data(object);
    if(state == NULL) return false;
    for(size_t i = 0; i < count; ++i) {
        int32_t x = nodes[i].x, y = nodes[i].y;
        if(x < -1000 || x > 1000 || y < -1000 || y > 1000 || x*x + y*y > 1000000) {
            LV_LOG_WARN("Invalid illustrative radar position");
            return false;
        }
    }
    if(count != 0) lv_memcpy(state->nodes, nodes, count * sizeof(*nodes));
    for(size_t i = 0; i < count; ++i) {
        /* LVGL's integer atan2 takes (y,x) for our clockwise screen bearings.
         * The centre is handled explicitly: atan2(0,0) is undefined. */
        uint32_t bearing = (nodes[i].x == 0 && nodes[i].y == 0) ? 0 :
                            lv_atan2(nodes[i].y, nodes[i].x) % 360U;
        state->echoes[i] = (radar_echo_t){
            .bearing_ms = bearing * MESHCORE_RADAR_REVOLUTION_MS / 360U,
            .detections = 0,
            .age_ms = MESHCORE_RADAR_ECHO_MS
        };
    }
    state->count = count;
    lv_obj_invalidate(object);
    return true;
}

bool meshcore_radar_echo_snapshot(lv_obj_t * object, size_t index,
                                  meshcore_radar_echo_snapshot_t * output)
{
    if(object == NULL || output == NULL) return false;
    radar_state_t * state = lv_obj_get_user_data(object);
    if(state == NULL || index >= state->count) return false;
    echo_envelope(&state->echoes[index], output);
    return true;
}

bool meshcore_radar_snapshot(lv_obj_t * object, meshcore_radar_snapshot_t * output)
{
    if(object == NULL || output == NULL) return false;
    radar_state_t * state = lv_obj_get_user_data(object);
    if(state == NULL || state->timer == NULL) return false;
    output->node_count = state->count;
    output->updates = state->updates;
    output->angle_tenths = (uint16_t)(state->phase_ms * 3600U / MESHCORE_RADAR_REVOLUTION_MS);
    output->running = !lv_timer_get_paused(state->timer);
    output->contact_count = state->contact_count;
    output->track_count = tracks_shown(state);
    return true;
}

static bool utf8_valid(const char * text)
{
    for(const unsigned char * p = (const unsigned char *)text; *p;) {
        int extra = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : -1;
        if(extra < 0) return false;
        ++p;
        for(int k = 0; k < extra; ++k, ++p) if((*p & 0xC0) != 0x80) return false;
    }
    return true;
}

bool meshcore_radar_set_contacts(lv_obj_t * object, const meshcore_radar_contact_t * contacts, size_t count)
{
    if(object == NULL || count > MESHCORE_RADAR_MAX_CONTACTS || (count != 0 && contacts == NULL)) return false;
    radar_state_t * state = lv_obj_get_user_data(object);
    if(state == NULL) return false;
    for(size_t i = 0; i < count; ++i) {
        size_t a = strnlen(contacts[i].callsign, MESHCORE_RADAR_CALLSIGN_SIZE);
        size_t b = strnlen(contacts[i].name, MESHCORE_RADAR_NAME_SIZE);
        if(a == 0 || a == MESHCORE_RADAR_CALLSIGN_SIZE || b == 0 || b == MESHCORE_RADAR_NAME_SIZE ||
           !utf8_valid(contacts[i].name) || !utf8_valid(contacts[i].callsign)) {
            LV_LOG_WARN("Invalid radar contact");
            return false;
        }
    }
    if(count != 0) lv_memcpy(state->contacts, contacts, count * sizeof(*contacts));
    state->contact_count = count;
    lv_memzero(state->tracks, sizeof(state->tracks)); /* the old identities may be gone */
    state->spawn_in_ms = 150U;
    if(state->noise == 0) state->noise = 0x9E3779B9U ^ lv_tick_get();
    lv_obj_invalidate(object);
    return true;
}

bool meshcore_radar_track_snapshot(lv_obj_t * object, size_t index, meshcore_radar_track_snapshot_t * output)
{
    if(object == NULL || output == NULL) return false;
    radar_state_t * state = lv_obj_get_user_data(object);
    if(state == NULL) return false;
    for(size_t i = 0, n = 0; i < MESHCORE_RADAR_MAX_TRACKS; ++i) {
        if(!state->tracks[i].used || n++ != index) continue;
        output->contact = state->tracks[i].contact;
        output->x = state->tracks[i].x;
        output->y = state->tracks[i].y;
        output->age_ms = state->tracks[i].age_ms;
        output->life_ms = state->tracks[i].life_ms;
        output->opacity = track_opacity(state->tracks[i].age_ms, state->tracks[i].life_ms);
        return true;
    }
    return false;
}

static void decor_dot(uint8_t * pixels,float x,float y,float radius,lv_opa_t opacity)
{
    int32_t ix=(int32_t)x,iy=(int32_t)y;
    for(int32_t yy=iy-1;yy<=iy+1;++yy) {
        for(int32_t xx=ix-1;xx<=ix+1;++xx) {
            if(xx<0 || xx>=256 || yy<0 || yy>=256) continue;
            float dx=xx-x,dy=yy-y;
            float coverage=fmaxf(0,fminf(1,radius+.5f-sqrtf(dx*dx+dy*dy)));
            uint8_t value=(uint8_t)(opacity*coverage);
            pixels[yy*256+xx]=LV_MAX(pixels[yy*256+xx],value);
        }
    }
}
bool meshcore_radar_set_vector_style(lv_obj_t * radar,bool enabled)
{
    if(!radar) return false;
    radar_state_t * s=lv_obj_get_user_data(radar);if(!s) return false;
    if(enabled && !s->decor) {
        s->decor=lv_zalloc(256U*256U);
        if(!s->decor) {LV_LOG_ERROR("Cannot allocate Vector radar decoration");return false;}
        for(int32_t i=1;i<=3;++i) {
            float r=118*(i==1?.38f:i==2?.68f:1);
            for(int32_t a=0;a<360;a+=4) {
                float angle=a*.0174532925f;
                decor_dot(s->decor,128+r*cosf(angle),128+r*sinf(angle),.55f,i==3?45:80);
            }
        }
        for(int32_t k=0;k<270;++k) {
            float a=k*2.39996f,r=(11+sqrtf((float)k/270)*120)*118/125;
            decor_dot(s->decor,128+r*cosf(a),128+r*sinf(a),k%7==0?1.2f:.7f,(lv_opa_t)(20+(k%13)*8));
        }
        s->decor_image.header.magic=LV_IMAGE_HEADER_MAGIC;s->decor_image.header.cf=LV_COLOR_FORMAT_A8;
        s->decor_image.header.w=256;s->decor_image.header.h=256;s->decor_image.header.stride=256;
        s->decor_image.data=s->decor;s->decor_image.data_size=256U*256U;
    }
    s->vector_style=enabled;lv_obj_invalidate(radar);return true;
}

void meshcore_radar_set_opacity(lv_obj_t * radar,lv_opa_t opacity)
{
    if(!radar) return;
    radar_state_t * s=lv_obj_get_user_data(radar);if(!s || s->opacity==opacity) return;
    s->opacity=opacity;lv_obj_invalidate(radar);
}

bool meshcore_radar_set_plot(lv_obj_t * object, bool on, const meshcore_radar_plot_t * plots, size_t count,
                             const char * range, const char * note)
{
    if(object == NULL || count > MESHCORE_RADAR_MAX_PLOTS || (count != 0 && plots == NULL)) return false;
    radar_state_t * state = lv_obj_get_user_data(object);
    if(state == NULL) return false;
    if(range == NULL) range = "";
    if(note == NULL) note = "";
    if(strlen(range) >= sizeof(state->range) || strlen(note) >= sizeof(state->note) || !utf8_valid(note)) return false;
    for(size_t i = 0; i < count; ++i) {
        int32_t x = plots[i].x, y = plots[i].y;
        if(x * x + y * y > 1000 * 1000 + 2000 || strnlen(plots[i].name, MESHCORE_RADAR_NAME_SIZE) == MESHCORE_RADAR_NAME_SIZE ||
           strnlen(plots[i].detail, MESHCORE_RADAR_DETAIL_SIZE) == MESHCORE_RADAR_DETAIL_SIZE || !utf8_valid(plots[i].name) ||
           !utf8_valid(plots[i].detail)) {
            LV_LOG_WARN("Invalid radar plot");
            return false;
        }
    }
    if(!on) count = 0;
    bool same = state->plot_on == on && state->plot_count == count && strcmp(state->range, range) == 0 &&
                strcmp(state->note, note) == 0 && (count == 0 || memcmp(state->plots, plots, count * sizeof(*plots)) == 0);
    if(same) return true; /* no redraw: the still scope stays as it is */
    state->plot_on = on;
    state->plot_count = count;
    lv_memzero(state->plots, sizeof(state->plots));
    if(count != 0) lv_memcpy(state->plots, plots, count * sizeof(*plots));
    lv_strlcpy(state->range, range, sizeof(state->range));
    lv_strlcpy(state->note, note, sizeof(state->note));
    lv_obj_invalidate(object);
    return true;
}

bool meshcore_radar_plot_snapshot(lv_obj_t * object, meshcore_radar_plot_snapshot_t * output, meshcore_radar_plot_t * plots)
{
    if(object == NULL || output == NULL) return false;
    radar_state_t * state = lv_obj_get_user_data(object);
    if(state == NULL) return false;
    lv_memzero(output, sizeof(*output));
    output->on = state->plot_on;
    output->count = state->plot_count;
    for(size_t i = 0; i < state->plot_count; ++i) output->located += state->plots[i].located;
    lv_strlcpy(output->range, state->range, sizeof(output->range));
    lv_strlcpy(output->note, state->note, sizeof(output->note));
    if(plots != NULL && state->plot_count != 0) lv_memcpy(plots, state->plots, state->plot_count * sizeof(*plots));
    return true;
}
