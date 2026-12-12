#include "meshcore_workspace.h"
#include "meshcore_motion.h"
#include "meshcore_options_icons.h"
#include "meshcore_radar.h"
#include "meshcore_typography.h"
#include "meshcore_ui_common.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAX_CARDS 4U
#define STRIP_H 64    /* the cards under the title, wide layout: one line, finger-sized */
#define STRIP_ICON 28 /* Options tile icon in the strip */
typedef struct {
    const char *section, *breadcrumb, *title, *description;
    unsigned int count; /* cards on this page */
    const char *labels[MAX_CARDS];
    const char *values[MAX_CARDS]; /* initial text; radio cards follow the model */
    const char *units[MAX_CARDS];
    /* Tiles (Options): an icon and a name per card, no value. */
    bool tiles;
    /* Names in the 32 px strip under the title (wide layout), when the full
     * one does not fit beside the value; tiles use them on every layout. */
    const char *short_labels[MAX_CARDS];
} page_t;
/* The Home cards show the radio configuration from the model, which the
 * Options screen will set; "—" until it is known. */
static const page_t pages[] = {
    {"01 / SYSTEM BOARD", "NETWORK / OVERVIEW", "ACCUEIL",
     "LIVE NETWORK TELEMETRY // MESHCORE RADIO // UNIT C6L", 4,
     {"OPERATING FREQUENCY", "SPREADING FACTOR", "CODING RATE", "BANDWIDTH"},
     {"—", "—", "—", "—"},
     {"MHz", NULL, NULL, "kHz"}, false, {"FRÉQUENCE", "SF", "CR", "BW"}},
    {"02 / MESSAGES", "NETWORK / MESSAGES", "MESSAGES", "MESH COMMUNICATION // CHANNELS // DIRECT MESSAGES", 3,
     {"CHANNELS", "DM", "ROOMS"},
     {"—", "—", "—"},
     {NULL, "non lus", NULL}, false, {NULL}},
    {"03 / CONTACTS", "NETWORK / CONTACTS", "CONTACTS", "MESH CONTACTS // COMPANIONS // REPEATERS // ROOMS", 3,
     {"CLIENTS", "RÉPÉTEURS", "ROOMS"},
     {"—", "—", "—"},
     {NULL}, false, {NULL}},
    {"04 / TOPOLOGY SYSTEM", "NETWORK / MAP", "CARTE", "MESH TOPOLOGY // ADVERTISED POSITIONS ONLY", 3,
     {"LINK TYPE", "MAP LAYER", "DISPLAY MODE"},
     {"MESH", "OFFLINE", "VECTOR"},
     {NULL}, false, {NULL}},
    {"05 / DEVICE CONTROL", "SYSTEM / SETTINGS", "OPTIONS", "DEVICE CONFIGURATION // DISPLAY, SYSTEM AND UPDATE", 3,
     {"AFFICHAGE ET VERROUILLAGE", "SYSTÈME", "MISE À JOUR"},
     {"", "", ""},
     {NULL},
     true,
     {"ÉCRAN", "SYSTÈME", "MISE À JOUR"}}};
#define RADIO_PAGE 0U
#define MESSAGES_PAGE 1U
#define CONTACTS_PAGE 2U
#define GLITCH_SLICES 7
#define GLITCH_DASHES 3
#define GLITCH_SHIFT 10 /* px, usual band shift */
#define GLITCH_TEAR 18  /* px, a torn band, now and then */
#define GLITCH_REACH 32 /* px a shifted band, a dash or the ghost may go past the line */
typedef struct {
    lv_obj_t *root, *body, *stage, *header, *radar, *title, *description, *typed, *signal;
    lv_obj_t *section, *secure, *divider, *status;
    lv_obj_t *slots[MAX_CARDS], *clips[MAX_CARDS], *cards[MAX_CARDS];
    lv_timer_t *timer;
    uint32_t epoch, elapsed;
    unsigned int page;
    uint16_t progress[MAX_CARDS];
    unsigned int card_count;
    int32_t card_width;
    char typed_text[32];
    uint8_t typed_count;
    bool active, compact;
    bool settled;   /* Entrance finished: only the signal still animates. */
    meshcore_link_state_t link; /* radio module, shown by the signal */
    uint32_t link_since;        /* tick of the last link change */
    int32_t signal_width;       /* applied width, before LVGL refreshes coords */
    int32_t identity_width;     /* width of the node name line, top right */
    char identity[MESHCORE_MODEL_NAME_SIZE + 16];
    bool staged;    /* The stage covers the page; everything else is hidden. */
    bool backdrop;  /* The body fills the page behind the header; no cards. */
    bool cardless;  /* No cards: the body starts where they were. */
    bool headless;  /* No header either: the body from the top (Options, 0.7.0). */
    int selected;   /* highlighted card, -1 for none */
    /* Subtitle: deciphered after the title, then glitches now and then. */
    char subtitle[96];
    uint32_t noise;          /* xorshift state, per page */
    uint32_t glitch_next, glitch_until, scramble_frame;
    bool glitching;
    /* Current glitch image: horizontal bands shifted sideways, thin dashes
     * across the line, sometimes a faint ghost copy. */
    uint8_t glitch_frames;   /* images left in this burst */
    uint8_t slice_count;
    uint8_t slice_cut[GLITCH_SLICES + 1]; /* band limits, % of the height */
    int8_t slice_dx[GLITCH_SLICES];       /* sideways shift, px */
    uint8_t dash_count;
    uint8_t dash_y[GLITCH_DASHES];        /* % of the height */
    int16_t dash_x[GLITCH_DASHES], dash_w[GLITCH_DASHES];
    int8_t ghost_dx;                      /* 0: no ghost */
} workspace_t;
static workspace_t *state(lv_obj_t *root) { return root == NULL ? NULL : lv_obj_get_user_data(root); }
static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color,
                       int32_t spacing)
{
    lv_obj_t *obj = meshcore_ui_label(parent, text, font, color);
    if (obj != NULL) {
        lv_obj_set_width(obj, LV_SIZE_CONTENT);
        lv_obj_set_style_text_letter_space(obj, spacing, 0);
    }
    return obj;
}
static void box(lv_obj_t *obj, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, LV_MAX(1, w), LV_MAX(1, h));
}
static int32_t text_width(lv_obj_t *label)
{
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(label), lv_obj_get_style_text_font(label, 0),
                     lv_obj_get_style_text_letter_space(label, 0), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}
/* Baseline, measured from the top of a label's line. */
static int32_t baseline(const lv_font_t *font)
{
    return font ? font->line_height - font->base_line : 0;
}
static void layout(workspace_t *s)
{
    int32_t w = lv_obj_get_width(s->root), h = lv_obj_get_height(s->root);
    int32_t pad = s->compact ? 12 : 52;
    /* Wide: header tightened (from y 41) to leave room for finger-sized
     * cards under the title and for the body. */
    int32_t x = pad, y = s->compact ? 16 : 20, cw = w - 2 * pad;
    if (cw < 30 || h < 100)
        return;
    /* Staged: a full conversation covers the page, header and cards hide. */
    bool staged = s->staged;
    bool bare = staged || s->headless; /* no header */
    lv_obj_set_hidden(s->section, bare);
    lv_obj_set_hidden(s->typed, bare);
    lv_obj_set_hidden(s->title, bare);
    lv_obj_set_hidden(s->signal, bare);
    lv_obj_set_hidden(s->body, staged);
    lv_obj_set_hidden(s->header, bare || lv_obj_get_child_count(s->header) == 0); /* empty: no zero-sized box */
    for (unsigned int i = 0; i < s->card_count; ++i)
        lv_obj_set_hidden(s->slots[i], staged || s->backdrop || s->cardless || s->headless);
    if (s->stage != NULL) {
        int32_t stage_y = s->compact ? 8 : 24;
        /* Down to the screen's bottom edge, a small margin (no footer since 0.6.9). */
        box(s->stage, x, stage_y, cw, h - stage_y - (s->compact ? 6 : 10));
        lv_obj_set_hidden(s->stage, !staged);
    }
    lv_obj_set_pos(s->section, x, y);
    /* Node identity, right-aligned; the divider stops just before it. */
    lv_obj_set_pos(s->secure, w - pad - s->identity_width, y);
    lv_obj_set_hidden(s->secure, s->compact || bare);
    box(s->divider, x + 165, y + 10, LV_MAX(1, cw - 165 - s->identity_width - 16), 1);
    lv_obj_set_hidden(s->divider, s->compact || bare);
    lv_obj_set_pos(s->typed, x, y + (s->compact ? 22 : 28));
    lv_obj_set_pos(s->title, x, y + (s->compact ? 47 : 50));
    lv_obj_set_pos(s->signal, w - pad - s->signal_width, y + (s->compact ? 79 : 68)); /* its glow clear of the cards */
    /* Header actions: left of the module state, on its line; on the compact
     * layout (state under the title) at the right end of the title line. */
    if (s->compact)
        lv_obj_align(s->header, LV_ALIGN_TOP_RIGHT, -pad, y + 40); /* clear of the state below */
    else
        lv_obj_align(s->header, LV_ALIGN_TOP_RIGHT, -(pad + s->signal_width + 26), y + 68);
    /* Side padding: room for the glitch to go past the text, not above it. */
    lv_obj_set_pos(s->description, x - GLITCH_REACH, y + (s->compact ? 136 : 110));
    lv_obj_set_hidden(s->description, s->compact || bare);
    int32_t cards_y = s->compact ? y + 108 : y + 136;
    int32_t card_h = s->compact ? 78 : STRIP_H;
    int32_t gap = s->compact ? 5 : 14;
    int32_t n = (int32_t)s->card_count;
    s->card_width = (cw - (n - 1) * gap) / n;
    for (unsigned int i = 0; i < s->card_count; ++i) {
        box(s->slots[i], x + (s->card_width + gap) * (int32_t)i, cards_y, s->card_width, card_h);
        box(s->cards[i], 0, 0, s->card_width, card_h);
        box(s->clips[i], 0, 0, s->card_width, card_h);
        lv_obj_t *lab = lv_obj_get_child(s->cards[i], 0), *val = lv_obj_get_child(s->cards[i], 1);
        lv_obj_t *corner = lv_obj_get_child(s->cards[i], 2);
        lv_obj_t *unit = lv_obj_get_child_count(s->cards[i]) > 3 ? lv_obj_get_child(s->cards[i], 3) : NULL;
        lv_obj_set_hidden(corner, true); /* the card number: no room on either layout now */
        if (pages[s->page].tiles) {
            lv_obj_set_hidden(val, true);
            if (s->compact) { /* icon drawn above (draw_card), name centred under it */
                lv_obj_set_width(lab, s->card_width - 8);
                lv_obj_set_pos(lab, 4, card_h - 20);
            } else { /* strip: icon then name, centred together (draw_card) */
                lv_obj_set_width(lab, LV_SIZE_CONTENT);
                int32_t text_w = LV_MIN(text_width(lab), s->card_width - 16 - STRIP_ICON - 10);
                lv_obj_set_width(lab, text_w);
                int32_t group = STRIP_ICON + 10 + text_w;
                lv_obj_set_pos(lab, (s->card_width - group) / 2 + STRIP_ICON + 10,
                               (card_h - lv_font_get_line_height(lv_obj_get_style_text_font(lab, 0))) / 2);
            }
            continue;
        }
        if (s->compact) {
            lv_obj_set_pos(lab, 5, 8);
            lv_obj_set_width(lab, s->card_width - 9);
            lv_obj_set_pos(val, 5, 46);
            if (unit)
                lv_obj_set_hidden(unit, true); /* no unit on narrow compact cards */
            continue;
        }
        /* Strip: name on the left, value (and unit) on the right, on one
         * line; the name is clipped if the value needs the room. No unit
         * after an unknown value. */
        bool unit_shown = unit != NULL && strcmp(lv_label_get_text(val), "—") != 0;
        if (unit)
            lv_obj_set_hidden(unit, !unit_shown);
        int32_t value_w = text_width(val);
        int32_t group = value_w + (unit_shown ? 6 + text_width(unit) : 0);
        int32_t vx = s->card_width - 16 - group;
        lv_obj_set_pos(val, vx, (card_h - lv_font_get_line_height(lv_obj_get_style_text_font(val, 0))) / 2);
        if (unit_shown) /* on the value's baseline */
            lv_obj_set_pos(unit, vx + value_w + 6,
                           lv_obj_get_y(val) + baseline(lv_obj_get_style_text_font(val, 0)) -
                               baseline(lv_obj_get_style_text_font(unit, 0)));
        lv_obj_set_pos(lab, 16, (card_h - lv_font_get_line_height(lv_obj_get_style_text_font(lab, 0))) / 2);
        lv_obj_set_width(lab, LV_MAX(8, vx - 16 - 12));
        /* Narrow cards (smaller screens, 0.9.0): no name rather than one under the value. */
        lv_obj_set_hidden(lab, vx - 16 - 12 < 2 * lv_font_get_line_height(lv_obj_get_style_text_font(lab, 0)));
    }
    int32_t body_y = s->headless ? (s->compact ? 6 : 14) : s->cardless ? cards_y : cards_y + card_h + 12;
    if (s->backdrop) /* the whole page, down to the screen's bottom edge */
        box(s->body, 0, 0, w, h);
    else
        box(s->body, x, body_y, cw, h - body_y - (s->compact ? 6 : 8));
}
/* Solve CSS cubic-bezier for time x, including the reference's exact easing. */
static uint16_t curve(uint32_t p, uint32_t duration, float x1, float y1, float x2, float y2)
{
    if (p == 0)
        return 0;
    if (p >= duration)
        return 1000;
    float x = (float)p / duration, lo = 0, hi = 1, u = 0;
    for (unsigned int i = 0; i < 12; ++i) {
        u = (lo + hi) * .5f;
        float v = 1 - u;
        float bx = 3 * v * v * u * x1 + 3 * v * u * u * x2 + u * u * u;
        if (bx < x)
            lo = u;
        else
            hi = u;
    }
    float v = 1 - u;
    return (uint16_t)((3 * v * v * u * y1 + 3 * v * u * u * y2 + u * u * u) * 1000);
}
static uint16_t reveal(uint32_t elapsed, uint32_t delay)
{
    return elapsed <= delay ? 0 : curve(elapsed - delay, 650, .2f, .75f, .25f, 1);
}
/* Apply the entrance opacity directly to each node, avoiding dozens of
 * offscreen strips for the wide lower module in the software renderer. */
static void opacity_tree(lv_obj_t *obj, lv_opa_t opacity)
{
    lv_obj_set_style_opa(obj, opacity, 0);
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i)
        opacity_tree(lv_obj_get_child(obj, (int32_t)i), opacity);
}
static void fade(lv_obj_t *obj, uint32_t t, uint32_t delay, uint32_t duration)
{
    uint32_t p = t <= delay ? 0 : LV_MIN(t - delay, duration);
    uint32_t q = curve(p, duration, .25f, .1f, .25f, 1);
    opacity_tree(obj, (lv_opa_t)(q * 255 / 1000));
    lv_obj_set_style_translate_y(obj, (int32_t)(9 * (1000 - q) / 1000), 0);
}
/* Longest entrance: lower module, 480 ms delay + 700 ms fade. Cards end at
 * 440 + 650 ms and their sweep at 440 + 670 ms. */
#define OPENING_MS 1180U
static uint32_t opening_end(const workspace_t *s)
{
    size_t length = LV_MIN(strlen(pages[s->page].breadcrumb), sizeof(s->typed_text) - 1);
    /* The last card sweep ends 100 + 170 * (n - 1) + 670 ms after opening. */
    uint32_t cards = 100U + 170U * (s->card_count - 1U) + 670U;
    return LV_MAX(LV_MAX(OPENING_MS, cards), (uint32_t)length * 48U);
}
static bool signal_animated(const workspace_t *s)
{
    return s->link == MESHCORE_LINK_CONNECTED || s->link == MESHCORE_LINK_CONNECTING;
}
static void place_signal(workspace_t *s)
{
    static const char *const texts[] = {"AUCUN MODULE", "CONNEXION EN COURS…", "MODULE CONNECTÉ", "ERREUR MODULE"};
    static const uint32_t colors[] = {0x9D96B3, 0xCBB8EA, 0xCBB8EA, 0xFF9AA6};
    unsigned int i = (unsigned int)s->link < 4U ? (unsigned int)s->link : 0U;
    lv_label_set_text_static(s->status, texts[i]);
    lv_obj_set_style_text_color(s->status, lv_color_hex(colors[i]), 0);
    /* Measure the text itself: a content-sized label is capped by its parent. */
    lv_point_t size;
    lv_text_get_size(&size, texts[i], lv_obj_get_style_text_font(s->status, 0),
                     lv_obj_get_style_text_letter_space(s->status, 0), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_width(s->status, size.x + 1);
    s->signal_width = 38 + size.x + 5;
    lv_obj_set_width(s->signal, s->signal_width);
    lv_obj_invalidate(s->signal);
    if (lv_obj_get_width(s->root) > 0)
        layout(s);
}
static void decipher(workspace_t *s);
static void glitch(workspace_t *s);
static void update(workspace_t *s)
{
    /* Restyling a whole subtree each tick invalidates it even when values do
     * not change. Once the final state has been applied, keep only the
     * perpetual effects and leave the rest of the page untouched. */
    if (s->settled) {
        if (meshcore_motion_animated())
            glitch(s);
        if (signal_animated(s) && meshcore_motion_animated())
            lv_obj_invalidate(s->signal);
        return;
    }
    decipher(s);
    const char *text = pages[s->page].breadcrumb;
    uint8_t n = (uint8_t)LV_MIN(s->elapsed / 48, LV_MIN(strlen(text), sizeof(s->typed_text) - 1));
    if (n != s->typed_count || s->elapsed == 0) {
        memcpy(s->typed_text, text, n);
        s->typed_text[n] = '\0';
        s->typed_count = n;
        lv_label_set_text_static(s->typed, s->typed_text);
        lv_obj_update_layout(s->typed);
    }
    fade(s->title, s->elapsed, 0, 500);
    fade(s->header, s->elapsed, 100, 550);
    fade(s->description, s->elapsed, 150, 650);
    fade(s->body, s->elapsed, 480, 700);
    meshcore_radar_set_opacity(s->radar, lv_obj_get_style_opa(s->body, 0));
    for (unsigned int i = 0; i < s->card_count; ++i) {
        s->progress[i] = reveal(s->elapsed, 100 + 170 * i);
        lv_obj_set_width(s->clips[i], LV_MAX(1, s->card_width * s->progress[i] / 1000));
        opacity_tree(s->clips[i], (lv_opa_t)(s->progress[i] * 255 / 1000));
        if (s->elapsed < 100U + 170U * i + 700U)
            lv_obj_invalidate(s->cards[i]);
    }
    lv_obj_invalidate(s->signal);
    /* This pass applied the final values; later ticks skip them. */
    s->settled = s->elapsed >= opening_end(s);
}
/* ---- Subtitle: decipher, then glitch --------------------------------------
 * Letters and digits resolve left to right within DECIPHER_MS, after a
 * short delay, as if decrypted; spaces and punctuation stay. Afterwards the
 * line glitches in bursts of 3 to 6 images (35-80 ms each), every
 * 0.6-1.8 s: it is cut into 3 to 7 horizontal bands shifted sideways by up
 * to GLITCH_SHIFT px, one of them sometimes torn by up to GLITCH_TEAR px,
 * with up to three thin dashes across it and often a ghost copy. Same font
 * and colour; between bursts the line is clean. Only the subtitle label is
 * redrawn, and only when the image changes. */
#define DECIPHER_START_MS 150U
#define DECIPHER_MS 600U
#define SCRAMBLE_FRAME_MS 33U
static const char noise_glyphs[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789#%&*+=<>$@";
static uint32_t noise(workspace_t *s)
{
    uint32_t x = s->noise != 0 ? s->noise : 0x2545F491U;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->noise = x;
    return x;
}
static bool scramblable(char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
static char glyph(workspace_t *s) { return noise_glyphs[noise(s) % (sizeof(noise_glyphs) - 1U)]; }
static int32_t span(workspace_t *s, int32_t low, int32_t high) /* in [low, high] */
{
    return low + (int32_t)(noise(s) % (uint32_t)(high - low + 1));
}
static void show_description(workspace_t *s)
{
    if (strcmp(lv_label_get_text(s->description), s->subtitle) != 0)
        lv_label_set_text(s->description, s->subtitle);
}
static void decipher(workspace_t *s)
{
    const char *source = pages[s->page].description;
    size_t n = LV_MIN(strlen(source), sizeof(s->subtitle) - 1U);
    uint32_t t = s->elapsed <= DECIPHER_START_MS ? 0 : s->elapsed - DECIPHER_START_MS;
    size_t done = t >= DECIPHER_MS ? n : n * t / DECIPHER_MS;
    uint32_t frame = s->elapsed / SCRAMBLE_FRAME_MS;
    if (done < n && frame == s->scramble_frame && s->elapsed != 0)
        return; /* glyphs change at 30 images per second, no faster */
    s->scramble_frame = frame;
    for (size_t i = 0; i < n; ++i)
        s->subtitle[i] = i < done || !scramblable(source[i]) ? source[i] : glyph(s);
    s->subtitle[n] = '\0';
    show_description(s);
    if (done == n) {
        s->glitching = false;
        s->glitch_next = s->elapsed + 400U + noise(s) % 700U;
    }
}
/* A new glitch image: bands, dashes, maybe a ghost. */
static void glitch_image(workspace_t *s)
{
    int32_t width = LV_MAX(lv_obj_get_content_width(s->description), 40);
    s->slice_count = (uint8_t)span(s, 3, GLITCH_SLICES);
    s->slice_cut[0] = 0;
    s->slice_cut[s->slice_count] = 100;
    for (uint8_t i = 1; i < s->slice_count; ++i) /* increasing cuts, every band visible */
        s->slice_cut[i] = (uint8_t)span(s, s->slice_cut[i - 1] + 6, 100 - 6 * (s->slice_count - i));
    bool moved = false;
    for (uint8_t i = 0; i < s->slice_count; ++i) {
        s->slice_dx[i] = noise(s) % 10U < 3U ? 0 : (int8_t)span(s, -GLITCH_SHIFT, GLITCH_SHIFT);
        moved = moved || LV_ABS(s->slice_dx[i]) >= 4;
    }
    if (!moved)
        s->slice_dx[span(s, 0, s->slice_count - 1)] = (int8_t)(noise(s) % 2U ? 7 : -7);
    if (noise(s) % 3U == 0) /* a torn band */
        s->slice_dx[span(s, 0, s->slice_count - 1)] =
            (int8_t)(noise(s) % 2U ? span(s, 12, GLITCH_TEAR) : -span(s, 12, GLITCH_TEAR));
    s->dash_count = (uint8_t)(noise(s) % 10U < 2U ? 0 : span(s, 1, GLITCH_DASHES));
    for (uint8_t i = 0; i < s->dash_count; ++i) {
        s->dash_y[i] = (uint8_t)span(s, 20, 80);
        s->dash_w[i] = (int16_t)span(s, 12, LV_MAX(14, width / 3));
        s->dash_x[i] = (int16_t)span(s, -GLITCH_REACH / 2, width + GLITCH_REACH - s->dash_w[i]);
    }
    s->ghost_dx = noise(s) % 5U < 2U ? (int8_t)(noise(s) % 2U ? span(s, 10, 22) : -span(s, 10, 22)) : 0;
    s->glitch_until = s->elapsed + 35U + noise(s) % 46U;
}
static void glitch(workspace_t *s)
{
    if (lv_obj_is_hidden(s->description))
        return;
    if (s->glitching) {
        if ((int32_t)(s->elapsed - s->glitch_until) < 0)
            return;
        if (s->glitch_frames > 0) {
            --s->glitch_frames;
            glitch_image(s);
        } else {
            s->glitching = false;
            s->glitch_next = s->elapsed + 600U + noise(s) % 1200U;
            lv_obj_set_style_text_opa(s->description, LV_OPA_COVER, 0);
        }
        lv_obj_invalidate(s->description);
    } else if ((int32_t)(s->elapsed - s->glitch_next) >= 0) {
        s->glitching = true;
        s->glitch_frames = (uint8_t)span(s, 2, 5); /* 3 to 6 images */
        glitch_image(s);
        /* The label draws nothing itself: draw_subtitle paints the bands. */
        lv_obj_set_style_text_opa(s->description, LV_OPA_TRANSP, 0);
        lv_obj_invalidate(s->description);
    }
}
/* lv_area_intersect() is private in this LVGL. */
static bool intersect(lv_area_t *out, const lv_area_t *a, const lv_area_t *b)
{
    out->x1 = LV_MAX(a->x1, b->x1);
    out->y1 = LV_MAX(a->y1, b->y1);
    out->x2 = LV_MIN(a->x2, b->x2);
    out->y2 = LV_MIN(a->y2, b->y2);
    return out->x1 <= out->x2 && out->y1 <= out->y2;
}
static void draw_subtitle(lv_event_t *e)
{
    workspace_t *s = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_DRAW_MAIN_END || !s->glitching)
        return;
    lv_obj_t *obj = lv_event_get_current_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t coords, saved = layer->_clip_area;
    lv_obj_get_content_coords(obj, &coords); /* the text, inside the side padding */
    /* By hand: with text_opa at 0, lv_obj_init_draw_label_dsc() stops early. */
    lv_draw_label_dsc_t text;
    lv_draw_label_dsc_init(&text);
    text.color = lv_obj_get_style_text_color(obj, LV_PART_MAIN);
    text.font = lv_obj_get_style_text_font(obj, LV_PART_MAIN);
    text.letter_space = lv_obj_get_style_text_letter_space(obj, LV_PART_MAIN);
    text.line_space = lv_obj_get_style_text_line_space(obj, LV_PART_MAIN);
    text.text = lv_label_get_text(obj);
    int32_t height = lv_area_get_height(&coords);
    if (s->ghost_dx != 0) { /* faint copy first, under the bands */
        lv_area_t a = coords;
        lv_area_move(&a, s->ghost_dx, 0);
        text.opa = 95;
        lv_draw_label(layer, &text, &a);
    }
    text.opa = LV_OPA_COVER;
    for (uint8_t i = 0; i < s->slice_count; ++i) {
        lv_area_t band = {coords.x1 - GLITCH_REACH, coords.y1 + height * s->slice_cut[i] / 100,
                          coords.x2 + GLITCH_REACH, coords.y1 + height * s->slice_cut[i + 1] / 100 - 1};
        lv_area_t clip, a = coords;
        if (band.y2 < band.y1 || !intersect(&clip, &saved, &band))
            continue;
        layer->_clip_area = clip;
        lv_area_move(&a, s->slice_dx[i], 0);
        lv_draw_label(layer, &text, &a);
    }
    layer->_clip_area = saved;
    lv_draw_rect_dsc_t dash;
    lv_draw_rect_dsc_init(&dash);
    dash.bg_color = text.color;
    dash.bg_opa = LV_OPA_COVER;
    for (uint8_t i = 0; i < s->dash_count; ++i) {
        int32_t y = coords.y1 + height * s->dash_y[i] / 100;
        int32_t thick = i == 0 ? 2 : 1;
        lv_area_t a = {coords.x1 + s->dash_x[i], y, coords.x1 + s->dash_x[i] + s->dash_w[i] - 1, y + thick - 1};
        lv_draw_rect(layer, &dash, &a);
    }
}
static void timer(lv_timer_t *t)
{
    workspace_t *s = lv_timer_get_user_data(t);
    if (!lv_obj_is_visible(s->root)) {
        lv_timer_pause(t);
        return;
    }
    s->elapsed = lv_tick_get() - s->epoch;
    update(s);
}
/* Module indicator timings. */
#define ANNOUNCE_MS 1200U /* burst when the module becomes connected */
#define WAVE_MS 2800U     /* permanent waves while connected */
#define SPIN_MS 1000U     /* spinner while connecting */
static void draw_dot(lv_layer_t *layer, lv_point_t c, int32_t r, uint32_t color, lv_opa_t opa, bool glow)
{
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.radius = LV_RADIUS_CIRCLE;
    dot.bg_color = lv_color_hex(color);
    dot.bg_opa = opa;
    if (glow) {
        dot.shadow_color = lv_color_hex(0xAC6FFF);
        dot.shadow_width = 14;
        dot.shadow_opa = (lv_opa_t)(100U * opa / 255U);
    }
    lv_area_t b = {c.x - r, c.y - r, c.x + r - 1, c.y + r - 1};
    lv_draw_rect(layer, &dot, &b);
}
static void draw_signal(lv_event_t *e)
{
    workspace_t *s = lv_event_get_user_data(e);
    if (lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        lv_event_set_ext_draw_size(e, 18); /* room for the connection burst */
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_DRAW_MAIN)
        return;
    lv_layer_t *layer = lv_event_get_layer(e);
    if (layer == NULL)
        return;
    lv_area_t a;
    lv_obj_get_coords(s->signal, &a);
    lv_point_t center = {a.x1 + 24, a.y1 + 24};
    uint32_t t = lv_tick_get() - s->link_since;
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.center = center;
    arc.start_angle = 0;
    arc.end_angle = 360;
    arc.width = 1;
    arc.color = lv_color_hex(0xA66BFF);
    switch (s->link) {
    case MESHCORE_LINK_CONNECTED:
        if (t < ANNOUNCE_MS) {
            /* Announcement: one bright ring sweeping outwards. */
            uint32_t q = curve(t, ANNOUNCE_MS, .2f, .75f, .25f, 1);
            arc.radius = (uint16_t)(5 + 37 * q / 1000);
            arc.width = (int32_t)(3 - 2 * q / 1000);
            arc.color = lv_color_hex(0xD9B8FF);
            arc.opa = (lv_opa_t)(255U * (1000U - q) / 1000U);
            lv_draw_arc(layer, &arc);
            draw_dot(layer, center, 4 + (int32_t)(3 * (1000U - q) / 1000U), 0xE2CCFF, LV_OPA_COVER, true);
            return;
        }
        /* Then the permanent waves of the V3 indicator. */
        for (unsigned int i = 0; i < 2; ++i) {
            uint32_t since = t - ANNOUNCE_MS;
            if (since < 1400 * i)
                continue;
            uint32_t p = (since - 1400 * i) % WAVE_MS;
            uint32_t q = curve(p, WAVE_MS, 0, 0, .58f, 1);
            arc.radius = (uint16_t)(4 + 23 * q / 1000);
            arc.opa = (lv_opa_t)(p < 560 ? p * 204 / 560 : (WAVE_MS - p) * 204 / 2240);
            lv_draw_arc(layer, &arc);
        }
        draw_dot(layer, center, 4, 0xC995FF, LV_OPA_COVER, true);
        return;
    case MESHCORE_LINK_CONNECTING: {
        /* Transition: faint ring, rotating quarter arc, breathing dot. */
        arc.radius = 12;
        arc.opa = 60;
        lv_draw_arc(layer, &arc);
        int32_t start = (int32_t)(t % SPIN_MS * 360U / SPIN_MS);
        arc.start_angle = start;
        arc.end_angle = start + 100;
        arc.width = 2;
        arc.rounded = 1;
        arc.opa = LV_OPA_COVER;
        lv_draw_arc(layer, &arc);
        uint32_t phase = t % 1000U;
        lv_opa_t breath = (lv_opa_t)(110U + 145U * (phase < 500U ? phase : 1000U - phase) / 500U);
        draw_dot(layer, center, 4, 0xC995FF, breath, false);
        return;
    }
    case MESHCORE_LINK_ERROR:
        arc.radius = 12;
        arc.color = lv_color_hex(0xFF7A8A);
        arc.opa = 120;
        lv_draw_arc(layer, &arc);
        draw_dot(layer, center, 4, 0xFF7A8A, LV_OPA_COVER, false);
        return;
    default:
        /* No module: quiet, static. */
        arc.radius = 12;
        arc.color = lv_color_hex(0x5C5070);
        arc.opa = 90;
        lv_draw_arc(layer, &arc);
        draw_dot(layer, center, 4, 0x5C5070, LV_OPA_COVER, false);
        return;
    }
}
static void draw_card(lv_event_t *e)
{
    workspace_t *s = lv_event_get_user_data(e);
    lv_obj_t *card = lv_event_get_current_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (layer == NULL)
        return;
    unsigned int i = 0;
    while (i < s->card_count && s->cards[i] != card)
        ++i;
    if (i == s->card_count)
        return;
    lv_area_t a;
    lv_obj_get_coords(card, &a);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(0xBB88FF);
    d.bg_opa = 190;
    d.bg_grad.dir = LV_GRAD_DIR_HOR;
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0].color = d.bg_color;
    d.bg_grad.stops[0].opa = 190;
    d.bg_grad.stops[1].color = d.bg_color;
    d.bg_grad.stops[1].opa = 0;
    d.bg_grad.stops[1].frac = 255;
    lv_area_t line = {a.x1, a.y1, a.x1 + lv_area_get_width(&a) * 3 / 4, a.y1};
    lv_draw_rect(layer, &d, &line);
    if (pages[s->page].tiles && i < MESHCORE_OPTIONS_ICON_COUNT) {
        bool on = s->selected == (int)i;
        uint32_t colour = on ? 0xF0E8FF : 0x8F82A9;
        if (s->compact)
            meshcore_options_icon_draw(layer, (meshcore_options_icon_t)i, (a.x1 + a.x2) / 2, a.y1 + 28, 26, 2, colour);
        else /* left of the name (layout) */
            meshcore_options_icon_draw(layer, (meshcore_options_icon_t)i,
                                       a.x1 + lv_obj_get_x(lv_obj_get_child(card, 0)) - 10 - STRIP_ICON / 2,
                                       (a.y1 + a.y2) / 2, STRIP_ICON, 2, colour);
    }
    uint32_t delay = 100 + 170 * i;
    if (s->elapsed > delay && s->elapsed < delay + 670) {
        uint32_t p = s->elapsed - delay;
        uint32_t q = curve(p, 670, 0, 0, .58f, 1);
        int32_t w = lv_area_get_width(&a),
                x = a.x1 + w / 2 - w * 13 / 10 + (int32_t)(w * 26 / 10) * (int32_t)q / 1000;
        d.bg_grad.dir = LV_GRAD_DIR_NONE;
        d.bg_opa = (lv_opa_t)((1000 - q) * 85 / 1000);
        d.bg_color = lv_color_hex(0xC49CFF);
        lv_area_t beam = {x - 15, a.y1 + 1, x + 1, a.y2 - 1};
        lv_draw_rect(layer, &d, &beam);
        d.bg_opa = (lv_opa_t)((1000 - q) * 150 / 1000);
        beam.x1 = x;
        beam.x2 = x + 1;
        lv_draw_rect(layer, &d, &beam);
    }
}
static void root_event(lv_event_t *e)
{
    workspace_t *s = lv_event_get_user_data(e);
    if (lv_event_get_target(e) != s->root)
        return;
    if (lv_event_get_code(e) == LV_EVENT_DELETE) {
        lv_obj_set_user_data(s->root, NULL);
        meshcore_radar_set_active(s->radar, false);
        if (s->timer != NULL)
            lv_timer_delete(s->timer);
        lv_free(s);
    } else if (lv_event_get_code(e) == LV_EVENT_SIZE_CHANGED && s->body != NULL) {
        /* layout() resets clip widths: reapply all. */
        s->settled = false;
        layout(s);
        update(s);
    }
}
static void radar_deleted(lv_event_t *e)
{
    if (lv_event_get_target(e) != lv_event_get_current_target(e))
        return;
    workspace_t *s = state(lv_event_get_user_data(e));
    if (s)
        s->radar = NULL;
}
lv_obj_t *meshcore_workspace_create(lv_obj_t *parent, unsigned int page)
{
    if (parent == NULL || page >= sizeof(pages) / sizeof(pages[0]))
        return NULL;
    lv_obj_t *root = meshcore_ui_panel(parent);
    if (root == NULL)
        return NULL;
    workspace_t *s = lv_zalloc(sizeof(*s));
    if (s == NULL) {
        lv_obj_delete(root);
        return NULL;
    }
    s->root = root;
    s->page = page;
    s->compact = meshcore_ui_compact(root);
    lv_obj_set_user_data(root, s);
    if (lv_obj_add_event_cb(root, root_event, LV_EVENT_ALL, s) == NULL) {
        lv_obj_set_user_data(root, NULL);
        lv_free(s);
        lv_obj_delete(root);
        return NULL;
    }
    lv_obj_set_size(root, lv_pct(100), lv_pct(100));
    const lv_font_t *mono = meshcore_typography_mono();
    s->section = label(root, pages[page].section, mono, 0xBC9EFF, s->compact ? 0 : 2);
    s->secure = label(root, "MESHCORE", mono, 0xA69ABA, 2);
    s->divider = meshcore_ui_panel(root);
    s->typed =
        label(root, "", s->compact ? mono : meshcore_typography_terminal(), 0xBFC1DD, s->compact ? 1 : 2);
    s->title =
        label(root, pages[page].title, meshcore_typography_hero(s->compact), 0xF3EFFF, s->compact ? 1 : 6);
    s->description = label(root, pages[page].description, mono, 0x9D96B3, 0);
    s->signal = meshcore_ui_panel(root);
    if (!s->section || !s->secure || !s->divider || !s->typed || !s->title || !s->description ||
        !s->signal || lv_obj_add_event_cb(s->description, draw_subtitle, LV_EVENT_ALL, s) == NULL)
        goto fail;
    lv_obj_set_style_pad_hor(s->description, GLITCH_REACH, 0);
    lv_obj_set_style_bg_color(s->divider, lv_color_hex(0x645077), 0);
    lv_obj_set_style_bg_opa(s->divider, 110, 0);
    s->signal_width = s->compact ? 120 : 132;
    lv_obj_set_size(s->signal, s->signal_width, 48);
    s->status = label(s->signal, "", mono, 0xCBB8EA, s->compact ? 0 : 1);
    if (s->status == NULL || lv_obj_add_event_cb(s->signal, draw_signal, LV_EVENT_ALL, s) == NULL)
        goto fail;
    lv_obj_refresh_ext_draw_size(s->signal);
    lv_obj_set_pos(s->status, 38, 17);
    s->link = MESHCORE_LINK_DISCONNECTED;
    s->link_since = lv_tick_get();
    static const char *const numbers[] = {"01", "02", "03", "04"};
    s->card_count = LV_MIN(pages[page].count, MAX_CARDS);
    for (unsigned int i = 0; i < s->card_count; ++i) {
        s->slots[i] = meshcore_ui_panel(root);
        if (!s->slots[i])
            goto fail;
        s->clips[i] = meshcore_ui_panel(s->slots[i]);
        if (!s->clips[i])
            goto fail;
        s->cards[i] = meshcore_ui_panel(s->clips[i]);
        if (!s->cards[i])
            goto fail;
        lv_obj_t *c = s->cards[i];
        lv_obj_set_style_bg_color(c, lv_color_hex(0x191123), 0);
        lv_obj_set_style_bg_opa(c, 175, 0);
        lv_obj_set_style_bg_grad_color(c, lv_color_hex(0x0A0A13), 0);
        lv_obj_set_style_bg_grad_dir(c, LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_bg_main_opa(c, 255, 0);
        lv_obj_set_style_bg_grad_opa(c, 255, 0);
        lv_obj_set_style_bg_main_stop(c, 0, 0);
        lv_obj_set_style_bg_grad_stop(c, 255, 0);
        lv_obj_set_style_border_width(c, 1, 0);
        lv_obj_set_style_border_color(c, lv_color_hex(0x40334F), 0);
        bool tiles = pages[page].tiles;
        /* Wide layout: a 32 px strip, name and value on one line. */
        const char *name = (tiles || !s->compact) && pages[page].short_labels[i] != NULL ? pages[page].short_labels[i]
                                                                                           : pages[page].labels[i];
        lv_obj_t *lab = label(c, name, s->compact ? meshcore_typography_micro() : meshcore_typography_controls(),
                              tiles ? 0x8F82A9 : 0x998DA9, s->compact ? 0 : 1);
        if (lab != NULL) {
            if (tiles && s->compact)
                lv_obj_set_style_text_align(lab, LV_TEXT_ALIGN_CENTER, 0);
            if (tiles || !s->compact)
                lv_label_set_long_mode(lab, LV_LABEL_LONG_MODE_CLIP);
        }
        if (lab == NULL ||
            label(c, pages[page].values[i],
                  s->compact ? meshcore_typography_navigation(320) : meshcore_typography_value(false), 0xE9DDFF,
                  0) == NULL ||
            label(c, numbers[i], mono, 0x77539E, 0) == NULL)
            goto fail;
        if (pages[page].units[i] != NULL &&
            label(c, pages[page].units[i], meshcore_typography_terminal(), 0xB2A6C8, 0) == NULL)
            goto fail;
        if (lv_obj_add_event_cb(c, draw_card, LV_EVENT_DRAW_POST, s) == NULL)
            goto fail;
    }
    s->body = meshcore_ui_panel(root);
    s->stage = meshcore_ui_panel(root);
    s->header = meshcore_ui_panel(root);
    if (!s->body || !s->stage || !s->header)
        goto fail;
    lv_obj_set_size(s->header, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s->header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s->header, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s->header, s->compact ? 6 : 14, 0);
    s->selected = -1;
    s->timer = lv_timer_create(timer, 16, s);
    if (!s->timer)
        goto fail;
    lv_timer_pause(s->timer);
    lv_obj_update_layout(root);
    meshcore_workspace_set_identity(root, NULL);
    place_signal(s);
    layout(s);
    update(s);
    return root;
fail:
    LV_LOG_ERROR("Cannot assemble Vector workspace");
    lv_obj_delete(root);
    return NULL;
}
lv_obj_t *meshcore_workspace_body(lv_obj_t *root)
{
    workspace_t *s = state(root);
    return s ? s->body : NULL;
}
lv_obj_t *meshcore_workspace_stage(lv_obj_t *root)
{
    workspace_t *s = state(root);
    return s ? s->stage : NULL;
}
void meshcore_workspace_set_staged(lv_obj_t *root, bool staged)
{
    workspace_t *s = state(root);
    if (!s || s->staged == staged)
        return;
    s->staged = staged;
    layout(s);
}
void meshcore_workspace_set_backdrop(lv_obj_t *root, bool backdrop)
{
    workspace_t *s = state(root);
    if (!s || s->backdrop == backdrop)
        return;
    s->backdrop = backdrop;
    /* First child: everything else of the page draws over it. */
    lv_obj_move_to_index(s->body, backdrop ? 0 : (int32_t)lv_obj_get_index(s->stage) - 1);
    layout(s);
}
void meshcore_workspace_set_cardless(lv_obj_t *root, bool cardless)
{
    workspace_t *s = state(root);
    if (!s || s->cardless == cardless)
        return;
    s->cardless = cardless;
    layout(s);
}
void meshcore_workspace_set_headless(lv_obj_t *root, bool headless)
{
    workspace_t *s = state(root);
    if (!s || s->headless == headless)
        return;
    s->headless = headless;
    layout(s);
}
bool meshcore_workspace_is_staged(lv_obj_t *root)
{
    workspace_t *s = state(root);
    return s != NULL && s->staged;
}
lv_obj_t *meshcore_workspace_card(lv_obj_t *root, unsigned int index)
{
    workspace_t *s = state(root);
    return s && index < s->card_count ? s->slots[index] : NULL;
}
void meshcore_workspace_set_card_selected(lv_obj_t *root, int index)
{
    workspace_t *s = state(root);
    if (!s || index == s->selected || index < -1 || index >= (int)s->card_count)
        return;
    /* Restyle only the two cards that change. */
    int changed[2] = {s->selected, index};
    s->selected = index;
    for (unsigned int k = 0; k < 2; ++k) {
        if (changed[k] < 0)
            continue;
        bool on = changed[k] == index;
        lv_obj_t *card = s->cards[changed[k]];
        if (pages[s->page].tiles) { /* filled violet, bright: where you are */
            lv_obj_set_style_border_color(card, lv_color_hex(on ? 0xC99AFF : 0x40334F), 0);
            lv_obj_set_style_border_width(card, on ? 2 : 1, 0);
            lv_obj_set_style_bg_color(card, lv_color_hex(on ? 0x4A2A80 : 0x191123), 0);
            lv_obj_set_style_bg_grad_color(card, lv_color_hex(on ? 0x2A1650 : 0x0A0A13), 0);
            lv_obj_set_style_text_color(lv_obj_get_child(card, 0), lv_color_hex(on ? 0xF0E8FF : 0x8F82A9), 0);
            lv_obj_invalidate(card); /* the icon's colour */
            continue;
        }
        lv_obj_set_style_border_color(card, lv_color_hex(on ? 0xB58CF0 : 0x40334F), 0);
        lv_obj_set_style_border_width(card, on ? 2 : 1, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(card, 0), lv_color_hex(on ? 0xD9C4FF : 0x998DA9), 0);
    }
}
int meshcore_workspace_card_selected(lv_obj_t *root)
{
    workspace_t *s = state(root);
    return s ? s->selected : -1;
}
lv_obj_t *meshcore_workspace_radar(lv_obj_t *root)
{
    workspace_t *s = state(root);
    return s ? s->radar : NULL;
}
void meshcore_workspace_set_radar(lv_obj_t *root, lv_obj_t *radar)
{
    workspace_t *s = state(root);
    if (!s || !radar)
        return;
    if(s->radar==radar) return;
    lv_obj_t * owner=lv_obj_get_parent(radar);
    while(owner && owner!=root) owner=lv_obj_get_parent(owner);
    if(owner!=root || s->radar!=NULL) {
        LV_LOG_ERROR("Workspace radar must be its single owned descendant");
        return;
    }
    if (lv_obj_add_event_cb(radar, radar_deleted, LV_EVENT_DELETE, root) == NULL) {
        LV_LOG_ERROR("Cannot watch radar lifetime");
        return;
    }
    s->radar = radar;
}
void meshcore_workspace_replay(lv_obj_t *root)
{
    workspace_t *s = state(root);
    if (!s)
        return;
    s->epoch = lv_tick_get();
    /* Still motion (the Tab5): the page appears in its final state at once;
     * its opening would repaint it whole for more than a second. */
    if (!meshcore_motion_animated())
        s->epoch -= opening_end(s);
    s->elapsed = lv_tick_get() - s->epoch;
    s->settled = false;
    s->glitching = false;
    s->noise = 0x9E3779B9U ^ (s->page * 0x85EBCA6BU) ^ s->epoch; /* never 0: odd constant */
    if (s->noise == 0)
        s->noise = 0x2545F491U;
    update(s);
}
void meshcore_workspace_set_active(lv_obj_t *root, bool active)
{
    workspace_t *s = state(root);
    if (!s || !s->timer)
        return;
    if (active && !s->active) {
        meshcore_workspace_replay(root);
        lv_timer_reset(s->timer);
        lv_timer_resume(s->timer);
    } else if (!active)
        lv_timer_pause(s->timer);
    s->active = active;
    meshcore_radar_set_active(s->radar, active);
}
/* Shared by the radio and messages setters: update texts, re-place units. */
static void set_card_texts(workspace_t *s, char text[][12])
{
    bool changed = false;
    for (unsigned int i = 0; i < s->card_count; ++i) {
        lv_obj_t *value = lv_obj_get_child(s->cards[i], 1);
        if (strcmp(lv_label_get_text(value), text[i]) != 0) {
            lv_label_set_text(value, text[i]); /* copied by LVGL */
            changed = true;
        }
    }
    if (changed && lv_obj_get_width(s->root) > 0)
        layout(s); /* units follow the value width */
}
/* "869.618": MHz with kHz resolution. */
void meshcore_workspace_format_frequency(uint32_t hz, char out[12])
{
    uint32_t khz = (hz + 500U) / 1000U;
    snprintf(out, 12, "%lu.%03lu", (unsigned long)(khz / 1000U), (unsigned long)(khz % 1000U));
}
/* "62.5", "125", "31.25", "7.8": kHz without trailing zeros. */
void meshcore_workspace_format_bandwidth(uint32_t hz, char out[12])
{
    snprintf(out, 12, "%lu.%03lu", (unsigned long)(hz / 1000U), (unsigned long)(hz % 1000U));
    size_t n = strlen(out);
    while (n > 0 && out[n - 1] == '0')
        out[--n] = '\0';
    if (n > 0 && out[n - 1] == '.')
        out[n - 1] = '\0';
}
void meshcore_workspace_set_radio(lv_obj_t *root, const meshcore_radio_config_t *radio)
{
    workspace_t *s = state(root);
    if (!s || s->page != RADIO_PAGE)
        return;
    char text[MAX_CARDS][12];
    if (radio != NULL && meshcore_model_radio_valid(radio)) {
        meshcore_workspace_format_frequency(radio->frequency_hz, text[0]);
        snprintf(text[1], sizeof(text[1]), "SF%u", (unsigned int)radio->spreading_factor);
        snprintf(text[2], sizeof(text[2]), "4/%u", (unsigned int)radio->coding_rate);
        meshcore_workspace_format_bandwidth(radio->bandwidth_hz, text[3]);
    } else {
        for (unsigned int i = 0; i < MAX_CARDS; ++i)
            snprintf(text[i], sizeof(text[i]), "—");
    }
    set_card_texts(s, text);
}
void meshcore_workspace_set_card_value(lv_obj_t *root, unsigned int index, const char *value, const char *unit)
{
    workspace_t *s = state(root);
    if (!s || index >= s->card_count || value == NULL)
        return;
    char text[MAX_CARDS][12];
    for (unsigned int i = 0; i < s->card_count; ++i)
        snprintf(text[i], sizeof(text[i]), "%s", lv_label_get_text(lv_obj_get_child(s->cards[i], 1)));
    snprintf(text[index], sizeof(text[index]), "%s", value);
    lv_obj_t *u = lv_obj_get_child_count(s->cards[index]) > 3 ? lv_obj_get_child(s->cards[index], 3) : NULL;
    if (u != NULL && unit != NULL && strcmp(lv_label_get_text(u), unit) != 0) {
        lv_label_set_text(u, unit);
        if (lv_obj_get_width(s->root) > 0)
            layout(s);
    }
    set_card_texts(s, text);
}
static void set_counts(workspace_t *s, int a, int b, int c)
{
    char text[MAX_CARDS][12];
    const int values[3] = {a, b, c};
    for (unsigned int i = 0; i < 3; ++i) {
        if (values[i] < 0)
            snprintf(text[i], sizeof(text[i]), "—");
        else
            snprintf(text[i], sizeof(text[i]), "%d", values[i] > 99999 ? 99999 : values[i]);
    }
    set_card_texts(s, text);
}
void meshcore_workspace_set_messages(lv_obj_t *root, int channels, int unread, int rooms)
{
    workspace_t *s = state(root);
    if (s && s->page == MESSAGES_PAGE)
        set_counts(s, channels, unread, rooms);
}
void meshcore_workspace_set_contacts(lv_obj_t *root, int clients, int repeaters, int rooms)
{
    workspace_t *s = state(root);
    if (s && s->page == CONTACTS_PAGE)
        set_counts(s, clients, repeaters, rooms);
}
lv_obj_t *meshcore_workspace_header(lv_obj_t *root)
{
    workspace_t *s = state(root);
    return s ? s->header : NULL;
}
void meshcore_workspace_header_changed(lv_obj_t *root)
{
    workspace_t *s = state(root);
    if (s && lv_obj_get_width(s->root) > 0)
        layout(s);
}
void meshcore_workspace_set_identity(lv_obj_t *root, const char *name)
{
    workspace_t *s = state(root);
    if (!s)
        return;
    char text[sizeof(s->identity)];
    if (name != NULL && name[0] != '\0' && meshcore_model_name_valid(name))
        snprintf(text, sizeof(text), "%s • MESHCORE", name);
    else
        snprintf(text, sizeof(text), "MESHCORE");
    if (s->identity_width > 0 && strcmp(text, s->identity) == 0)
        return;
    memcpy(s->identity, text, sizeof(text));
    lv_label_set_text_static(s->secure, s->identity);
    lv_point_t size;
    lv_text_get_size(&size, s->identity, lv_obj_get_style_text_font(s->secure, 0),
                     lv_obj_get_style_text_letter_space(s->secure, 0), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    s->identity_width = size.x + 1;
    lv_obj_set_width(s->secure, s->identity_width);
    if (lv_obj_get_width(s->root) > 0 && s->body != NULL)
        layout(s);
}
void meshcore_workspace_set_link(lv_obj_t *root, meshcore_link_state_t link)
{
    workspace_t *s = state(root);
    if (!s || (unsigned int)link > (unsigned int)MESHCORE_LINK_ERROR || link == s->link)
        return;
    s->link = link;
    s->link_since = lv_tick_get(); /* restarts the burst or the spinner */
    place_signal(s);
}
bool meshcore_workspace_snapshot(lv_obj_t *root, meshcore_workspace_snapshot_t *out)
{
    workspace_t *s = state(root);
    if (!s || !out)
        return false;
    *out = (meshcore_workspace_snapshot_t){.elapsed_ms = s->elapsed,
                                           .typed_characters = s->typed_count,
                                           .running = s->active,
                                           .settled = s->settled,
                                           .link = s->link,
                                           .announce = s->link != MESHCORE_LINK_CONNECTED ||
                                                               lv_tick_get() - s->link_since >= ANNOUNCE_MS
                                                           ? 1000
                                                           : (uint16_t)((lv_tick_get() - s->link_since) * 1000U /
                                                                        ANNOUNCE_MS),
                                           .glitching = s->glitching,
                                           .glitch_slices = s->glitching ? s->slice_count : 0,
                                           .glitch_dashes = s->glitching ? s->dash_count : 0};
    for (uint8_t i = 0; s->glitching && i < s->slice_count; ++i)
        out->glitch_shift = (uint8_t)LV_MAX(out->glitch_shift, LV_ABS(s->slice_dx[i]));
    snprintf(out->description, sizeof(out->description), "%s", lv_label_get_text(s->description));
    memcpy(out->cards, s->progress, sizeof(out->cards));
    out->card_count = s->card_count;
    return true;
}
