#include "meshcore_home.h"
#include "meshcore_radar.h"
#include "meshcore_typography.h"
#include "meshcore_ui_common.h"
#include "meshcore_workspace.h"
#include "app/meshcore_geo.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define ROWS 4U
/* Network panel: owned by its info panel object, freed with it. */
typedef struct {
    lv_obj_t *values[ROWS];
    lv_obj_t *tag;       /* "SIMULATION" */
    lv_obj_t *advertise; /* shortcut on the last advert row */
    meshcore_model_t *model; /* borrowed, for the shortcut */
    meshcore_action_state_t shown; /* advert state applied to the shortcut */
    meshcore_action_state_t discovery_shown;
    lv_obj_t *radar;               /* SITREP: contacts shown after an advert or a discovery */
    bool compact;
    bool narrow; /* smaller screens (0.9.0): the shortcut as an icon, the age without its scope */
    /* ANNONCER animation: waves from the antenna and a sweep across the
     * button for HOME_ADVERT_SHOW_MS at least, then a flash. */
    lv_timer_t *anim;
    lv_obj_t *card; /* the network card: the waves are drawn over it */
    uint32_t anim_start, flash_start;
    bool animating, flashing, shortcut_busy;
    lv_timer_t *plot_timer; /* the radar follows the Tab5's own position too */
} panel_t;

#define HOME_ADVERT_SHOW_MS 1800U /* the radio sends an advert in a few ms: shown this long */
#define HOME_FLASH_MS 600U
#define HOME_FRAME_MS 33U
#define HOME_WAVE_MS 900U
#define HOME_WAVE_OUT 34 /* px the waves reach past the button */

lv_obj_t *meshcore_home_get_radar(lv_obj_t *home) { return meshcore_workspace_radar(home); }
void meshcore_home_set_active(lv_obj_t *home, bool active) { meshcore_workspace_set_active(home, active); }

static lv_obj_t *text(lv_obj_t *parent, const char *value, uint32_t color)
{
    lv_obj_t *obj = meshcore_ui_label(parent, value, meshcore_typography_mono(), color);
    if (obj)
        lv_obj_set_width(obj, LV_SIZE_CONTENT);
    return obj;
}
static void panel_deleted(lv_event_t *e)
{
    panel_t *p = lv_event_get_user_data(e);
    if (p != NULL && p->anim != NULL)
        lv_timer_delete(p->anim);
    if (p != NULL && p->plot_timer != NULL)
        lv_timer_delete(p->plot_timer);
    lv_free(p);
}
static panel_t *panel_of(lv_obj_t *home)
{
    lv_obj_t *body = home ? meshcore_workspace_body(home) : NULL;
    lv_obj_t *info = body ? lv_obj_get_child(body, 1) : NULL;
    return info ? lv_obj_get_user_data(info) : NULL;
}

void meshcore_home_format_age(uint32_t age_ms, char out[MESHCORE_HOME_TEXT_SIZE])
{
    uint32_t minutes = age_ms / 60000U;
    if (minutes == 0)
        snprintf(out, MESHCORE_HOME_TEXT_SIZE, "à l'instant");
    else if (minutes < 60U)
        snprintf(out, MESHCORE_HOME_TEXT_SIZE, "il y a %lu min", (unsigned long)minutes);
    else if (minutes < 24U * 60U)
        snprintf(out, MESHCORE_HOME_TEXT_SIZE, "il y a %lu h", (unsigned long)(minutes / 60U));
    else
        snprintf(out, MESHCORE_HOME_TEXT_SIZE, "il y a %lu j", (unsigned long)(minutes / (24U * 60U)));
}

void meshcore_home_network_texts(const meshcore_model_t *m, char out[4][MESHCORE_HOME_TEXT_SIZE])
{
    for (unsigned int i = 0; i < ROWS; ++i)
        snprintf(out[i], MESHCORE_HOME_TEXT_SIZE, "—");
    uint32_t now;
    if (m == NULL || !meshcore_model_now(m, &now))
        return;
    /* Nodes heard in the last hour, with the repeaters among them. */
    size_t heard = meshcore_model_heard_within(m, 3600000U, now);
    size_t repeaters = meshcore_model_heard_type_within(m, MESHCORE_NODE_REPEATER, 3600000U, now);
    if (heard == 0)
        snprintf(out[0], MESHCORE_HOME_TEXT_SIZE, "aucun");
    else if (repeaters == 0)
        snprintf(out[0], MESHCORE_HOME_TEXT_SIZE, "%u", (unsigned int)heard);
    else
        snprintf(out[0], MESHCORE_HOME_TEXT_SIZE, "%u dont %u répéteur%s", (unsigned int)heard,
                 (unsigned int)repeaters, repeaters > 1 ? "s" : "");
    /* Last packet received with signal data: RSSI, SNR and its age. */
    const meshcore_node_t *last = meshcore_model_last_signal(m);
    if (last != NULL) {
        int snr = last->snr_tenth_db;
        char age[16];
        uint32_t minutes = (now - last->last_heard_ms) / 60000U;
        if (minutes == 0)
            snprintf(age, sizeof(age), "< 1 min");
        else if (minutes < 60U)
            snprintf(age, sizeof(age), "%lu min", (unsigned long)minutes);
        else
            snprintf(age, sizeof(age), "%lu h", (unsigned long)(minutes / 60U));
        snprintf(out[1], MESHCORE_HOME_TEXT_SIZE, "%d dBm · %s%d.%d dB · %s", (int)last->rssi_dbm,
                 snr < 0 ? "-" : "", (snr < 0 ? -snr : snr) / 10, (snr < 0 ? -snr : snr) % 10, age);
    }
    unsigned int unread = meshcore_model_unread(m);
    if (unread == 0)
        snprintf(out[2], MESHCORE_HOME_TEXT_SIZE, "aucun");
    else
        snprintf(out[2], MESHCORE_HOME_TEXT_SIZE, "%u", unread);
    uint32_t advert;
    meshcore_advert_scope_t scope;
    meshcore_action_state_t state = meshcore_model_advert_state(m);
    if (state == MESHCORE_ACTION_QUEUED || state == MESHCORE_ACTION_RUNNING) {
        snprintf(out[3], MESHCORE_HOME_TEXT_SIZE, "en cours…");
    } else if (state == MESHCORE_ACTION_FAILED) {
        snprintf(out[3], MESHCORE_HOME_TEXT_SIZE, "échec");
    } else if (meshcore_model_self_advert(m, &advert)) {
        /* Short age, as on the last signal row: room for the shortcut. */
        char age[MESHCORE_HOME_TEXT_SIZE];
        uint32_t minutes = (now - advert) / 60000U;
        if (minutes == 0)
            snprintf(age, sizeof(age), "< 1 min");
        else if (minutes < 60U)
            snprintf(age, sizeof(age), "%lu min", (unsigned long)minutes);
        else if (minutes < 24U * 60U)
            snprintf(age, sizeof(age), "%lu h", (unsigned long)(minutes / 60U));
        else
            snprintf(age, sizeof(age), "%lu j", (unsigned long)(minutes / (24U * 60U)));
        if (meshcore_model_self_advert_scope(m, &scope))
            snprintf(out[3], MESHCORE_HOME_TEXT_SIZE, "%.40s · %s", age,
                     scope == MESHCORE_ADVERT_FLOOD ? "flood" : "0 saut");
        else
            snprintf(out[3], MESHCORE_HOME_TEXT_SIZE, "%s", age);
    } else {
        snprintf(out[3], MESHCORE_HOME_TEXT_SIZE, "jamais");
    }
}

/* SITREP tag of a node: type and a track number from its key, then its
 * name in capitals (or its key while unnamed), like a naval radar track. */
void meshcore_home_radar_contact(const meshcore_node_t *n, meshcore_radar_contact_t *out)
{
    static const char *const kinds[] = {"NODE", "CLT", "RPT", "ROOM", "SNS"};
    const char *kind = n->type >= MESHCORE_NODE_UNKNOWN && n->type <= MESHCORE_NODE_SENSOR ? kinds[n->type] : "NODE";
    uint32_t h = 2166136261U; /* FNV-1a of the key: close keys, distant numbers */
    for (size_t i = 0; i < MESHCORE_MODEL_KEY_PREFIX; ++i)
        h = (h ^ n->key[i]) * 16777619U;
    snprintf(out->callsign, sizeof(out->callsign), "%s-%04u", kind, (unsigned int)(h % 9000U + 1000U));
    if (n->name[0] == '\0') {
        snprintf(out->name, sizeof(out->name), "%02X%02X%02X", n->key[0], n->key[1], n->key[2]);
        return;
    }
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)n->name; *p != '\0' && o + 3 < sizeof(out->name); ++p) {
        unsigned char c = *p;
        if (c >= 'a' && c <= 'z')
            c = (unsigned char)(c - 'a' + 'A');
        else if (c == 0xC3 && p[1] >= 0xA0 && p[1] <= 0xBE && p[1] != 0xB7) { /* à..þ: Latin-1 capitals */
            out->name[o++] = (char)c;
            out->name[o++] = (char)(p[1] - 0x20);
            ++p;
            continue;
        } else if (c >= 0x80) { /* any other sequence: copied whole */
            size_t len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
            if (o + len >= sizeof(out->name))
                break;
            for (size_t k = 0; k < len && p[k] != '\0'; ++k)
                out->name[o++] = (char)p[k];
            p += len - 1;
            continue;
        }
        out->name[o++] = (char)c;
    }
    out->name[o] = '\0';
}

/* The nodes heard most recently, at most MESHCORE_RADAR_MAX_CONTACTS. */
static void show_contacts(panel_t *p, const meshcore_model_t *m)
{
    meshcore_radar_contact_t contacts[MESHCORE_RADAR_MAX_CONTACTS];
    bool taken[MESHCORE_MODEL_MAX_NODES] = {false};
    size_t count = 0, nodes = meshcore_model_node_count(m);
    while (count < MESHCORE_RADAR_MAX_CONTACTS) {
        size_t best = nodes;
        for (size_t i = 0; i < nodes; ++i)
            if (!taken[i] && (best == nodes || (int32_t)(meshcore_model_node(m, i)->last_heard_ms -
                                                         meshcore_model_node(m, best)->last_heard_ms) > 0))
                best = i;
        if (best == nodes)
            break;
        taken[best] = true;
        meshcore_home_radar_contact(meshcore_model_node(m, best), &contacts[count++]);
    }
    if (count > 0 && !meshcore_radar_set_contacts(p->radar, contacts, count))
        LV_LOG_WARN("SITREP contacts refused");
}

/* "2,3 KM", "850 M", "23 KM". */
static void distance_text(double m, char *out, size_t size)
{
    if (m < 1000.0)
        snprintf(out, size, "%ld M", lrint(m / 10.0) * 10L);
    else if (m < 10000.0) {
        long d = lrint(m / 100.0);
        snprintf(out, size, "%ld,%ld KM", d / 10L, d % 10L);
    } else
        snprintf(out, size, "%ld KM", lrint(m / 1000.0));
}

void meshcore_home_plot(const meshcore_model_t *m, const meshcore_map_position_t *own, meshcore_radar_plot_t *plots,
                        size_t *count, char range[16], char note[MESHCORE_RADAR_NOTE_SIZE])
{
    static const uint32_t steps[] = {500U, 1000U, 2000U, 5000U, 10000U, 20000U, 50000U, 100000U, 200000U, 500000U};
    *count = 0;
    range[0] = note[0] = '\0';
    if (m == NULL)
        return;
    bool here = own != NULL && (own->source == MESHCORE_MAP_POSITION_GPS || own->source == MESHCORE_MAP_POSITION_FIXED);
    /* The nodes heard most recently. */
    size_t pick[MESHCORE_RADAR_MAX_PLOTS], n = 0, nodes = meshcore_model_node_count(m);
    bool taken[MESHCORE_MODEL_MAX_NODES] = {false};
    while (n < MESHCORE_RADAR_MAX_PLOTS) {
        size_t best = nodes;
        for (size_t i = 0; i < nodes && i < MESHCORE_MODEL_MAX_NODES; ++i)
            if (!taken[i] && (best == nodes || (int32_t)(meshcore_model_node(m, i)->last_heard_ms -
                                                         meshcore_model_node(m, best)->last_heard_ms) > 0))
                best = i;
        if (best == nodes)
            break;
        taken[best] = true;
        pick[n++] = best;
    }
    /* Distances and bearings, and the range that holds the farthest. */
    double dist[MESHCORE_RADAR_MAX_PLOTS], bear[MESHCORE_RADAR_MAX_PLOTS], farthest = 0.0;
    bool located[MESHCORE_RADAR_MAX_PLOTS];
    size_t unknown = 0;
    for (size_t i = 0; i < n; ++i) {
        const meshcore_node_t *node = meshcore_model_node(m, pick[i]);
        meshcore_geo_point_t at = {node->latitude_e6 / 1e6, node->longitude_e6 / 1e6};
        located[i] = here && node->has_location && meshcore_geo_distance(own->point, at, &dist[i], &bear[i]) &&
                     dist[i] <= steps[sizeof(steps) / sizeof(steps[0]) - 1];
        if (located[i] && dist[i] > farthest)
            farthest = dist[i];
        unknown += !located[i];
    }
    /* The range holds three quarters of the located nodes (one far relay
     * would squeeze all the others into the centre); the farther ones sit
     * on the edge, their distance on their tag. */
    double sorted[MESHCORE_RADAR_MAX_PLOTS];
    size_t located_n = 0;
    for (size_t i = 0; i < n; ++i)
        if (located[i]) {
            size_t j = located_n++;
            while (j > 0 && sorted[j - 1] > dist[i]) {
                sorted[j] = sorted[j - 1];
                --j;
            }
            sorted[j] = dist[i];
        }
    if (located_n > 0)
        farthest = sorted[(located_n * 3 + 3) / 4 - 1];
    uint32_t r = steps[0];
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]) && farthest * 1.1 > r; ++i)
        r = steps[i];
    if (n - unknown > 0) {
        if (r < 1000U)
            snprintf(range, 16, "%u M", (unsigned)r);
        else
            snprintf(range, 16, "%u KM", (unsigned)(r / 1000U));
    }
    size_t k = 0;
    for (size_t i = 0; i < n; ++i) {
        meshcore_radar_plot_t *pl = &plots[i];
        memset(pl, 0, sizeof(*pl));
        meshcore_radar_contact_t tag;
        meshcore_home_radar_contact(meshcore_model_node(m, pick[i]), &tag);
        snprintf(pl->name, sizeof(pl->name), "%s", tag.name);
        double angle, frac;
        if (located[i]) {
            angle = bear[i];
            frac = dist[i] / r;
            char d[24];
            distance_text(dist[i], d, sizeof(d));
            snprintf(pl->detail, sizeof(pl->detail), "%s • %03ld°", d, lrint(bear[i]) % 360L);
            pl->located = true;
        } else { /* on the edge, spread from the lower left */
            angle = 210.0 + 360.0 * (double)k++ / (double)unknown;
            frac = 1.0;
            snprintf(pl->detail, sizeof(pl->detail), "%s", here ? "POS. INCONNUE" : "POSITION ?");
        }
        if (frac > 1.0)
            frac = 1.0;
        /* North up, x east, y down; steps of 5/1000 so GPS jitter does not redraw. */
        double rad = angle * 3.14159265358979323846 / 180.0;
        pl->x = (int16_t)(lrint(sin(rad) * frac * 200.0) * 5L);
        pl->y = (int16_t)(lrint(-cos(rad) * frac * 200.0) * 5L);
    }
    *count = n;
    if (n == 0)
        snprintf(note, MESHCORE_RADAR_NOTE_SIZE, "AUCUN NŒUD ENTENDU");
    else if (!here)
        snprintf(note, MESHCORE_RADAR_NOTE_SIZE, "POSITION DE LA TAB5 INCONNUE (GPS OU FIXE)");
    else if (unknown == n)
        snprintf(note, MESHCORE_RADAR_NOTE_SIZE, "AUCUN NŒUD N'ANNONCE SA POSITION");
}

static void plot_refresh(panel_t *p)
{
    if (p->radar == NULL)
        return;
    if (p->model == NULL) {
        meshcore_radar_set_plot(p->radar, false, NULL, 0, NULL, NULL);
        return;
    }
    meshcore_map_position_t own;
    meshcore_map_position(&own);
    meshcore_radar_plot_t plots[MESHCORE_RADAR_MAX_PLOTS];
    size_t count;
    char range[16], note[MESHCORE_RADAR_NOTE_SIZE];
    meshcore_home_plot(p->model, &own, plots, &count, range, note);
    if (!meshcore_radar_set_plot(p->radar, true, plots, count, range, note))
        LV_LOG_WARN("radar plot refused");
}

static void plot_tick(lv_timer_t *t)
{
    panel_t *p = lv_timer_get_user_data(t);
    if (p->radar != NULL && lv_obj_is_visible(p->radar))
        plot_refresh(p);
}

/* The ANNONCER shortcut lit while an advert is on air or shown as such. */
static void style_shortcut(panel_t *p, bool busy)
{
    if (p->advertise == NULL || busy == p->shortcut_busy)
        return;
    p->shortcut_busy = busy;
    lv_obj_set_style_border_color(p->advertise, lv_color_hex(busy ? 0xE2CCFF : 0x9A6BE8), 0);
    lv_obj_set_style_bg_color(p->advertise, lv_color_hex(busy ? 0x2C1A4C : 0x1B1230), 0);
    lv_label_set_text(lv_obj_get_child(p->advertise, 0), p->compact || p->narrow ? LV_SYMBOL_WIFI
                                                         : busy      ? LV_SYMBOL_WIFI " EN COURS…"
                                                                     : LV_SYMBOL_WIFI " ANNONCER");
}

/* Area the waves and pulses may cover around the button. */
static void shortcut_reach(const panel_t *p, lv_area_t *out)
{
    lv_obj_get_coords(p->advertise, out);
    int32_t g = p->compact ? 14 : HOME_WAVE_OUT;
    out->x1 -= g;
    out->y1 -= g;
    out->x2 += g;
    out->y2 += g;
}

/* Frames of the animation: the button and the waves around it. */
static void shortcut_tick(lv_timer_t *t)
{
    panel_t *p = lv_timer_get_user_data(t);
    meshcore_action_state_t st = p->model ? meshcore_model_advert_state(p->model) : MESHCORE_ACTION_IDLE;
    bool on_air = st == MESHCORE_ACTION_QUEUED || st == MESHCORE_ACTION_RUNNING;
    if (p->animating && lv_tick_elaps(p->anim_start) >= HOME_ADVERT_SHOW_MS && !on_air) {
        p->animating = false;
        p->flashing = st != MESHCORE_ACTION_FAILED; /* sent: one flash; failed: none */
        p->flash_start = lv_tick_get();
        style_shortcut(p, false);
    }
    if (p->flashing && lv_tick_elaps(p->flash_start) >= HOME_FLASH_MS)
        p->flashing = false;
    lv_area_t reach;
    shortcut_reach(p, &reach);
    lv_obj_invalidate_area(p->card, &reach);
    lv_obj_invalidate(p->advertise);
    if (!p->animating && !p->flashing) {
        p->anim = NULL;
        lv_timer_delete(t);
    }
}

static void wave(lv_layer_t *layer, int32_t cx, int32_t cy, int32_t r, lv_opa_t opa, int32_t start, int32_t end)
{
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.center = (lv_point_t){cx, cy};
    d.radius = (uint16_t)r;
    d.start_angle = start;
    d.end_angle = end;
    d.width = 2;
    d.rounded = 1;
    d.color = lv_color_hex(0xE2CCFF);
    d.opa = opa;
    lv_draw_arc(layer, &d);
}

/* In the button, under its label: the sweep with a bright edge, then the
 * flash. */
static void draw_shortcut(lv_event_t *e)
{
    panel_t *p = lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (layer == NULL || (!p->animating && !p->flashing))
        return;
    lv_area_t a;
    lv_obj_get_coords(p->advertise, &a);
    lv_draw_rect_dsc_t d;
    if (p->flashing) {
        uint32_t el = lv_tick_elaps(p->flash_start);
        lv_draw_rect_dsc_init(&d);
        d.radius = 6;
        d.bg_color = lv_color_hex(0xD9B8FF);
        d.bg_opa = (lv_opa_t)(el >= HOME_FLASH_MS ? 0 : (HOME_FLASH_MS - el) * 150U / HOME_FLASH_MS);
        lv_draw_rect(layer, &d, &a);
        return;
    }
    uint32_t el = lv_tick_elaps(p->anim_start);
    int32_t w = lv_area_get_width(&a) - 2;
    int32_t fill = el >= HOME_ADVERT_SHOW_MS ? w : w * (int32_t)el / (int32_t)HOME_ADVERT_SHOW_MS;
    if (fill <= 1)
        return;
    lv_draw_rect_dsc_init(&d);
    d.radius = 5;
    d.bg_opa = LV_OPA_COVER;
    d.bg_grad.dir = LV_GRAD_DIR_HOR;
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0].color = lv_color_hex(0x9A6BE8);
    d.bg_grad.stops[0].opa = 20;
    d.bg_grad.stops[0].frac = 0;
    d.bg_grad.stops[1].color = lv_color_hex(0xB58CF0);
    d.bg_grad.stops[1].opa = 120;
    d.bg_grad.stops[1].frac = 255;
    lv_area_t f = {a.x1 + 1, a.y1 + 1, a.x1 + fill, a.y2 - 1};
    lv_draw_rect(layer, &d, &f);
    lv_draw_rect_dsc_init(&d);
    d.radius = 1;
    d.bg_color = lv_color_hex(0xF2E6FF);
    d.bg_opa = 230;
    lv_area_t edge = {a.x1 + fill - 1, a.y1 + 2, a.x1 + fill, a.y2 - 2};
    lv_draw_rect(layer, &d, &edge);
}

/* Over the network card, around the button (its row would clip them): the
 * outline swelling and fading, and waves leaving the antenna. */
static void draw_shortcut_waves(lv_event_t *e)
{
    panel_t *p = lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (layer == NULL || !p->animating || p->advertise == NULL)
        return;
    lv_area_t a;
    lv_obj_get_coords(p->advertise, &a);
    uint32_t el = lv_tick_elaps(p->anim_start);
    lv_draw_rect_dsc_t d;
    int32_t grow = p->compact ? 10 : 18;
    for (uint32_t k = 0; k < 2; ++k) {
        uint32_t t = (el % HOME_WAVE_MS + k * HOME_WAVE_MS / 2) % HOME_WAVE_MS;
        int32_t g = 1 + (int32_t)(t * (uint32_t)grow / HOME_WAVE_MS);
        lv_draw_rect_dsc_init(&d);
        d.bg_opa = LV_OPA_TRANSP;
        d.radius = 6 + g;
        d.border_width = 2;
        d.border_color = lv_color_hex(0xC99AFF);
        d.border_opa = (lv_opa_t)((HOME_WAVE_MS - t) * 200U / HOME_WAVE_MS);
        lv_area_t o = {a.x1 - g, a.y1 - g, a.x2 + g, a.y2 + g};
        lv_draw_rect(layer, &d, &o);
    }
    int32_t cx = p->compact ? (a.x1 + a.x2) / 2 : a.x1 + 15, cy = (a.y1 + a.y2) / 2;
    int32_t reach = lv_area_get_height(&a) / 2 + (p->compact ? 12 : HOME_WAVE_OUT - 2);
    for (uint32_t k = 0; k < 3; ++k) {
        uint32_t t = (el % HOME_WAVE_MS + k * HOME_WAVE_MS / 3) % HOME_WAVE_MS;
        int32_t r = 3 + (int32_t)(t * (uint32_t)reach / HOME_WAVE_MS);
        lv_opa_t opa = (lv_opa_t)((HOME_WAVE_MS - t) * 230U / HOME_WAVE_MS);
        wave(layer, cx, cy, r, opa, 120, 240); /* to the left, clear of the word */
    }
}

void meshcore_home_update(lv_obj_t *home, const meshcore_model_t *model)
{
    panel_t *p = panel_of(home);
    if (!p)
        return;
    char texts[ROWS][MESHCORE_HOME_TEXT_SIZE];
    meshcore_home_network_texts(model, texts);
    if (p->compact || p->narrow) { /* narrow row: the age only, without the advert scope */
        char *scope = strstr(texts[ROWS - 1U], " · ");
        if (scope != NULL)
            *scope = '\0';
    }
    for (unsigned int i = 0; i < ROWS; ++i)
        if (strcmp(lv_label_get_text(p->values[i]), texts[i]) != 0)
            lv_label_set_text(p->values[i], texts[i]); /* copied by LVGL */
    /* Unread messages stand out in the accent colour. Restyle only on change:
     * setting a style always redraws, and the model notifies often. */
    lv_color_t accent = lv_color_hex(model && meshcore_model_unread(model) ? 0xC99AFF : 0xDECAFF);
    if (!lv_color_eq(lv_obj_get_style_text_color(p->values[2], 0), accent))
        lv_obj_set_style_text_color(p->values[2], accent, 0);
    bool hidden = !meshcore_model_is_simulated(model);
    if (lv_obj_is_hidden(p->tag) != hidden)
        lv_obj_set_hidden(p->tag, hidden);
    /* Advert shortcut: lit while the advert is on air, restyled on change. */
    meshcore_action_state_t state = meshcore_model_advert_state(model);
    bool busy = state == MESHCORE_ACTION_QUEUED || state == MESHCORE_ACTION_RUNNING;
    /* SITREP: an advert sent or a discovery completed puts the nodes known
     * on the radar, as contacts appearing one after another. */
    meshcore_action_state_t found = meshcore_model_discovery_state(model);
    bool was_busy = p->shown == MESHCORE_ACTION_QUEUED || p->shown == MESHCORE_ACTION_RUNNING;
    bool was_finding = p->discovery_shown == MESHCORE_ACTION_QUEUED || p->discovery_shown == MESHCORE_ACTION_RUNNING;
    if (model != NULL && ((was_busy && state == MESHCORE_ACTION_IDLE) || (was_finding && found == MESHCORE_ACTION_IDLE)))
        show_contacts(p, model);
    p->discovery_shown = found;
    p->shown = state;
    plot_refresh(p);
    style_shortcut(p, busy || p->animating);
    lv_obj_set_state(p->advertise, LV_STATE_DISABLED, /* on air: only with the module connected */
                     model == NULL || p->model == NULL || meshcore_model_link(model) != MESHCORE_LINK_CONNECTED);
}

bool meshcore_home_bind_model(lv_obj_t *home, meshcore_model_t *model)
{
    panel_t *p = panel_of(home);
    if (!p)
        return false;
    if (model != p->model)
        meshcore_radar_set_contacts(p->radar, NULL, 0); /* another network: no old contacts */
    p->model = model;
    if (model == NULL)
        plot_refresh(p); /* back to the illustrative scope */
    meshcore_home_update(home, model);
    return true;
}

/* Zero-hop: the protocol default, direct range only. Flood is offered by a
 * long press on ADVERTISE in Contacts. */
static void advertise_clicked(lv_event_t *e)
{
    panel_t *p = lv_event_get_user_data(e);
    if (p->model == NULL)
        return;
    if (!meshcore_model_request_advert(p->model, MESHCORE_ADVERT_ZERO_HOP)) {
        LV_LOG_INFO("Advert already queued or running");
        return;
    }
    p->animating = true;
    p->flashing = false;
    p->anim_start = lv_tick_get();
    style_shortcut(p, true);
    if (p->anim == NULL)
        p->anim = lv_timer_create(shortcut_tick, HOME_FRAME_MS, p);
    lv_obj_invalidate(p->advertise);
}
static void module(lv_obj_t *obj)
{
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(0x292336), 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(0x080810), 0);
    lv_obj_set_style_bg_opa(obj, 112, 0);
}
lv_obj_t *meshcore_home_create(lv_obj_t *parent)
{
    if (parent == NULL) {
        LV_LOG_ERROR("Home requires a live parent");
        return NULL;
    }
    lv_obj_t *home = meshcore_workspace_create(parent, 0);
    if (!home)
        return NULL;
    bool compact = meshcore_ui_compact(home);
    lv_obj_t *body = meshcore_workspace_body(home);
    lv_obj_set_flex_flow(body, compact ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(body, compact ? 8 : 21, 0);
    lv_obj_t *radar = meshcore_radar_create(body);
    if (!radar)
        goto fail;
    meshcore_workspace_set_radar(home, radar);
    if (meshcore_home_get_radar(home) != radar)
        goto fail;
    if(!meshcore_radar_set_vector_style(radar, true)) goto fail;
    module(radar);
    lv_obj_set_size(radar, compact ? lv_pct(100) : 0, compact ? 0 : lv_pct(100));
    lv_obj_set_flex_grow(radar, compact ? 1 : 155);
    lv_obj_t *heading =
        text(radar, compact ? "[ SITREP ]" : "[ SITREP / LIVE VISUALIZATION ]", 0xB7A3CF);
    lv_obj_t *period = text(radar, "REV / 12.0s", 0x827497);
    if (!heading || !period)
        goto fail;
    lv_obj_align(heading, LV_ALIGN_TOP_LEFT, compact ? 8 : 22, compact ? 8 : 20);
    lv_obj_align(period, LV_ALIGN_TOP_RIGHT, -22, 20);
    lv_obj_set_hidden(period, compact);
    lv_obj_t *info = meshcore_ui_panel(body);
    if (!info)
        goto fail;
    module(info);
    lv_obj_set_size(info, compact ? lv_pct(100) : 0, compact ? 94 : lv_pct(100));
    if (!compact)
        lv_obj_set_flex_grow(info, 100);
    panel_t *panel = lv_zalloc(sizeof(*panel));
    if (!panel)
        goto fail;
    lv_obj_set_user_data(info, panel);
    if (lv_obj_add_event_cb(info, panel_deleted, LV_EVENT_DELETE, panel) == NULL) {
        lv_obj_set_user_data(info, NULL);
        lv_free(panel);
        goto fail;
    }
    lv_obj_t *title = text(info, "RÉSEAU", 0xB7A3CF), *demo = text(info, "SIMULATION", 0x827497);
    if (!title || !demo)
        goto fail;
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 14, compact ? 7 : 13);
    lv_obj_align(demo, LV_ALIGN_TOP_RIGHT, -14, compact ? 7 : 13);
    lv_obj_t *stack = meshcore_ui_panel(info);
    if (!stack)
        goto fail;
    lv_obj_set_size(stack, lv_pct(88), compact ? 64 : lv_pct(60));
    lv_obj_align(stack, LV_ALIGN_TOP_MID, 0, compact ? 25 : lv_pct(25));
    lv_obj_set_flex_flow(stack, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(stack, compact ? 1 : 8, 0);
    panel->tag = demo;
    lv_obj_set_hidden(demo, true);
    static const char *const names[ROWS] = {"NŒUDS ENTENDUS · 1 H", "DERNIER SIGNAL", "MESSAGES NON LUS",
                                            "DERNIÈRE ANNONCE"};
    /* Under 1200 px (smaller screens, 0.9.0): short names, room for the values. */
    static const char *const short_names[ROWS] = {"NŒUDS · 1 H", "SIGNAL", "NON LUS", "ANNONCE"};
    lv_display_t *shown_on = lv_obj_get_display(home);
    bool short_rows = !compact && shown_on != NULL && lv_display_get_horizontal_resolution(shown_on) < 1200;
    for (unsigned int i = 0; i < ROWS; ++i) {
        lv_obj_t *row = meshcore_ui_panel(stack);
        if (!row)
            goto fail;
        lv_obj_set_size(row, lv_pct(100), compact ? 15 : 24);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0x302536), 0);
        lv_obj_t *name = text(row, short_rows ? short_names[i] : names[i], 0xB0A4BD);
        /* The last advert row holds the value and the ANNONCER shortcut. */
        lv_obj_t *holder = i == ROWS - 1U ? meshcore_ui_panel(row) : row;
        lv_obj_t *val = holder ? text(holder, "—", 0xDECAFF) : NULL;
        if (!name || !val)
            goto fail;
        panel->values[i] = val;
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);
        if (holder == row) {
            lv_obj_align(val, LV_ALIGN_RIGHT_MID, 0, 0);
            continue;
        }
        lv_obj_set_size(holder, LV_SIZE_CONTENT, lv_pct(100));
        lv_obj_set_flex_flow(holder, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(holder, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(holder, compact ? 4 : 10, 0);
        lv_obj_align(holder, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_t *button = lv_obj_create(holder);
        lv_obj_t *label = button ? lv_label_create(button) : NULL;
        if (!label || !lv_obj_add_event_cb(button, advertise_clicked, LV_EVENT_CLICKED, panel) ||
            !lv_obj_add_event_cb(button, draw_shortcut, LV_EVENT_DRAW_MAIN_END, panel) ||
            !lv_obj_add_event_cb(info, draw_shortcut_waves, LV_EVENT_DRAW_POST, panel))
            goto fail;
        meshcore_ui_surface(button);
        lv_obj_set_clickable(button, true);
        lv_obj_set_size(button, LV_SIZE_CONTENT, compact ? 14 : 22);
        lv_obj_set_ext_click_area(button, compact ? 6 : 10); /* finger-sized target */
        lv_obj_set_style_pad_hor(button, compact ? 4 : 9, 0);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_border_width(button, 1, 0);
        lv_obj_set_style_border_color(button, lv_color_hex(0x9A6BE8), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x1B1230), 0);
        lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x5B31A8), LV_STATE_PRESSED);
        lv_obj_set_style_opa(button, 110, LV_STATE_DISABLED);
        /* Compact layout: the antenna icon alone, the word does not fit. */
        lv_display_t *d = lv_obj_get_display(home);
        bool narrow = !compact && d != NULL && lv_display_get_horizontal_resolution(d) < 1200;
        lv_label_set_text(label, compact || narrow ? LV_SYMBOL_WIFI : LV_SYMBOL_WIFI " ANNONCER");
        panel->narrow = narrow;
        lv_obj_set_style_text_font(label, meshcore_typography_status(), 0);
        lv_obj_set_style_text_color(label, lv_color_hex(0xE2CCFF), 0);
        lv_obj_center(label);
        panel->advertise = button;
        panel->card = info;
        panel->shown = MESHCORE_ACTION_IDLE;
        panel->discovery_shown = MESHCORE_ACTION_IDLE;
        panel->radar = radar;
        panel->compact = compact;
        if ((panel->plot_timer = lv_timer_create(plot_tick, MESHCORE_HOME_PLOT_EVERY_MS, panel)) == NULL)
            goto fail;
        lv_obj_set_state(button, LV_STATE_DISABLED, true);
    }
    lv_obj_update_layout(home);
    return home;
fail:
    LV_LOG_ERROR("Cannot assemble Vector dashboard");
    lv_obj_delete(home);
    return NULL;
}
