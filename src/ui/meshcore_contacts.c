#include "meshcore_contacts.h"
#include "meshcore_motion.h"
#include "app/meshcore_channel.h"
#include "meshcore_home.h"
#include "meshcore_node_sheet.h"
#include "meshcore_scanner.h"
#include "meshcore_share.h"
#include "meshcore_typography.h"
#include "meshcore_overlay.h"
#include "meshcore_ui_common.h"
#include "meshcore_workspace.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Animation timing. */
#define FRAME_MS 33U        /* while an action runs or flashes */
#define BREATH_MS 120U      /* idle breathing of the icons, small area only */
#define RING_PERIOD_MS 1500U
#define WAVE_PERIOD_MS 1100U
#define FLASH_MS 900U
#define BREATH_PERIOD_MS 2400U
/* Progress inside the button, a sweep with a bright leading edge: 90 % of
 * the width at the expected duration, then slowly to the full width at
 * PROGRESS_CAP_MS at most; the end of the action completes it in
 * PROGRESS_FINISH_MS, a failure fades it out in pink. No figure is shown:
 * MeshCore reports no real progress. */
#define DISCOVER_EXPECTED_MS 3000U /* listening window of a discovery */
#define ADVERT_EXPECTED_MS 1800U
/* An advert leaves the real radio in a few tens of milliseconds: the
 * animation would not be seen (0.6.3 on the Tab5). It is shown for this
 * long at least, as a discovery is (3 s of listening). */
#define ADVERT_SHOW_MS 1800U
#define PROGRESS_CAP_MS 7000U
#define PROGRESS_FINISH_MS 250U
#define PROGRESS_FADE_MS 600U

enum { DISCOVER, ADVERTISE, BUTTONS };

typedef enum { PROGRESS_OFF, PROGRESS_RUNNING, PROGRESS_FINISHING, PROGRESS_FAILING } progress_phase_t;

typedef struct {
    lv_obj_t *button;
    meshcore_action_state_t shown;  /* state last applied to the style */
    uint32_t flash_start;           /* lv_tick of the last success */
    bool flashing;
    progress_phase_t progress;
    uint32_t progress_start;        /* lv_tick: action started, or its end */
    uint16_t progress_from;         /* permille when it ended */
    uint32_t hold_start;            /* lv_tick: shown as running until ADVERT_SHOW_MS after it */
    bool holding;
} action_button_t;

/* Card order on the Contacts page: CLIENTS, RÉPÉTEURS, ROOMS. */
static const meshcore_node_type_t card_types[3] = {MESHCORE_NODE_CHAT, MESHCORE_NODE_REPEATER, MESHCORE_NODE_ROOM};

typedef struct {
    /* Buttons in the workspace header; strip and list in the body; the
     * advert menu and its scrim on the workspace itself (under the button). */
    lv_obj_t *workspace, *frame, *list, *status[BUTTONS], *dots[BUTTONS], *scrim, *menu;
    lv_obj_t *qr_button, *share; /* "MON QR" in the strip, its card on the workspace */
    lv_obj_t *scan_button, *scanner; /* "SCANNER" next to it, the viewfinder card */
    lv_obj_t *node_sheet;            /* sheet of a repeater or a sensor */
    uint8_t row_keys[MESHCORE_MODEL_MAX_NODES][MESHCORE_MODEL_KEY_PREFIX]; /* node of each row */
    uint8_t touched[MESHCORE_MODEL_KEY_PREFIX]; /* row touched, handled outside its event */
    meshcore_contacts_open_t open_cb;
    void *open_data;
    action_button_t actions[BUTTONS];
    int filter; /* index in card_types, -1 for every node */
    meshcore_model_t *model; /* borrowed */
    lv_timer_t *timer;       /* animations; paused when nothing moves */
    uint32_t signature, last_breath;
    size_t rows, in_range;
    bool compact, menu_open;
} contacts_t;

static contacts_t *state(lv_obj_t *contacts) { return contacts ? lv_obj_get_user_data(contacts) : NULL; }

/* ---- Texts ---------------------------------------------------------------- */

static bool age_of(const meshcore_model_t *m, uint32_t then, char out[MESHCORE_HOME_TEXT_SIZE])
{
    uint32_t now = 0;
    if (!meshcore_model_now(m, &now))
        return false;
    meshcore_home_format_age((int32_t)(now - then) < 0 ? 0U : now - then, out);
    return true;
}

void meshcore_contacts_discovery_text(const meshcore_model_t *m, char out[MESHCORE_CONTACTS_TEXT_SIZE])
{
    size_t n = meshcore_model_discovered_count(m);
    uint32_t started = 0;
    char age[MESHCORE_HOME_TEXT_SIZE];
    switch (meshcore_model_discovery_state(m)) {
    case MESHCORE_ACTION_QUEUED:
    case MESHCORE_ACTION_RUNNING:
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "Découverte en cours… %u réponse%s", (unsigned int)n,
                 n > 1 ? "s" : "");
        return;
    case MESHCORE_ACTION_FAILED:
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "Découverte impossible : vérifie le module radio");
        return;
    case MESHCORE_ACTION_IDLE:
        break;
    }
    if (!meshcore_model_discovery_done(m, &started))
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "Discover : cherche les nœuds à portée directe");
    else if (age_of(m, started, age))
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "%u nœud%s à portée directe • %s", (unsigned int)n,
                 n > 1 ? "s" : "", age);
    else
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "%u nœud%s à portée directe", (unsigned int)n, n > 1 ? "s" : "");
}

void meshcore_contacts_advert_text(const meshcore_model_t *m, char out[MESHCORE_CONTACTS_TEXT_SIZE])
{
    meshcore_advert_scope_t scope = MESHCORE_ADVERT_ZERO_HOP;
    bool scoped = meshcore_model_self_advert_scope(m, &scope);
    uint32_t when = 0;
    char age[MESHCORE_HOME_TEXT_SIZE];
    switch (meshcore_model_advert_state(m)) {
    case MESHCORE_ACTION_QUEUED:
    case MESHCORE_ACTION_RUNNING:
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "Annonce en cours…");
        return;
    case MESHCORE_ACTION_FAILED:
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "Annonce impossible : vérifie le module radio");
        return;
    case MESHCORE_ACTION_IDLE:
        break;
    }
    if (!meshcore_model_self_advert(m, &when) || !age_of(m, when, age))
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "Advertise : annonce ce nœud (appui long : flood)");
    else if (scoped)
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "Dernière annonce %s • %s", age,
                 scope == MESHCORE_ADVERT_FLOOD ? "flood" : "0 saut");
    else
        snprintf(out, MESHCORE_CONTACTS_TEXT_SIZE, "Dernière annonce %s", age);
}

/* ---- Small helpers -------------------------------------------------------- */

static lv_obj_t *text(lv_obj_t *parent, const char *value, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    if (label == NULL)
        return NULL;
    lv_label_set_text(label, value);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

static lv_obj_t *box(lv_obj_t *parent, bool clickable)
{
    lv_obj_t *obj = lv_obj_create(parent);
    if (obj == NULL)
        return NULL;
    meshcore_ui_surface(obj);
    lv_obj_set_clickable(obj, clickable);
    if (clickable)
        lv_obj_set_scroll_on_focus(obj, false);
    return obj;
}

static uint32_t hash(uint32_t h, const void *data, size_t size)
{
    const unsigned char *p = data;
    for (size_t i = 0; i < size; ++i)
        h = (h ^ p[i]) * 16777619U;
    return h;
}

static bool busy(meshcore_action_state_t s) { return s == MESHCORE_ACTION_QUEUED || s == MESHCORE_ACTION_RUNNING; }

/* The state shown: the model's, or still running while an advert is held on
 * screen (unless it failed). */
static meshcore_action_state_t action_state(const contacts_t *s, int which)
{
    meshcore_action_state_t st =
        which == DISCOVER ? meshcore_model_discovery_state(s->model) : meshcore_model_advert_state(s->model);
    const action_button_t *b = &s->actions[which];
    if (b->holding && st != MESHCORE_ACTION_FAILED && lv_tick_elaps(b->hold_start) < ADVERT_SHOW_MS)
        return MESHCORE_ACTION_RUNNING;
    return st;
}

/* ---- Animated buttons ------------------------------------------------------ */

/* Phase in [0, 256) of a looping animation. */
static uint32_t phase(uint32_t period) { return (lv_tick_get() % period) * 256U / period; }

static void ring(lv_layer_t *layer, int32_t cx, int32_t cy, int32_t r, int32_t width, uint32_t color, lv_opa_t opa,
                 int32_t start, int32_t end)
{
    if (r <= 0 || opa == 0)
        return;
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.center = (lv_point_t){cx, cy};
    d.radius = (uint16_t)r;
    d.start_angle = start;
    d.end_angle = end;
    d.width = width;
    d.color = lv_color_hex(color);
    d.opa = opa;
    d.rounded = 1;
    lv_draw_arc(layer, &d);
}

static void dot(lv_layer_t *layer, int32_t cx, int32_t cy, int32_t r, uint32_t color, lv_opa_t opa)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(color);
    d.bg_opa = opa;
    lv_area_t a = {cx - r, cy - r, cx + r, cy + r};
    lv_draw_rect(layer, &d, &a);
}

/* Icon centre: left of the label, or the middle of an icon-only button
 * (compact layout, where the labels do not fit). */
static void icon_center(lv_obj_t *button, bool compact, int32_t *cx, int32_t *cy)
{
    lv_area_t a;
    lv_obj_get_coords(button, &a);
    *cx = compact ? (a.x1 + a.x2) / 2 : a.x1 + 28;
    *cy = (a.y1 + a.y2) / 2;
}

/* Progress while running, in permille: 900 at the expected duration, then
 * slowly up to 1000 at PROGRESS_CAP_MS. */
static uint16_t running_permille(uint32_t elapsed, uint32_t expected)
{
    if (elapsed <= expected)
        return (uint16_t)(900U * elapsed / expected);
    if (elapsed >= PROGRESS_CAP_MS)
        return 1000;
    return (uint16_t)(900U + 100U * (elapsed - expected) / (PROGRESS_CAP_MS - expected));
}

/* Current progress of a button, in permille (0 when none). */
static uint16_t progress_of(const action_button_t *b, int which)
{
    uint32_t elapsed = lv_tick_elaps(b->progress_start);
    switch (b->progress) {
    case PROGRESS_RUNNING:
        return running_permille(elapsed, which == DISCOVER ? DISCOVER_EXPECTED_MS : ADVERT_EXPECTED_MS);
    case PROGRESS_FINISHING:
        return elapsed >= PROGRESS_FINISH_MS
                   ? 1000
                   : (uint16_t)(b->progress_from + (1000U - b->progress_from) * elapsed / PROGRESS_FINISH_MS);
    case PROGRESS_FAILING:
        return b->progress_from;
    case PROGRESS_OFF:
        break;
    }
    return 0;
}

/* Sweep from the left, denser towards its leading edge, which is a thin
 * bright line with a soft glow: a scan, without any figure. */
static void draw_progress(lv_layer_t *layer, lv_obj_t *button, const action_button_t *b, int which)
{
    uint16_t permille = progress_of(b, which);
    if (b->progress == PROGRESS_OFF || permille == 0)
        return;
    lv_opa_t fade = LV_OPA_COVER;
    if (b->progress == PROGRESS_FAILING) {
        uint32_t elapsed = lv_tick_elaps(b->progress_start);
        fade = elapsed >= PROGRESS_FADE_MS ? 0 : (lv_opa_t)(255U - 255U * elapsed / PROGRESS_FADE_MS);
    }
    if (fade == 0)
        return;
    bool failed = b->progress == PROGRESS_FAILING;
    lv_area_t a;
    lv_obj_get_coords(button, &a);
    int32_t width = (lv_area_get_width(&a) - 2) * permille / 1000;
    if (width < 2)
        return;
    lv_color_t tint = lv_color_hex(failed ? 0xFF9AA6 : 0x9A6BE8);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = 9;
    d.bg_opa = LV_OPA_COVER;
    d.bg_grad.dir = LV_GRAD_DIR_HOR;
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0].color = tint;
    d.bg_grad.stops[0].opa = (lv_opa_t)(10U * fade / 255U);
    d.bg_grad.stops[0].frac = 0;
    d.bg_grad.stops[1].color = tint;
    d.bg_grad.stops[1].opa = (lv_opa_t)(78U * fade / 255U);
    d.bg_grad.stops[1].frac = 255;
    lv_area_t fill = {a.x1 + 1, a.y1 + 1, a.x1 + width, a.y2 - 1};
    lv_draw_rect(layer, &d, &fill);
    if (permille >= 1000 && b->progress != PROGRESS_FAILING)
        return; /* full: no edge left to show */
    int32_t edge = a.x1 + width;
    lv_draw_rect_dsc_init(&d);
    d.radius = 4;
    d.bg_color = lv_color_hex(failed ? 0xFF9AA6 : 0xC99AFF);
    d.bg_opa = (lv_opa_t)(55U * fade / 255U); /* glow */
    lv_area_t glow = {edge - 5, a.y1 + 3, edge + 3, a.y2 - 3};
    lv_draw_rect(layer, &d, &glow);
    d.radius = 1;
    d.bg_color = lv_color_hex(failed ? 0xFFD2D8 : 0xF2E6FF);
    d.bg_opa = (lv_opa_t)(235U * fade / 255U); /* the line */
    lv_area_t line = {edge - 1, a.y1 + 5, edge, a.y2 - 5};
    lv_draw_rect(layer, &d, &line);
}

/* Idle icons breathe slowly; running ones move: sonar rings for DISCOVER,
 * broadcast waves for ADVERTISE; a progress fills the button, and a
 * success flashes it. */
static void draw_button(lv_event_t *e)
{
    contacts_t *s = lv_event_get_user_data(e);
    lv_obj_t *button = lv_event_get_current_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (layer == NULL || s == NULL)
        return;
    int which = button == s->actions[DISCOVER].button ? DISCOVER : ADVERTISE;
    action_button_t *b = &s->actions[which];
    bool running = busy(action_state(s, which));
    draw_progress(layer, button, b, which); /* under the icon */
    int32_t cx, cy;
    icon_center(button, s->compact, &cx, &cy);
    int32_t scale = s->compact ? 2 : 3; /* ring spacing */
    uint32_t breath = phase(BREATH_PERIOD_MS);
    lv_opa_t glow = (lv_opa_t)(150 + (breath < 128 ? breath : 255 - breath) * 105 / 128);
    if (which == DISCOVER) {
        if (running) {
            for (uint32_t k = 0; k < 3; ++k) {
                uint32_t t = (phase(RING_PERIOD_MS) + k * 85U) % 256U;
                ring(layer, cx, cy, 4 + (int32_t)t * (s->compact ? 14 : 22) / 256, 2, 0xC99AFF,
                     (lv_opa_t)((255U - t) * 220U / 255U), 0, 360);
            }
        } else {
            ring(layer, cx, cy, 3 * scale + 1, 1, 0x9A6BE8, (lv_opa_t)(glow / 2), 0, 360);
            ring(layer, cx, cy, 5 * scale + 1, 1, 0x7B4FD0, (lv_opa_t)(glow / 3), 0, 360);
        }
        dot(layer, cx, cy, s->compact ? 2 : 3, 0xE2CCFF, running ? LV_OPA_COVER : glow);
    } else {
        /* Mast and its tip. */
        lv_draw_line_dsc_t l;
        lv_draw_line_dsc_init(&l);
        l.color = lv_color_hex(0xD9C4FF);
        l.width = 2;
        l.round_start = l.round_end = 1;
        l.p1.x = cx;
        l.p1.y = cy;
        l.p2.x = cx;
        l.p2.y = cy + (s->compact ? 8 : 12);
        lv_draw_line(layer, &l);
        dot(layer, cx, cy - 1, s->compact ? 2 : 3, 0xE2CCFF, running ? LV_OPA_COVER : glow);
        for (int32_t k = 0; k < 2; ++k) {
            int32_t r;
            lv_opa_t opa;
            if (running) { /* waves leave the mast and fade */
                uint32_t t = (phase(WAVE_PERIOD_MS) + (uint32_t)k * 128U) % 256U;
                r = 5 + (int32_t)t * (s->compact ? 10 : 15) / 256;
                opa = (lv_opa_t)((255U - t) * 230U / 255U);
            } else {
                r = (k + 2) * scale + 1;
                opa = (lv_opa_t)(glow * (k ? 1 : 2) / 3);
            }
            ring(layer, cx, cy - 1, r, 2, 0xC99AFF, opa, 315, 45);
            ring(layer, cx, cy - 1, r, 2, 0xC99AFF, opa, 135, 225);
        }
    }
    if (b->flashing) {
        uint32_t elapsed = lv_tick_elaps(b->flash_start);
        if (elapsed < FLASH_MS) {
            lv_area_t a;
            lv_obj_get_coords(button, &a);
            lv_draw_rect_dsc_t d;
            lv_draw_rect_dsc_init(&d);
            d.radius = 10;
            d.bg_color = lv_color_hex(0xC99AFF);
            d.bg_opa = (lv_opa_t)((FLASH_MS - elapsed) * 90U / FLASH_MS);
            lv_draw_rect(layer, &d, &a);
        }
    }
}

/* Style of a button for its action state, applied only on change. */
static void style_button(contacts_t *s, int which)
{
    action_button_t *b = &s->actions[which];
    meshcore_action_state_t now = action_state(s, which);
    if (now == b->shown)
        return;
    /* A running action that ends without failure completes its progress
     * and flashes once; a failure fades the progress out in pink. */
    if (!busy(b->shown) && busy(now)) {
        b->progress = PROGRESS_RUNNING;
        b->progress_start = lv_tick_get();
    } else if (busy(b->shown) && !busy(now)) {
        b->progress_from = progress_of(b, which);
        b->progress = now == MESHCORE_ACTION_IDLE ? PROGRESS_FINISHING : PROGRESS_FAILING;
        b->progress_start = lv_tick_get();
    }
    if (busy(b->shown) && now == MESHCORE_ACTION_IDLE) {
        b->flashing = true;
        b->flash_start = lv_tick_get();
    }
    b->shown = now;
    bool on = busy(now), failed = now == MESHCORE_ACTION_FAILED;
    lv_obj_set_style_border_color(b->button, lv_color_hex(failed ? 0xFF9AA6 : on ? 0xE2CCFF : 0x9A6BE8), 0);
    lv_obj_set_style_bg_color(b->button, lv_color_hex(on ? 0x2C1A4C : 0x1B1230), 0);
    lv_obj_set_style_shadow_width(b->button, on ? 18 : 0, 0);
}

static bool animating(const contacts_t *s)
{
    for (int i = 0; i < BUTTONS; ++i)
        if (s->model != NULL &&
            (busy(action_state(s, i)) || s->actions[i].flashing || s->actions[i].progress != PROGRESS_OFF))
            return true;
    return false;
}

/* Ends a finished progress. */
static void step_progress(action_button_t *b)
{
    uint32_t elapsed = lv_tick_elaps(b->progress_start);
    if ((b->progress == PROGRESS_FINISHING && elapsed >= PROGRESS_FINISH_MS + 300U) ||
        (b->progress == PROGRESS_FAILING && elapsed >= PROGRESS_FADE_MS)) {
        b->progress = PROGRESS_OFF;
        lv_obj_invalidate(b->button);
    }
}

static void icon_area(const contacts_t *s, lv_obj_t *button, lv_area_t *a)
{
    int32_t cx, cy, r = s->compact ? 18 : 26;
    icon_center(button, s->compact, &cx, &cy);
    *a = (lv_area_t){cx - r, cy - r, cx + r, cy + r};
}

static void tick(lv_timer_t *t)
{
    contacts_t *s = lv_timer_get_user_data(t);
    bool moving = false;
    for (int i = 0; i < BUTTONS; ++i) {
        action_button_t *b = &s->actions[i];
        if (b->holding && lv_tick_elaps(b->hold_start) >= ADVERT_SHOW_MS) {
            b->holding = false;
            if (s->model != NULL)
                style_button(s, i); /* the held advert ends here: progress completes, flash */
        }
        if (b->flashing && lv_tick_elaps(b->flash_start) >= FLASH_MS) {
            b->flashing = false;
            lv_obj_invalidate(b->button);
        }
        step_progress(b);
        if (!lv_obj_is_visible(b->button))
            continue;
        if (s->model != NULL && (busy(action_state(s, i)) || b->flashing || b->progress != PROGRESS_OFF)) {
            lv_obj_invalidate(b->button);
            moving = true;
        }
    }
    /* Idle breathing: a few frames per second, icon area only. */
    if (!moving && meshcore_motion_animated() && lv_tick_elaps(s->last_breath) >= BREATH_MS) {
        s->last_breath = lv_tick_get();
        for (int i = 0; i < BUTTONS; ++i)
            if (lv_obj_is_visible(s->actions[i].button)) {
                lv_area_t a;
                icon_area(s, s->actions[i].button, &a);
                lv_obj_invalidate_area(s->actions[i].button, &a);
            }
    }
    lv_timer_set_period(t, moving ? FRAME_MS : BREATH_MS);
}

/* ---- Node list --------------------------------------------------------------- */

static const char *type_name(meshcore_node_type_t type)
{
    switch (type) {
    /* Same words as the cards (CLIENTS, RÉPÉTEURS, ROOMS). */
    case MESHCORE_NODE_CHAT: return "CLIENT";
    case MESHCORE_NODE_REPEATER: return "RÉPÉTEUR";
    case MESHCORE_NODE_ROOM: return "ROOM";
    case MESHCORE_NODE_SENSOR: return "CAPTEUR";
    default: return "NŒUD";
    }
}

static void badge_text(const meshcore_node_t *n, char out[8])
{
    if (n->type == MESHCORE_NODE_REPEATER)
        snprintf(out, 8, "R");
    else if (n->type == MESHCORE_NODE_ROOM)
        snprintf(out, 8, "S");
    else if (n->type == MESHCORE_NODE_SENSOR)
        snprintf(out, 8, "CA");
    else { /* first letter of the name, whole UTF-8 character */
        size_t len = (unsigned char)n->name[0] < 0x80 ? 1 : ((unsigned char)n->name[0] & 0xE0) == 0xC0 ? 2 : 3;
        if (n->name[0] == '\0' || strlen(n->name) < len)
            len = 0;
        memcpy(out, n->name, len);
        out[len] = '\0';
        if (len == 1 && out[0] >= 'a' && out[0] <= 'z')
            out[0] = (char)(out[0] - 32);
    }
}

static void snr_text(int snr, char *out, size_t size)
{
    snprintf(out, size, "%s%d.%d dB", snr < 0 ? "-" : "", (snr < 0 ? -snr : snr) / 10, (snr < 0 ? -snr : snr) % 10);
}

/* Replies to the last discovery first (best SNR first), then by last heard. */
static bool before(const contacts_t *s, const meshcore_node_t *a, const meshcore_node_t *b)
{
    const meshcore_discovered_t *da = meshcore_model_find_discovered(s->model, a->key);
    const meshcore_discovered_t *db = meshcore_model_find_discovered(s->model, b->key);
    if ((da != NULL) != (db != NULL))
        return da != NULL;
    if (da != NULL)
        return da->snr_tenth_db > db->snr_tenth_db;
    return (int32_t)(a->last_heard_ms - b->last_heard_ms) > 0;
}

static void close_menu(contacts_t *s);

/* Touching a node: clients and rooms open their conversation, repeaters
 * and sensors their sheet. Run outside the row's event: opening a
 * conversation may add it to the model, which rebuilds this list. */
static void open_touched(void *user_data)
{
    contacts_t *s = user_data;
    const meshcore_node_t *n = s->model ? meshcore_model_find_node(s->model, s->touched) : NULL;
    if (n == NULL)
        return;
    if (n->type == MESHCORE_NODE_CHAT || n->type == MESHCORE_NODE_ROOM) {
        size_t conversation = 0;
        if (s->open_cb != NULL && meshcore_model_contact_conversation(s->model, n, &conversation))
            s->open_cb(conversation, s->open_data);
        else if (s->open_cb != NULL)
            LV_LOG_WARN("No conversation for this node (list full?)");
    } else {
        meshcore_node_sheet_open(s->node_sheet, s->touched);
    }
}

static void row_clicked(lv_event_t *e)
{
    contacts_t *s = lv_event_get_user_data(e);
    size_t k = (size_t)(uintptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    if (k >= MESHCORE_MODEL_MAX_NODES)
        return;
    close_menu(s);
    memcpy(s->touched, s->row_keys[k], sizeof(s->touched));
    lv_async_call_cancel(open_touched, s);
    lv_async_call(open_touched, s);
}

/* A long press opens the node's sheet whatever its type (its favourite
 * mark, its facts), not its conversation. */
static void open_sheet(void *user_data)
{
    contacts_t *s = user_data;
    meshcore_node_sheet_open(s->node_sheet, s->touched);
}

static void row_long_pressed(lv_event_t *e)
{
    contacts_t *s = lv_event_get_user_data(e);
    size_t k = (size_t)(uintptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    if (k >= MESHCORE_MODEL_MAX_NODES)
        return;
    lv_indev_t *indev = lv_indev_active();
    if (indev != NULL)
        lv_indev_wait_release(indev); /* no click (conversation) at the release */
    close_menu(s);
    memcpy(s->touched, s->row_keys[k], sizeof(s->touched));
    lv_async_call_cancel(open_touched, s);
    lv_async_call_cancel(open_sheet, s);
    lv_async_call(open_sheet, s);
}

static bool add_row(contacts_t *s, const meshcore_node_t *n)
{
    const meshcore_discovered_t *d = meshcore_model_find_discovered(s->model, n->key);
    int32_t height = s->compact ? 46 : 58, size = s->compact ? 30 : 38;
    lv_obj_t *row = s->rows < MESHCORE_MODEL_MAX_NODES ? box(s->list, true) : NULL;
    if (row == NULL || lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, s) == NULL ||
        lv_obj_add_event_cb(row, row_long_pressed, LV_EVENT_LONG_PRESSED, s) == NULL)
        return false;
    memcpy(s->row_keys[s->rows], n->key, MESHCORE_MODEL_KEY_PREFIX);
    lv_obj_set_user_data(row, (void *)(uintptr_t)s->rows);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x1E1430), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_size(row, lv_pct(100), height);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(0x251D33), 0);
    lv_obj_t *badge = box(row, false);
    char letters[8];
    badge_text(n, letters);
    lv_obj_t *mark = badge ? text(badge, letters, meshcore_typography_mono(), 0xD9C4FF) : NULL;
    if (mark == NULL)
        return false;
    lv_obj_set_size(badge, size, size);
    lv_obj_set_pos(badge, s->compact ? 6 : 20, (height - size) / 2);
    lv_obj_set_style_radius(badge, n->type == MESHCORE_NODE_CHAT ? LV_RADIUS_CIRCLE : 8, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_border_color(badge, lv_color_hex(d ? 0xC99AFF : 0x6F55A0), 0);
    lv_obj_set_style_bg_color(badge, lv_color_hex(0x1A1226), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_center(mark);

    char info[192], age[MESHCORE_HOME_TEXT_SIZE], signal[40] = "";
    if (!age_of(s->model, n->last_heard_ms, age))
        snprintf(age, sizeof(age), "—");
    if (n->has_signal) {
        char snr[16];
        snr_text(n->snr_tenth_db, snr, sizeof(snr));
        snprintf(signal, sizeof(signal), " • %d dBm · %s", (int)n->rssi_dbm, snr);
    }
    /* Found by Discover, not announced yet: no name, only its key. */
    char shown[MESHCORE_MODEL_NAME_SIZE + 24];
    if (n->name[0] != '\0')
        snprintf(shown, sizeof(shown), "%s", n->name);
    else
        snprintf(shown, sizeof(shown), "%s %02X%02X%02X", n->type == MESHCORE_NODE_REPEATER ? "Répéteur"
                                                         : n->type == MESHCORE_NODE_SENSOR   ? "Capteur"
                                                         : n->type == MESHCORE_NODE_ROOM     ? "Room"
                                                         : n->type == MESHCORE_NODE_CHAT     ? "Client"
                                                                                             : "Nœud",
                 n->key[0], n->key[1], n->key[2]);
    snprintf(info, sizeof(info), "%s%s%s%s • %s", n->favourite ? "FAVORI • " : "", n->pending ? "NON AJOUTÉ • " : "",
             type_name(n->type),
             n->name[0] == '\0' ? " • nom à la prochaine annonce" : signal, age);
    int32_t x = s->compact ? 44 : 74;
    lv_obj_t *name = text(row, shown, meshcore_typography_navigation(s->compact ? 320 : 1280),
                          n->name[0] != '\0' ? 0xEFE6FF : 0xB4A7C8);
    lv_obj_t *line = text(row, info, meshcore_typography_mono(), 0x9D96B3);
    if (name == NULL || line == NULL)
        return false;
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_long_mode(line, LV_LABEL_LONG_MODE_DOTS);
    /* One line each: dots need a fixed height, or the label wraps. */
    lv_obj_set_size(name, lv_pct(s->compact ? 50 : 62), lv_font_get_line_height(lv_obj_get_style_text_font(name, 0)));
    lv_obj_set_size(line, lv_pct(s->compact ? 50 : 62), lv_font_get_line_height(lv_obj_get_style_text_font(line, 0)));
    lv_obj_set_pos(name, x, s->compact ? 3 : 6);
    lv_obj_set_pos(line, x, s->compact ? 27 : 35);
    if (d != NULL) {
        lv_obj_t *tag = box(row, false);
        lv_obj_t *word = tag ? text(tag, "À PORTÉE", meshcore_typography_mono(), 0xF3EFFF) : NULL;
        char snr[16], value[24];
        snr_text(d->snr_tenth_db, snr, sizeof(snr));
        snprintf(value, sizeof(value), "SNR %s", snr);
        lv_obj_t *quality = text(row, value, meshcore_typography_mono(), 0xC9A8FF);
        if (word == NULL || quality == NULL)
            return false;
        lv_obj_set_size(tag, LV_SIZE_CONTENT, 22);
        lv_obj_set_style_pad_hor(tag, 8, 0);
        lv_obj_set_style_radius(tag, 11, 0);
        lv_obj_set_style_bg_color(tag, lv_color_hex(0x5B31A8), 0);
        lv_obj_set_style_bg_opa(tag, LV_OPA_COVER, 0);
        lv_obj_center(word);
        lv_obj_align(tag, LV_ALIGN_TOP_RIGHT, s->compact ? -6 : -22, s->compact ? 4 : 8);
        lv_obj_align(quality, LV_ALIGN_BOTTOM_RIGHT, s->compact ? -6 : -22, s->compact ? -4 : -8);
        ++s->in_range;
    }
    ++s->rows;
    return true;
}

static void build_list(contacts_t *s, bool force)
{
    if (s->list == NULL)
        return;
    const meshcore_node_t *order[MESHCORE_MODEL_MAX_NODES];
    size_t n = 0;
    for (size_t i = 0; s->model != NULL && i < meshcore_model_node_count(s->model); ++i) {
        const meshcore_node_t *node = meshcore_model_node(s->model, i);
        if (s->filter >= 0 && node->type != card_types[s->filter])
            continue;
        size_t k = n++;
        while (k > 0 && before(s, node, order[k - 1])) {
            order[k] = order[k - 1];
            --k;
        }
        order[k] = node;
    }
    /* Rebuild only when what is shown changes (ages to the minute). */
    uint32_t h = 2166136261U, now = 0;
    meshcore_model_now(s->model, &now);
    bool simulated = meshcore_model_is_simulated(s->model);
    h = hash(h, &simulated, sizeof(simulated));
    h = hash(h, &s->filter, sizeof(s->filter));
    h = hash(h, &n, sizeof(n));
    for (size_t k = 0; k < n; ++k) {
        const meshcore_discovered_t *d = meshcore_model_find_discovered(s->model, order[k]->key);
        uint32_t minutes = (now - order[k]->last_heard_ms) / 60000U;
        h = hash(h, order[k], sizeof(*order[k]));
        h = hash(h, &minutes, sizeof(minutes));
        if (d != NULL)
            h = hash(h, d, sizeof(*d));
    }
    if (!force && h == s->signature)
        return;
    s->signature = h;
    lv_obj_clean(s->list);
    s->rows = s->in_range = 0;
    for (size_t k = 0; k < n; ++k)
        if (!add_row(s, order[k])) {
            LV_LOG_ERROR("Cannot build the node list");
            break;
        }
    static const char *const kinds[3] = {"Clients : compagnons et applications • ",
                                         "Répéteurs : relaient les paquets du réseau • ",
                                         "Rooms : serveurs de salons • "};
    char note[224];
    snprintf(note, sizeof(note), "%s%sDiscover : requête 0 saut, seuls les nœuds à portée directe répondent%s",
             n == 0 ? (s->filter >= 0 ? "Aucun nœud de ce type • " : "Aucun nœud entendu • ") : "",
             s->filter >= 0 ? kinds[s->filter] : "", simulated ? " • données fictives" : "");
    lv_obj_t *label = text(s->list, note, meshcore_typography_mono(), n == 0 ? 0x9D96B3 : 0x6F6585);
    if (label != NULL) {
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(label, lv_pct(100));
        lv_obj_set_style_pad_all(label, s->compact ? 8 : 16, 0);
    }
}

/* Cards: number of known nodes of each type. */
static void update_cards(contacts_t *s)
{
    int counts[3] = {-1, -1, -1};
    if (s->model != NULL) {
        counts[0] = counts[1] = counts[2] = 0;
        for (size_t i = 0; i < meshcore_model_node_count(s->model); ++i)
            for (int k = 0; k < 3; ++k)
                counts[k] += meshcore_model_node(s->model, i)->type == card_types[k];
    }
    meshcore_workspace_set_contacts(s->workspace, counts[0], counts[1], counts[2]);
}

/* A card filters the list; touching the selected card shows every node. */
static void card_clicked(lv_event_t *e)
{
    contacts_t *s = lv_event_get_user_data(e);
    lv_obj_t *card = lv_event_get_current_target(e);
    for (int i = 0; i < 3; ++i)
        if (meshcore_workspace_card(s->workspace, (unsigned int)i) == card) {
            s->filter = s->filter == i ? -1 : i;
            meshcore_workspace_set_card_selected(s->workspace, s->filter);
            build_list(s, true);
        }
}

/* ---- Actions ---------------------------------------------------------------- */

static void close_menu(contacts_t *s)
{
    if (!s->menu_open)
        return;
    s->menu_open = false;
    lv_obj_set_hidden(s->menu, true);
    lv_obj_set_hidden(s->scrim, true);
    meshcore_overlay_hidden(s->scrim);
}

static void close_menu_overlay(void *user) { close_menu(user); }
static const meshcore_overlay_ops_t menu_ops = {close_menu_overlay, NULL};

static void wake(contacts_t *s)
{
    lv_timer_set_period(s->timer, FRAME_MS);
    lv_timer_resume(s->timer);
    lv_timer_reset(s->timer);
}

static void advertise(contacts_t *s, meshcore_advert_scope_t scope)
{
    close_menu(s);
    if (s->model != NULL && meshcore_model_request_advert(s->model, scope)) {
        s->actions[ADVERTISE].holding = true;
        s->actions[ADVERTISE].hold_start = lv_tick_get();
        wake(s);
    }
}

static void discover_clicked(lv_event_t *e)
{
    contacts_t *s = lv_event_get_user_data(e);
    close_menu(s);
    /* Always usable: on the move, a tap during a discovery starts it over. */
    bool again = s->model != NULL && busy(meshcore_model_discovery_state(s->model));
    if (s->model != NULL && meshcore_model_request_discovery(s->model)) {
        if (again) {
            s->actions[DISCOVER].progress = PROGRESS_RUNNING;
            s->actions[DISCOVER].progress_start = lv_tick_get();
        }
        wake(s);
    }
}

static void advertise_clicked(lv_event_t *e) { advertise(lv_event_get_user_data(e), MESHCORE_ADVERT_ZERO_HOP); }
static void zero_hop_clicked(lv_event_t *e) { advertise(lv_event_get_user_data(e), MESHCORE_ADVERT_ZERO_HOP); }
static void flood_clicked(lv_event_t *e) { advertise(lv_event_get_user_data(e), MESHCORE_ADVERT_FLOOD); }
static void scrim_pressed(lv_event_t *e) { close_menu(lv_event_get_user_data(e)); }

static void advertise_long_pressed(lv_event_t *e)
{
    contacts_t *s = lv_event_get_user_data(e);
    if (s->model == NULL || s->menu == NULL)
        return;
    s->menu_open = true;
    lv_obj_set_hidden(s->scrim, false);
    lv_obj_set_hidden(s->menu, false);
    meshcore_overlay_shown(s->scrim, &menu_ops, s);
    /* Under the header button, right edges aligned, inside the workspace. */
    lv_obj_update_layout(s->workspace);
    lv_area_t f, b;
    lv_obj_get_coords(s->workspace, &f);
    lv_obj_get_coords(s->actions[ADVERTISE].button, &b);
    int32_t w = lv_obj_get_width(s->menu), h = lv_obj_get_height(s->menu), gap = 6;
    int32_t left = LV_MAX(gap, LV_MIN(b.x2 - f.x1 - w, lv_area_get_width(&f) - w - gap));
    int32_t top = LV_MAX(gap, LV_MIN(b.y2 - f.y1 + gap, lv_area_get_height(&f) - h - gap));
    lv_obj_set_pos(s->menu, left, top);
}

/* ---- Sharing this node ---------------------------------------------------------- */

/* meshcore://contact/add link of this node (type 1, companion), or false. */
static bool own_link(const contacts_t *s, char url[MESHCORE_SHARE_URL_SIZE])
{
    const uint8_t *key = meshcore_model_self_key(s->model);
    return key != NULL &&
           meshcore_contact_share_url(meshcore_model_self_name(s->model), key, MESHCORE_NODE_CHAT, url,
                                      MESHCORE_SHARE_URL_SIZE);
}

static void qr_clicked(lv_event_t *e)
{
    contacts_t *s = lv_event_get_user_data(e);
    char url[MESHCORE_SHARE_URL_SIZE], detail[MESHCORE_MODEL_NAME_SIZE + 48];
    close_menu(s);
    if (s->model == NULL || !own_link(s, url))
        return;
    const uint8_t *k = meshcore_model_self_key(s->model);
    snprintf(detail, sizeof(detail), "%s\nClé %02x%02x%02x%02x…%02x%02x%02x%02x", meshcore_model_self_name(s->model), k[0],
             k[1], k[2], k[3], k[28], k[29], k[30], k[31]);
    meshcore_share_show(s->share, "MON CONTACT", url, detail,
                        "Scanne ce code avec l’appli MeshCore (ou un autre CORE5) pour m’ajouter en contact.");
}

/* ---- Scanning a code ------------------------------------------------------------ */

static void scan_clicked(lv_event_t *e)
{
    contacts_t *s = lv_event_get_user_data(e);
    close_menu(s);
    meshcore_share_hide(s->share);
    meshcore_scanner_open(s->scanner);
}

static void draw_scan_icon(lv_event_t *e)
{
    contacts_t *s = lv_event_get_user_data(e);
    lv_obj_t *b = lv_event_get_current_target(e);
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    bool off = lv_obj_has_state(b, LV_STATE_DISABLED);
    int32_t cx = s->compact ? (a.x1 + a.x2) / 2 : a.x1 + 14 + 8;
    meshcore_scanner_draw_camera(lv_event_get_layer(e), cx, (a.y1 + a.y2) / 2, 1, off ? 0x6F6385 : 0xD9C4FF,
                                 LV_OPA_COVER);
}

static lv_obj_t *pill(lv_obj_t *parent, bool compact)
{
    lv_obj_t *b = box(parent, true);
    if (b == NULL)
        return NULL;
    lv_obj_set_size(b, LV_SIZE_CONTENT, compact ? 26 : 30);
    lv_obj_set_style_pad_hor(b, compact ? 8 : 14, 0);
    lv_obj_set_style_radius(b, 15, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x6F55A0), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x170F24), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x3B2368), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(b, lv_color_hex(0xC99AFF), LV_STATE_PRESSED);
    lv_obj_set_style_opa(b, 90, LV_STATE_DISABLED);
    return b;
}

/* ---- Construction ------------------------------------------------------------- */

static lv_obj_t *action_button(contacts_t *s, lv_obj_t *parent, const char *label)
{
    lv_obj_t *b = box(parent, true);
    lv_obj_t *l = b ? text(b, label, meshcore_typography_controls(), 0xF0E8FF) : NULL;
    if (l == NULL)
        return NULL;
    /* Compact layout: the label does not fit, the icon alone stands for the
     * action (sonar: discover; antenna and waves: advertise). Smaller
     * screens (0.9.0): 1024 wide, narrower buttons; under 1000, the icons alone. */
    lv_display_t *d = lv_obj_get_display(parent);
    int32_t screen_w = d != NULL ? lv_display_get_horizontal_resolution(d) : 1280;
    bool icon = s->compact || screen_w < 1000;
    bool narrow = !icon && screen_w < 1200;
    lv_obj_set_size(b, icon ? 42 : narrow ? 166 : 214, s->compact ? 36 : 48);
    lv_obj_set_hidden(l, icon);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x9A6BE8), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1B1230), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_color(b, lv_color_hex(0x9A5DFF), 0);
    lv_obj_set_style_shadow_opa(b, 110, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x3B2368), LV_STATE_PRESSED);
    lv_obj_set_style_text_letter_space(l, narrow ? 0 : 2, 0);
    lv_obj_set_align(l, LV_ALIGN_LEFT_MID);
    lv_obj_set_x(l, 56);
    if (lv_obj_add_event_cb(b, draw_button, LV_EVENT_DRAW_MAIN_END, s) == NULL)
        return NULL;
    return b;
}

static lv_obj_t *menu_option(contacts_t *s, const char *label, lv_event_cb_t cb)
{
    lv_obj_t *b = box(s->menu, true);
    lv_obj_t *l = b ? text(b, label, meshcore_typography_controls(), 0xE0CDFC) : NULL;
    if (l == NULL || lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, s) == NULL)
        return NULL;
    lv_obj_set_size(b, s->compact ? 220 : 300, s->compact ? 40 : 50);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x3A2554), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_align(l, LV_ALIGN_LEFT_MID);
    lv_obj_set_x(l, 14);
    return b;
}

static bool build_menu(contacts_t *s)
{
    s->scrim = box(s->workspace, true);
    s->menu = box(s->workspace, false);
    if (s->scrim == NULL || s->menu == NULL || lv_obj_add_event_cb(s->scrim, scrim_pressed, LV_EVENT_PRESSED, s) == NULL)
        return false;
    lv_obj_set_floating(s->scrim, true);
    lv_obj_set_floating(s->menu, true);
    lv_obj_set_size(s->scrim, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s->scrim, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s->scrim, 90, 0);
    lv_obj_set_size(s->menu, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s->menu, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s->menu, 4, 0);
    lv_obj_set_style_pad_all(s->menu, 6, 0);
    lv_obj_set_style_radius(s->menu, 12, 0);
    lv_obj_set_style_border_width(s->menu, 1, 0);
    lv_obj_set_style_border_color(s->menu, lv_color_hex(0x7B4FD0), 0);
    lv_obj_set_style_bg_color(s->menu, lv_color_hex(0x120C1E), 0);
    lv_obj_set_style_bg_opa(s->menu, 245, 0);
    meshcore_ui_shadow(s->menu, 24, 0);
    lv_obj_set_style_shadow_color(s->menu, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(s->menu, 150, 0);
    lv_obj_t *hint = NULL;
    if (menu_option(s, LV_SYMBOL_WIFI "  À proximité • 0 saut", zero_hop_clicked) == NULL ||
        menu_option(s, LV_SYMBOL_SHUFFLE "  Tout le réseau • flood", flood_clicked) == NULL ||
        (hint = text(s->menu, "Le flood est relayé par les répéteurs et occupe davantage le canal.",
                     meshcore_typography_mono(), 0x7F7598)) == NULL)
        return false;
    lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(hint, s->compact ? 220 : 300);
    lv_obj_set_style_pad_all(hint, 6, 0);
    lv_obj_set_hidden(s->scrim, true);
    lv_obj_set_hidden(s->menu, true);
    return true;
}

static void workspace_deleted(lv_event_t *e)
{
    if (lv_event_get_target(e) != lv_event_get_current_target(e))
        return;
    contacts_t *s = lv_event_get_user_data(e);
    lv_async_call_cancel(open_touched, s);
    lv_async_call_cancel(open_sheet, s);
    /* Children listen to input and draw events only, never DELETE. */
    if (s->frame != NULL)
        lv_obj_set_user_data(s->frame, NULL);
    lv_timer_delete(s->timer);
    s->timer = NULL;
    lv_free(s);
}

lv_obj_t *meshcore_contacts_create(lv_obj_t *workspace)
{
    lv_obj_t *body = meshcore_workspace_body(workspace);
    if (body == NULL)
        return NULL;
    contacts_t *s = lv_zalloc(sizeof(*s));
    if (s == NULL)
        return NULL;
    s->workspace = workspace;
    s->compact = meshcore_ui_compact(workspace);
    s->timer = lv_timer_create(tick, BREATH_MS, s);
    if (s->timer == NULL || lv_obj_add_event_cb(workspace, workspace_deleted, LV_EVENT_DELETE, s) == NULL) {
        if (s->timer)
            lv_timer_delete(s->timer);
        lv_free(s);
        return NULL;
    }
    bool c = s->compact;
    s->frame = box(body, false);
    if (s->frame == NULL)
        goto fail;
    lv_obj_set_user_data(s->frame, s);
    lv_obj_set_size(s->frame, lv_pct(100), lv_pct(100));
    lv_obj_set_flex_flow(s->frame, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_border_width(s->frame, 1, 0);
    lv_obj_set_style_border_color(s->frame, lv_color_hex(0x2C2438), 0);
    lv_obj_set_style_bg_color(s->frame, lv_color_hex(0x08080F), 0);
    lv_obj_set_style_bg_opa(s->frame, 110, 0);

    /* Status strip above the list: a dot per action, lit while it runs. */
    lv_obj_t *strip = box(s->frame, false);
    lv_obj_t *header = meshcore_workspace_header(workspace);
    if (strip == NULL || header == NULL)
        goto fail;
    lv_obj_set_size(strip, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(strip, c ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_hor(strip, c ? 8 : 20, 0);
    lv_obj_set_style_pad_ver(strip, c ? 5 : 11, 0);
    lv_obj_set_style_pad_column(strip, 30, 0);
    lv_obj_set_style_pad_row(strip, 3, 0);
    lv_obj_set_style_bg_color(strip, lv_color_hex(0x0C0A15), 0);
    lv_obj_set_style_bg_opa(strip, 204, 0);
    lv_obj_set_style_border_side(strip, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(strip, 1, 0);
    lv_obj_set_style_border_color(strip, lv_color_hex(0x2F2540), 0);
    for (int i = 0; i < BUTTONS; ++i) {
        lv_obj_t *item = box(strip, false);
        s->dots[i] = item ? box(item, false) : NULL;
        s->status[i] = item ? text(item, "", c ? meshcore_typography_micro() : meshcore_typography_mono(), 0xB4A7C8) : NULL;
        if (s->status[i] == NULL || s->dots[i] == NULL)
            goto fail;
        lv_obj_set_size(item, c ? lv_pct(100) : LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(item, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(item, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(item, 8, 0);
        lv_obj_set_size(s->dots[i], 6, 6);
        lv_obj_set_style_radius(s->dots[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(s->dots[i], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s->dots[i], lv_color_hex(0x7B4FD0), 0);
        lv_obj_set_style_shadow_color(s->dots[i], lv_color_hex(0xC99AFF), 0);
        if (c) {
            lv_obj_set_flex_grow(s->status[i], 1);
            lv_label_set_long_mode(s->status[i], LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_height(s->status[i], lv_font_get_line_height(meshcore_typography_micro()));
        }
        s->actions[i].shown = MESHCORE_ACTION_IDLE;
        if (c)
            lv_obj_set_width(item, lv_pct(62)); /* room for the two pills on the right */
    }
    /* Discreet, at the right end of the strip: SCANNER (camera, a code to
     * add; the icon alone when compact), then this node's QR code. */
    lv_obj_t *pills = box(strip, false);
    s->scan_button = pills ? pill(pills, c) : NULL;
    s->qr_button = s->scan_button ? pill(pills, c) : NULL;
    lv_obj_t *qr_word = s->qr_button ? text(s->qr_button, "MON QR", meshcore_typography_mono(), 0xD9C4FF) : NULL;
    lv_obj_t *scan_word =
        qr_word && !c ? text(s->scan_button, "SCANNER", meshcore_typography_mono(), 0xD9C4FF) : NULL;
    s->share = meshcore_share_create(workspace, c);
    s->scanner = s->share ? meshcore_scanner_create(workspace, c) : NULL;
    s->node_sheet = s->scanner ? meshcore_node_sheet_create(workspace, c) : NULL;
    if (qr_word == NULL || (!c && scan_word == NULL) || s->node_sheet == NULL ||
        lv_obj_add_event_cb(s->qr_button, qr_clicked, LV_EVENT_CLICKED, s) == NULL ||
        lv_obj_add_event_cb(s->scan_button, scan_clicked, LV_EVENT_CLICKED, s) == NULL ||
        lv_obj_add_event_cb(s->scan_button, draw_scan_icon, LV_EVENT_DRAW_MAIN_END, s) == NULL)
        goto fail;
    lv_obj_set_floating(pills, true);
    lv_obj_set_size(pills, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(pills, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(pills, c ? 6 : 10, 0);
    lv_obj_align(pills, LV_ALIGN_RIGHT_MID, c ? -6 : -14, 0);
    if (c)
        lv_obj_set_width(s->scan_button, 34);
    else {
        lv_obj_set_style_pad_left(s->scan_button, 14 + 16 + 8, 0);
        lv_obj_set_style_text_letter_space(scan_word, 2, 0);
        lv_obj_center(scan_word);
    }
    lv_obj_set_style_text_letter_space(qr_word, 2, 0);
    lv_obj_center(qr_word);
    /* Action buttons in the header, next to the module state. */
    s->actions[DISCOVER].button = action_button(s, header, "DISCOVER");
    s->actions[ADVERTISE].button = action_button(s, header, "ADVERTISE");
    if (s->actions[DISCOVER].button == NULL || s->actions[ADVERTISE].button == NULL ||
        lv_obj_add_event_cb(s->actions[DISCOVER].button, discover_clicked, LV_EVENT_CLICKED, s) == NULL ||
        lv_obj_add_event_cb(s->actions[ADVERTISE].button, advertise_clicked, LV_EVENT_SHORT_CLICKED, s) == NULL ||
        lv_obj_add_event_cb(s->actions[ADVERTISE].button, advertise_long_pressed, LV_EVENT_LONG_PRESSED, s) == NULL)
        goto fail;
    meshcore_workspace_header_changed(workspace);
    s->filter = -1;
    for (unsigned int i = 0; i < 3; ++i) {
        lv_obj_t *card = meshcore_workspace_card(workspace, i);
        if (card == NULL || lv_obj_add_event_cb(card, card_clicked, LV_EVENT_CLICKED, s) == NULL)
            goto fail;
        lv_obj_set_clickable(card, true);
    }

    s->list = box(s->frame, false);
    if (s->list == NULL || !meshcore_ui_scroller(s->list) || !build_menu(s))
        goto fail;
    lv_obj_set_width(s->list, lv_pct(100));
    lv_obj_set_flex_grow(s->list, 1);
    lv_obj_set_flex_flow(s->list, LV_FLEX_FLOW_COLUMN);
    meshcore_contacts_update(s->frame);
    return s->frame;
fail:
    LV_LOG_ERROR("Cannot assemble the Contacts screen");
    if (s->frame != NULL) {
        lv_obj_set_user_data(s->frame, NULL);
        lv_obj_delete(s->frame);
        s->frame = NULL;
    }
    lv_obj_t *created[] = {s->actions[DISCOVER].button, s->actions[ADVERTISE].button, s->scrim, s->menu, s->share,
                           s->scanner, s->node_sheet};
    for (size_t i = 0; i < sizeof(created) / sizeof(created[0]); ++i)
        if (created[i] != NULL)
            lv_obj_delete(created[i]);
    s->actions[DISCOVER].button = s->actions[ADVERTISE].button = s->scrim = s->menu = s->share = s->scanner =
        s->node_sheet = NULL;
    return NULL;
}

void meshcore_contacts_set_open(lv_obj_t *contacts, meshcore_contacts_open_t open, void *user_data)
{
    contacts_t *s = state(contacts);
    if (s != NULL) {
        s->open_cb = open;
        s->open_data = user_data;
    }
}

void meshcore_contacts_bind_model(lv_obj_t *contacts, meshcore_model_t *model)
{
    contacts_t *s = state(contacts);
    if (s == NULL)
        return;
    close_menu(s);
    s->model = model;
    meshcore_scanner_bind_model(s->scanner, model);
    meshcore_node_sheet_bind_model(s->node_sheet, model);
    for (int i = 0; i < BUTTONS; ++i)
        s->actions[i].flashing = false;
    build_list(s, true);
    meshcore_contacts_update(contacts);
}

void meshcore_contacts_update(lv_obj_t *contacts)
{
    contacts_t *s = state(contacts);
    if (s == NULL)
        return;
    char texts[BUTTONS][MESHCORE_CONTACTS_TEXT_SIZE];
    meshcore_contacts_discovery_text(s->model, texts[DISCOVER]);
    meshcore_contacts_advert_text(s->model, texts[ADVERTISE]);
    for (int i = 0; i < BUTTONS; ++i) {
        if (strcmp(lv_label_get_text(s->status[i]), texts[i]) != 0)
            lv_label_set_text(s->status[i], texts[i]);
        bool live = s->model != NULL && busy(action_state(s, i));
        if (live != (lv_obj_get_style_shadow_width(s->dots[i], 0) > 0)) {
            lv_obj_set_style_bg_color(s->dots[i], lv_color_hex(live ? 0xE2CCFF : 0x7B4FD0), 0);
            lv_obj_set_style_shadow_width(s->dots[i], live ? 10 : 0, 0);
        }
        style_button(s, i);
        /* Discover and advertise go on air: only with the radio module connected. */
        lv_obj_set_state(s->actions[i].button, LV_STATE_DISABLED,
                         s->model == NULL || meshcore_model_link(s->model) != MESHCORE_LINK_CONNECTED);
    }
    char url[MESHCORE_SHARE_URL_SIZE];
    lv_obj_set_state(s->qr_button, LV_STATE_DISABLED, s->model == NULL || !own_link(s, url));
    lv_obj_set_state(s->scan_button, LV_STATE_DISABLED, s->model == NULL);
    meshcore_scanner_update(s->scanner);
    meshcore_node_sheet_update(s->node_sheet);
    update_cards(s);
    build_list(s, false);
    if (animating(s))
        wake(s);
}

bool meshcore_contacts_show_node(lv_obj_t *contacts, const uint8_t key[MESHCORE_MODEL_KEY_PREFIX])
{
    contacts_t *s = contacts ? lv_obj_get_user_data(contacts) : NULL;
    if (s == NULL || key == NULL || s->model == NULL || meshcore_model_find_node(s->model, key) == NULL)
        return false;
    memcpy(s->touched, key, MESHCORE_MODEL_KEY_PREFIX);
    open_touched(s);
    return true;
}

void meshcore_contacts_dismiss(lv_obj_t *contacts)
{
    contacts_t *s = state(contacts);
    if (s != NULL) {
        close_menu(s);
        meshcore_share_hide(s->share);
        meshcore_scanner_close(s->scanner);
        meshcore_node_sheet_close(s->node_sheet);
    }
}

bool meshcore_contacts_snapshot(lv_obj_t *contacts, meshcore_contacts_snapshot_t *out)
{
    contacts_t *s = state(contacts);
    if (s == NULL || out == NULL)
        return false;
    memset(out, 0, sizeof(*out));
    out->rows = s->rows;
    out->in_range = s->in_range;
    out->advert_menu = s->menu_open;
    out->animating = animating(s);
    out->filter = s->filter < 0 ? MESHCORE_NODE_UNKNOWN : card_types[s->filter];
    out->share = meshcore_share_shown(s->share);
    snprintf(out->share_url, sizeof(out->share_url), "%s", meshcore_share_url(s->share));
    out->qr_button = s->qr_button;
    out->scan_button = s->scan_button;
    out->scanner = s->scanner;
    out->node_sheet = s->node_sheet;
    for (int i = 0; i < BUTTONS; ++i) {
        out->progress[i] = s->actions[i].progress == PROGRESS_OFF ? 0 : progress_of(&s->actions[i], i);
        out->progress_failed[i] = s->actions[i].progress == PROGRESS_FAILING;
    }
    return true;
}
