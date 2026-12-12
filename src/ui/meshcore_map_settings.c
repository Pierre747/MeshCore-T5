#include "meshcore_map_settings.h"
#include "meshcore_gps_link.h"
#include "app/meshcore_tile_job.h"
#include "meshcore_field.h"
#include "meshcore_form.h"
#include "meshcore_keyboard.h"
#include "meshcore_map.h"
#include "meshcore_typography.h"
#include "meshcore_overlay.h"
#include "meshcore_ui_common.h"
#include "meshcore_workspace.h"
#include <stdio.h>
#include <string.h>

#define GEOAPIFY_TILES_PER_DAY 12000U /* 3000 free credits, 0.25 a tile */
#define REVEAL_MS 10000U   /* a key shown in full hides itself again */
#define CONFIRM_MS 4000U   /* SUPPRIMER waits this long for CONFIRMER */
#define CHECK_MS 700U      /* simulated answer delay */
#define KEYS MESHCORE_KEY_COUNT

static const meshcore_key_answer_t answers[4] = {MESHCORE_KEY_ANSWER_ACCEPTED, MESHCORE_KEY_ANSWER_REFUSED,
                                                 MESHCORE_KEY_ANSWER_QUOTA, MESHCORE_KEY_ANSWER_UNAVAILABLE};

typedef struct {
    lv_obj_t *workspace, *section, *name, *summary, *configure;
    lv_obj_t *scrim, *panel, *content, *close;
    lv_obj_t *basemaps, *row[MESHCORE_MAP_SETTINGS_ROWS];
    char ids[MESHCORE_MAP_SETTINGS_ROWS][48];
    unsigned int rows, permanent_rows;
    lv_obj_t *indicator, *strict, *keep, *cache_value, *cache_less, *cache_more, *used, *clear;
    lv_obj_t *prefetch, *prefetch_note, *radius[4], *zoom_value, *zoom_max_value, *zoom_min_less, *zoom_min_more, *zoom_max_less,
        *zoom_max_more, *estimate, *download, *download_note, *progress, *progress_note, *pause, *resume, *cancel;
    lv_obj_t *permanent;
    /* Position: GPS switch, fixed position (edited in the editor below). */
    lv_obj_t *gps_section, *gps, *ip, *ip_note, *gps_sats, *gps_note, *fixed_text, *fixed_edit, *fixed_clear, *position_note;
    bool editing_position;           /* the editor holds a position, not a key */
    char position_initial[MESHCORE_GEO_TEXT_SIZE]; /* text the editor opened with */
    /* API keys: one block per key, the simulated answer, the editor. */
    lv_obj_t *key_status[KEYS], *key_masked[KEYS], *key_show[KEYS], *key_edit[KEYS], *key_delete[KEYS],
        *key_check[KEYS], *keys_note, *answer_row, *answer[4], *check_note;
    lv_timer_t *reveal_timer[KEYS], *confirm_timer[KEYS], *check_timer[KEYS], *live_timer;
    bool revealed[KEYS], confirming[KEYS];
    uint32_t key_serial[KEYS], check_serial[KEYS];
    unsigned int answer_choice;
    lv_obj_t *editor, *editor_panel, *editor_title, *field, *editor_status, *editor_reveal, *editor_save,
        *editor_cancel, *keyboard;
    meshcore_key_id_t editing;
    bool editor_failed;
    bool compact;
} sheet_t;

static const unsigned int radii[4] = {5, 10, 25, 50};

/* Bytes in core5/cache: walking the card takes time, so it is measured
 * when the sheet opens and after VIDER, not at every update. */
static uint64_t cache_bytes;
static bool cache_known;

static uint64_t cache_used(bool measure)
{
    if (measure || !cache_known) {
        cache_bytes = meshcore_map_cache_used();
        cache_known = true;
    }
    return cache_bytes;
}

static sheet_t *state(lv_obj_t *section) { return section ? lv_obj_get_user_data(section) : NULL; }
static const lv_font_t *small(const sheet_t *s) { return s->compact ? meshcore_typography_micro() : meshcore_typography_mono(); }

/* ---- Building blocks ------------------------------------------------------------- */

static lv_obj_t *box(lv_obj_t *parent, bool clickable)
{
    lv_obj_t *b = lv_obj_create(parent);
    if (b == NULL)
        return NULL;
    meshcore_ui_surface(b);
    lv_obj_set_clickable(b, clickable);
    return b;
}

static lv_obj_t *text(lv_obj_t *parent, const char *value, const lv_font_t *font, uint32_t color, bool wrap)
{
    lv_obj_t *l = lv_label_create(parent);
    if (l == NULL)
        return NULL;
    lv_label_set_text(l, value);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    if (wrap) {
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(l, lv_pct(100));
    }
    return l;
}

static void set_text(lv_obj_t *label, const char *value)
{
    if (label != NULL && strcmp(lv_label_get_text(label), value) != 0)
        lv_label_set_text(label, value);
}

static lv_obj_t *button(sheet_t *s, lv_obj_t *parent, const char *label, bool primary, lv_event_cb_t cb)
{
    bool c = s->compact;
    lv_obj_t *b = box(parent, true);
    lv_obj_t *l = b ? text(b, label, c ? meshcore_typography_micro() : meshcore_typography_controls(), 0xF0E8FF, false)
                    : NULL;
    if (l == NULL || lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, s) == NULL)
        return NULL;
    lv_obj_set_size(b, LV_SIZE_CONTENT, c ? 28 : 40);
    lv_obj_set_style_pad_hor(b, c ? 8 : 16, 0);
    lv_obj_set_style_radius(b, 9, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(primary ? 0xC99AFF : 0x7B5BB0), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? 0x3B2368 : 0x1B1230), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x55349A), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(b, lv_color_hex(0xE2CCFF), LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x4A2C80), LV_STATE_CHECKED);
    lv_obj_set_style_opa(b, 100, LV_STATE_DISABLED);
    lv_obj_set_style_text_letter_space(l, 1, 0);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *row_of(lv_obj_t *parent, bool compact)
{
    lv_obj_t *r = box(parent, false);
    if (r == NULL)
        return NULL;
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, compact ? 4 : 10, 0);
    lv_obj_set_style_pad_row(r, compact ? 3 : 6, 0);
    return r;
}

static lv_obj_t *heading(sheet_t *s, const char *title)
{
    lv_obj_t *h = text(s->content, title, s->compact ? meshcore_typography_micro() : meshcore_typography_controls(),
                       0xC4A1FF, false);
    if (h != NULL) {
        lv_obj_set_style_text_letter_space(h, 2, 0);
        lv_obj_set_style_pad_top(h, s->compact ? 6 : 12, 0);
    }
    return h;
}

static lv_obj_t *toggle(sheet_t *s, lv_obj_t *parent, const char *label, lv_event_cb_t cb)
{
    lv_obj_t *r = row_of(parent, s->compact);
    lv_obj_t *sw = r ? lv_switch_create(r) : NULL;
    lv_obj_t *l = sw ? text(r, label, small(s), 0xE6DCF7, false) : NULL;
    if (l == NULL || lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, s) == NULL)
        return NULL;
    lv_obj_set_size(sw, s->compact ? 34 : 50, s->compact ? 18 : 26);
    lv_obj_set_style_bg_color(sw, lv_color_hex(0x2A1F3D), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, lv_color_hex(0x9A5DFF), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, lv_color_hex(0xF0E8FF), LV_PART_KNOB);
    lv_obj_set_style_opa(sw, 100, LV_STATE_DISABLED);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(l, 0);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    return sw;
}

/* ---- Settings changes ------------------------------------------------------------- */

static void refresh(sheet_t *s);

static void change(sheet_t *s, void (*edit)(meshcore_map_config_t *, sheet_t *, lv_obj_t *), lv_obj_t *target)
{
    meshcore_map_config_t c = *meshcore_map_config();
    edit(&c, s, target);
    meshcore_map_set_config(&c);
    refresh(s);
}

static void edit_switches(meshcore_map_config_t *c, sheet_t *s, lv_obj_t *t)
{
    bool on = lv_obj_has_state(t, LV_STATE_CHECKED);
    if (t == s->strict)
        c->offline_only = on;
    else if (t == s->keep)
        c->auto_cache = on;
    else if (t == s->prefetch)
        c->prefetch = on;
    else if (t == s->gps)
        c->gps_enabled = on;
    else if (t == s->ip)
        c->ip_position = on;
}

static void edit_steps(meshcore_map_config_t *c, sheet_t *s, lv_obj_t *t)
{
    if (t == s->cache_less || t == s->cache_more)
        c->cache_mib = meshcore_map_cache_step(c->cache_mib, t == s->cache_more ? 1 : -1);
    else if (t == s->zoom_min_less && c->zoom_min > 2)
        --c->zoom_min;
    else if (t == s->zoom_min_more && c->zoom_min < c->zoom_max)
        ++c->zoom_min;
    else if (t == s->zoom_max_less && c->zoom_max > c->zoom_min)
        --c->zoom_max;
    else if (t == s->zoom_max_more && c->zoom_max < MESHCORE_BASEMAP_MAX_ZOOM)
        ++c->zoom_max;
    for (size_t i = 0; i < 4; ++i)
        if (t == s->radius[i])
            c->radius_km = radii[i];
}

static void edit_basemap(meshcore_map_config_t *c, sheet_t *s, lv_obj_t *t)
{
    for (unsigned int i = 0; i < s->rows; ++i)
        if (t == s->row[i])
            snprintf(c->basemap, sizeof(c->basemap), "%s", s->ids[i]);
}

static void switch_changed(lv_event_t *e) { change(lv_event_get_user_data(e), edit_switches, lv_event_get_current_target(e)); }
static void step_clicked(lv_event_t *e) { change(lv_event_get_user_data(e), edit_steps, lv_event_get_current_target(e)); }
static void basemap_clicked(lv_event_t *e) { change(lv_event_get_user_data(e), edit_basemap, lv_event_get_current_target(e)); }

static void clear_clicked(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    if (!meshcore_map_clear_cache())
        LV_LOG_WARN("Map cache: could not remove everything");
    cache_used(true);
    refresh(s);
}

static void refresh_zone(sheet_t *s);

static void hide_key(sheet_t *s, meshcore_key_id_t id);
static void close_editor(sheet_t *s);
static void refresh_keys(sheet_t *s);
static void stop_timer(lv_timer_t **timer);

/* Closing hides any revealed key and drops a key being typed. */
static void close_sheet(sheet_t *s)
{
    for (unsigned int i = 0; i < KEYS; ++i)
        hide_key(s, (meshcore_key_id_t)i);
    if (s->editor != NULL && !lv_obj_is_hidden(s->editor))
        close_editor(s);
    if (s->keys_note != NULL)
        refresh_keys(s); /* masked texts back */
    stop_timer(&s->live_timer);
    lv_obj_set_hidden(s->scrim, true);
    meshcore_overlay_hidden(s->scrim);
}
static void close_clicked(lv_event_t *e) { close_sheet(lv_event_get_user_data(e)); }
static void close_sheet_overlay(void *user) { close_sheet(user); }
static const meshcore_overlay_ops_t sheet_ops = {close_sheet_overlay, NULL};

static void scrim_clicked(lv_event_t *e)
{
    if (lv_event_get_target(e) == lv_event_get_current_target(e))
        meshcore_overlay_request_close(lv_event_get_current_target(e));
}

/* ---- API keys ----------------------------------------------------------------------------- */

static void button_text(lv_obj_t *button, const char *value)
{
    lv_obj_t *label = button ? lv_obj_get_child(button, 0) : NULL;
    if (label != NULL)
        set_text(label, value);
}

/* A label that showed a key: its text buffer is wiped before it changes. */
static void wipe_label(lv_obj_t *label)
{
    if (label == NULL)
        return;
    char *t = (char *)lv_label_get_text(label);
    if (t != NULL)
        meshcore_keys_wipe(t, strlen(t));
    lv_label_set_text(label, "");
}

static void wipe_field(lv_obj_t *field)
{
    if (field == NULL)
        return;
    char *t = (char *)lv_textarea_get_text(field);
    if (t != NULL)
        meshcore_keys_wipe(t, strlen(t));
    lv_textarea_set_text(field, "");
}

/* A field or label that may hold a key wipes its text when deleted. */
static void wipe_on_delete(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    if (lv_event_get_target(e) != obj)
        return;
    char *t = (char *)(lv_obj_check_type(obj, &lv_textarea_class) ? lv_textarea_get_text(obj) : lv_label_get_text(obj));
    if (t != NULL)
        meshcore_keys_wipe(t, strlen(t));
}

static void stop_timer(lv_timer_t **timer)
{
    if (*timer != NULL) {
        lv_timer_delete(*timer);
        *timer = NULL;
    }
}

static void hide_key(sheet_t *s, meshcore_key_id_t id)
{
    stop_timer(&s->reveal_timer[id]);
    if (s->revealed[id])
        wipe_label(s->key_masked[id]);
    s->revealed[id] = false;
}

static uint32_t key_color(const meshcore_key_info_t *info)
{
    switch (info->status) {
    case MESHCORE_KEY_VALID:
        return 0x7FE0B0;
    case MESHCORE_KEY_INVALID:
    case MESHCORE_KEY_QUOTA:
    case MESHCORE_KEY_RESTRICTED:
        return 0xFF8FB5;
    case MESHCORE_KEY_UNAVAILABLE:
        return 0xF0C070;
    case MESHCORE_KEY_CHECKING:
        return 0xC99AFF;
    default:
        return 0x9D8CBD;
    }
}

static void refresh_keys(sheet_t *s)
{
    meshcore_keys_t *keys = meshcore_map_keys();
    bool strict = meshcore_map_config()->offline_only;
    for (unsigned int i = 0; i < KEYS; ++i) {
        meshcore_key_id_t id = (meshcore_key_id_t)i;
        const meshcore_key_info_t *info = meshcore_keys_info(keys, id);
        bool has = meshcore_keys_has(keys, id);
        char text[MESHCORE_KEY_MAX + 32];
        meshcore_keys_status_text(info, text, sizeof(text));
        if (info->status == MESHCORE_KEY_INVALID && !info->simulated)
            /* What the provider actually said, and what to look for. */
            snprintf(text, sizeof(text), "%s",
                     id == MESHCORE_KEY_CARTO
                         ? "Invalide : CARTO ne reconnaît pas cette clé (il répond comme sans clé). Vérifie chaque "
                           "caractère, majuscules comprises : MODIFIER la rouvre pour la corriger."
                         : "Invalide : Geoapify refuse cette clé. Vérifie chaque caractère : MODIFIER la rouvre pour "
                           "la corriger.");
        set_text(s->key_status[i], text);
        lv_obj_set_style_text_color(s->key_status[i], lv_color_hex(key_color(info)), 0);
        if (!has && s->revealed[i])
            hide_key(s, id);
        if (!s->revealed[i]) {
            meshcore_keys_masked(keys, id, text, sizeof(text));
            set_text(s->key_masked[i], has ? text : "Aucune clé");
        }
        lv_obj_set_hidden(s->key_show[i], !has);
        lv_obj_set_hidden(s->key_delete[i], !has);
        lv_obj_set_hidden(s->key_check[i], !has);
        button_text(s->key_show[i], s->revealed[i] ? "MASQUER" : "AFFICHER");
        button_text(s->key_edit[i], has ? "MODIFIER" : "SAISIR");
        button_text(s->key_delete[i], s->confirming[i] ? "CONFIRMER" : "SUPPRIMER");
        lv_obj_set_style_border_color(s->key_delete[i], lv_color_hex(s->confirming[i] ? 0xFF8FB5 : 0x7B5BB0), 0);
        bool can = keys->test_answers || meshcore_map_online();
        lv_obj_set_state(s->key_check[i], LV_STATE_DISABLED, strict || !can || info->status == MESHCORE_KEY_CHECKING);
    }
    lv_obj_set_hidden(s->answer_row, !keys->test_answers);
    for (unsigned int k = 0; k < 4; ++k)
        lv_obj_set_state(s->answer[k], LV_STATE_CHECKED, s->answer_choice == k);
    set_text(s->check_note,
             strict ? "Hors ligne strict : aucune requête Internet, donc aucune vérification."
             : keys->test_answers
                 ? "Mode test : VÉRIFIER renvoie la réponse de test choisie ci-dessus, marquée « test simulé ». Une "
                   "clé n’est jamais déclarée valide sans réponse du fournisseur."
             : !meshcore_map_online() ? "Pas d’accès Internet : vérification impossible pour l’instant."
                                      : "VÉRIFIER demande une vraie tuile au fournisseur ; la clé n’est déclarée valide "
                                        "qu’après sa réponse.");
    char note[256];
    if (keys->backend.persistent)
        snprintf(note, sizeof(note),
                 "Clés conservées sur la %s (fichier illisible sur un autre appareil), jamais dans les journaux "
                 "ni les sauvegardes ; seuls les quatre derniers caractères s’affichent.",
                 keys->backend.description);
    else
        snprintf(note, sizeof(note),
                 "Simulateur : clés gardées en mémoire vive uniquement, jamais écrites sur disque ni dans les "
                 "journaux. Elles sont oubliées à la fermeture du simulateur.");
    set_text(s->keys_note, note);
}

static meshcore_key_id_t key_of(sheet_t *s, lv_obj_t *target, lv_obj_t *const *buttons)
{
    (void)s;
    for (unsigned int i = 0; i < KEYS; ++i)
        if (buttons[i] == target)
            return (meshcore_key_id_t)i;
    return MESHCORE_KEY_COUNT;
}

static void reveal_done(lv_timer_t *timer)
{
    sheet_t *s = lv_timer_get_user_data(timer);
    for (unsigned int i = 0; i < KEYS; ++i)
        if (s->reveal_timer[i] == timer) {
            s->reveal_timer[i] = NULL; /* deleted by LVGL after this call (repeat count 1) */
            if (s->revealed[i])
                wipe_label(s->key_masked[i]);
            s->revealed[i] = false;
        }
    refresh_keys(s);
}

static void show_clicked(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    meshcore_key_id_t id = key_of(s, lv_event_get_current_target(e), s->key_show);
    if (id >= KEYS)
        return;
    if (s->revealed[id]) {
        hide_key(s, id);
    } else {
        char key[MESHCORE_KEY_MAX + 1];
        if (meshcore_keys_copy(meshcore_map_keys(), id, key, sizeof(key))) {
            lv_label_set_text(s->key_masked[id], key);
            s->revealed[id] = true;
            s->reveal_timer[id] = lv_timer_create(reveal_done, REVEAL_MS, s);
            if (s->reveal_timer[id] != NULL)
                lv_timer_set_repeat_count(s->reveal_timer[id], 1);
            else
                hide_key(s, id); /* no timer: never left on screen */
        }
        meshcore_keys_wipe(key, sizeof(key));
    }
    refresh_keys(s);
}

static void confirm_done(lv_timer_t *timer)
{
    sheet_t *s = lv_timer_get_user_data(timer);
    for (unsigned int i = 0; i < KEYS; ++i)
        if (s->confirm_timer[i] == timer) {
            s->confirm_timer[i] = NULL;
            s->confirming[i] = false;
        }
    refresh_keys(s);
}

static void delete_clicked(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    meshcore_key_id_t id = key_of(s, lv_event_get_current_target(e), s->key_delete);
    if (id >= KEYS)
        return;
    if (!s->confirming[id]) { /* first touch: CONFIRMER for a few seconds */
        s->confirming[id] = true;
        s->confirm_timer[id] = lv_timer_create(confirm_done, CONFIRM_MS, s);
        if (s->confirm_timer[id] != NULL)
            lv_timer_set_repeat_count(s->confirm_timer[id], 1);
    } else {
        stop_timer(&s->confirm_timer[id]);
        s->confirming[id] = false;
        hide_key(s, id);
        if (!meshcore_keys_erase(meshcore_map_keys(), id))
            LV_LOG_WARN("API key: the store could not erase it"); /* never the key itself */
        ++s->key_serial[id];
        meshcore_map_keys_changed();
    }
    refresh_keys(s);
}

static void check_done(lv_timer_t *timer)
{
    sheet_t *s = lv_timer_get_user_data(timer);
    for (unsigned int i = 0; i < KEYS; ++i)
        if (s->check_timer[i] == timer) {
            s->check_timer[i] = NULL;
            /* Only for the key that was checked: a new or erased key keeps
             * its own state. */
            if (s->check_serial[i] == s->key_serial[i])
                meshcore_keys_answer(meshcore_map_keys(), (meshcore_key_id_t)i, answers[s->answer_choice], true);
        }
    refresh_keys(s);
}

static void check_clicked(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    meshcore_key_id_t id = key_of(s, lv_event_get_current_target(e), s->key_check);
    meshcore_keys_t *keys = meshcore_map_keys();
    if (id >= KEYS || meshcore_map_config()->offline_only || !meshcore_keys_has(keys, id))
        return;
    if (!keys->test_answers) { /* a real request to the provider */
        meshcore_map_check_key(id);
        refresh_keys(s);
        return;
    }
    /* Phase 2 sends a small tile request with the key; here a test double
     * answers after a short delay. */
    stop_timer(&s->check_timer[id]);
    meshcore_keys_checking(keys, id);
    s->check_serial[id] = s->key_serial[id];
    s->check_timer[id] = lv_timer_create(check_done, CHECK_MS, s);
    if (s->check_timer[id] != NULL)
        lv_timer_set_repeat_count(s->check_timer[id], 1);
    else
        meshcore_keys_answer(keys, id, MESHCORE_KEY_ANSWER_UNAVAILABLE, true);
    refresh_keys(s);
}

static void answer_clicked(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    for (unsigned int k = 0; k < 4; ++k)
        if (s->answer[k] == lv_event_get_current_target(e))
            s->answer_choice = k;
    refresh_keys(s);
}

/* ---- Key editor ----------------------------------------------------------------------- */

static void editor_status(sheet_t *s, const char *text, bool failed)
{
    s->editor_failed = failed;
    set_text(s->editor_status, text);
    lv_obj_set_style_text_color(s->editor_status, lv_color_hex(failed ? 0xFF8FB5 : 0x8A82A0), 0);
}

static void editor_place(sheet_t *s)
{
    /* Over the body, down to the body's bottom (as the name sheet). */
    lv_obj_t *body = meshcore_workspace_body(s->workspace);
    lv_obj_update_layout(s->editor);
    lv_area_t b, w;
    lv_obj_get_coords(body, &b);
    lv_obj_get_coords(s->editor, &w);
    if (!meshcore_keyboard_docked(s->keyboard)) { /* docked: across the screen's bottom already */
        lv_obj_set_width(s->keyboard, lv_area_get_width(&b));
        lv_obj_set_align(s->keyboard, LV_ALIGN_TOP_LEFT);
        lv_obj_set_pos(s->keyboard, b.x1 - w.x1, b.y2 - w.y1 + 1 - lv_obj_get_height(s->keyboard));
    }
    lv_obj_align(s->editor_panel, LV_ALIGN_TOP_MID, 0, s->compact ? 4 : 10);
}

static void close_editor(sheet_t *s)
{
    lv_obj_set_state(s->editor_save, LV_STATE_DISABLED, false);
    wipe_field(s->field);
    meshcore_field_mask(s->field); /* masked again for next time */
    lv_keyboard_set_textarea(s->keyboard, NULL);
    meshcore_keyboard_set_target(s->keyboard, NULL);
    lv_obj_set_hidden(s->editor, true);
    meshcore_overlay_hidden(s->editor);
}

static void close_editor_overlay(void *user) { close_editor(user); }
/* A key typed and not saved, or a position changed: closing would lose it. */
static bool editor_unsaved(void *user)
{
    sheet_t *s = user;
    const char *t = lv_textarea_get_text(s->field);
    if (s->editing_position)
        return strcmp(t, s->position_initial) != 0;
    /* The key saved, opened again unchanged: nothing to lose. */
    char key[MESHCORE_KEY_MAX + 1];
    bool same = meshcore_keys_copy(meshcore_map_keys(), s->editing, key, sizeof(key)) && strcmp(t, key) == 0;
    meshcore_keys_wipe(key, sizeof(key));
    return !same && t[0] != '\0';
}
static const meshcore_overlay_ops_t editor_ops = {close_editor_overlay, editor_unsaved};

static void editor_backdrop_clicked(lv_event_t *e)
{
    if (lv_event_get_target(e) == lv_event_get_current_target(e))
        meshcore_overlay_request_close(lv_event_get_current_target(e));
}

static void open_editor(sheet_t *s, meshcore_key_id_t id)
{
    char title[48];
    s->editing = id;
    snprintf(title, sizeof(title), "CLÉ %s",
             id == MESHCORE_KEY_CARTO ? "CARTO" : "GEOAPIFY");
    set_text(s->editor_title, title);
    s->editing_position = false;
    wipe_field(s->field);
    meshcore_field_set_sensitive(s->field, true);
    s->editor_reveal = meshcore_field_eye(s->field);
    lv_textarea_set_placeholder_text(s->field, "clé personnelle");
    meshcore_field_mask(s->field);
    /* MODIFIER starts from the key saved, masked (the eye shows it): a
     * mistyped character is fixed in place, not the whole key typed again
     * (until 0.6.6 the field opened empty). */
    char key[MESHCORE_KEY_MAX + 1];
    bool prefilled = meshcore_keys_copy(meshcore_map_keys(), id, key, sizeof(key));
    if (prefilled) {
        lv_textarea_set_text(s->field, key);
        lv_textarea_set_cursor_pos(s->field, LV_TEXTAREA_CURSOR_LAST);
    }
    meshcore_keys_wipe(key, sizeof(key));
    editor_status(s,
                  prefilled ? "Ta clé actuelle : l’œil l’affiche, corrige le caractère fautif puis ENREGISTRER."
                  : meshcore_map_keys()->backend.persistent
                      ? "Ta clé personnelle, telle que le fournisseur te l’a donnée."
                      : "Simulateur : gardée en mémoire vive, oubliée à la fermeture.",
                  false);
    lv_obj_set_hidden(s->editor, false);
    lv_obj_move_foreground(s->editor);
    meshcore_overlay_shown(s->editor, &editor_ops, s);
    meshcore_keyboard_show(s->keyboard, true);
    lv_keyboard_set_textarea(s->keyboard, s->field);
    meshcore_keyboard_set_target(s->keyboard, s->field);
    meshcore_keyboard_set_layout(s->keyboard, MESHCORE_KEYBOARD_PLAIN);
    lv_obj_move_foreground(s->keyboard);
    lv_obj_add_state(s->field, LV_STATE_FOCUSED);
    editor_place(s);
}

static void position_save(sheet_t *s);

static void editor_save(sheet_t *s)
{
    if (s->editing_position) {
        position_save(s);
        return;
    }
    meshcore_key_save_t r = meshcore_keys_save(meshcore_map_keys(), s->editing, lv_textarea_get_text(s->field));
    if (r != MESHCORE_KEY_SAVED) {
        editor_status(s, meshcore_keys_save_text(r), true);
        return;
    }
    hide_key(s, s->editing);
    ++s->key_serial[s->editing]; /* a check under way is for the old key */
    meshcore_map_keys_changed();
    stop_timer(&s->check_timer[s->editing]);
    close_editor(s);
    refresh_keys(s);
}

static void edit_key_clicked(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    meshcore_key_id_t id = key_of(s, lv_event_get_current_target(e), s->key_edit);
    if (id < KEYS)
        open_editor(s, id);
}

static void editor_save_clicked(lv_event_t *e) { editor_save(lv_event_get_user_data(e)); }
static void editor_cancel_clicked(lv_event_t *e) { close_editor(lv_event_get_user_data(e)); }

static void field_event(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED && s->editor_failed)
        editor_status(s, "", false);
}

static void editor_keyboard(lv_obj_t *keyboard, meshcore_keyboard_action_t action, void *user_data)
{
    (void)keyboard;
    sheet_t *s = user_data;
    if (action == MESHCORE_KEYBOARD_ENTER)
        editor_save(s);
    else
        close_editor(s);
}

static bool build_editor(sheet_t *s)
{
    bool c = s->compact;
    s->editor = box(s->workspace, true);
    s->editor_panel = s->editor ? box(s->editor, false) : NULL;
    s->editor_title = s->editor_panel ? text(s->editor_panel, "", meshcore_typography_controls(), 0xE2CCFF, false) : NULL;
    s->field = s->editor_title ? lv_textarea_create(s->editor_panel) : NULL;
    meshcore_ui_text_cursor(s->field);
    s->editor_status = s->field ? text(s->editor_panel, "", small(s), 0x8A82A0, true) : NULL;
    lv_obj_t *row = s->editor_status ? row_of(s->editor_panel, c) : NULL;
    s->editor_cancel = row ? button(s, row, "ANNULER", false, editor_cancel_clicked) : NULL;
    s->editor_save = s->editor_cancel ? button(s, row, "ENREGISTRER", true, editor_save_clicked) : NULL;
    s->keyboard = s->editor_save ? meshcore_keyboard_create(s->editor, c, editor_keyboard, s) : NULL;
    if (s->keyboard == NULL || lv_obj_add_event_cb(s->field, field_event, LV_EVENT_VALUE_CHANGED, s) == NULL ||
        lv_obj_add_event_cb(s->field, wipe_on_delete, LV_EVENT_DELETE, NULL) == NULL ||
        lv_obj_add_event_cb(s->editor, editor_backdrop_clicked, LV_EVENT_CLICKED, s) == NULL)
        return false;
    lv_obj_set_floating(s->editor, true);
    lv_obj_set_size(s->editor, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s->editor, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s->editor, 200, 0);
    lv_obj_set_size(s->editor_panel, c ? lv_pct(96) : 720, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s->editor_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s->editor_panel, c ? 8 : 18, 0);
    lv_obj_set_style_pad_row(s->editor_panel, c ? 4 : 8, 0);
    lv_obj_set_style_radius(s->editor_panel, 16, 0);
    lv_obj_set_style_border_width(s->editor_panel, 1, 0);
    lv_obj_set_style_border_color(s->editor_panel, lv_color_hex(0x7B4FD0), 0);
    lv_obj_set_style_bg_color(s->editor_panel, lv_color_hex(0x120C1E), 0);
    lv_obj_set_style_bg_opa(s->editor_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_text_letter_space(s->editor_title, 2, 0);
    lv_textarea_set_one_line(s->field, true);
    lv_textarea_set_password_show_time(s->field, 0); /* no last character shown */
    lv_textarea_set_max_length(s->field, MESHCORE_KEY_MAX + 8U);
    lv_textarea_set_placeholder_text(s->field, "clé personnelle");
    lv_obj_set_size(s->field, lv_pct(100), c ? 32 : 44);
    lv_obj_set_scroll_on_focus(s->field, false);
    lv_obj_set_style_text_font(s->field, c ? meshcore_typography_mono() : meshcore_typography_terminal(), 0);
    lv_obj_set_style_text_color(s->field, lv_color_hex(0xF0E8FF), 0);
    lv_obj_set_style_text_color(s->field, lv_color_hex(0x7F7598), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_bg_color(s->field, lv_color_hex(0x0E0A18), 0);
    lv_obj_set_style_bg_opa(s->field, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s->field, 1, 0);
    lv_obj_set_style_border_color(s->field, lv_color_hex(0xB58CF0), 0);
    lv_obj_set_style_radius(s->field, 10, 0);
    lv_obj_set_style_pad_hor(s->field, c ? 6 : 14, 0);
    lv_obj_set_style_pad_ver(s->field, c ? 5 : 10, 0);
    /* Sensitive field: masked, eye inside on the right, paste allowed,
     * copy and cut refused (meshcore_field.h). */
    if (!meshcore_field_setup(s->field, true))
        return false;
    s->editor_reveal = meshcore_field_eye(s->field);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_hidden(s->editor, true);
    return true;
}

static bool build_keys(sheet_t *s)
{
    bool c = s->compact;
    if (heading(s, "CLÉS API") == NULL)
        return false;
    for (unsigned int i = 0; i < KEYS; ++i) {
        lv_obj_t *head = row_of(s->content, c);
        lv_obj_t *name = head ? text(head, meshcore_keys_name((meshcore_key_id_t)i),
                                     c ? meshcore_typography_mono() : meshcore_typography_controls(), 0xF0E8FF, false)
                              : NULL;
        s->key_status[i] = name ? text(head, "", small(s), 0x9D8CBD, false) : NULL;
        lv_obj_t *row = s->key_status[i] ? row_of(s->content, c) : NULL;
        s->key_masked[i] = row ? text(row, "", c ? meshcore_typography_micro() : meshcore_typography_mono(), 0xCBB8EA, false)
                               : NULL;
        s->key_show[i] = s->key_masked[i] ? button(s, row, "AFFICHER", false, show_clicked) : NULL;
        s->key_edit[i] = s->key_show[i] ? button(s, row, "SAISIR", true, edit_key_clicked) : NULL;
        s->key_delete[i] = s->key_edit[i] ? button(s, row, "SUPPRIMER", false, delete_clicked) : NULL;
        s->key_check[i] = s->key_delete[i] ? button(s, row, "VÉRIFIER", false, check_clicked) : NULL;
        if (s->key_check[i] == NULL || lv_obj_add_event_cb(s->key_masked[i], wipe_on_delete, LV_EVENT_DELETE, NULL) == NULL)
            return false;
        lv_obj_set_style_pad_top(head, c ? 2 : 6, 0);
        lv_label_set_long_mode(s->key_masked[i], LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(s->key_masked[i], lv_pct(100)); /* a revealed key wraps on its own line */
    }
    s->answer_row = row_of(s->content, c);
    if (s->answer_row == NULL || text(s->answer_row, "Réponse de test", small(s), 0xE6DCF7, false) == NULL)
        return false;
    static const char *labels[4] = {"ACCEPTÉE", "REFUSÉE", "QUOTA", "INDISPONIBLE"};
    for (unsigned int k = 0; k < 4; ++k)
        if ((s->answer[k] = button(s, s->answer_row, labels[k], false, answer_clicked)) == NULL)
            return false;
    s->check_note = text(s->content, "", small(s), 0x81758E, true);
    s->keys_note = s->check_note ? text(s->content, "", small(s), 0xCBB8EA, true) : NULL;
    return s->keys_note != NULL;
}

/* ---- Position ---------------------------------------------------------------------------- */

static void set_fixed(meshcore_geo_point_t p)
{
    meshcore_map_config_t c = *meshcore_map_config();
    c.fixed_set = true;
    c.fixed = p;
    meshcore_map_set_config(&c);
}

static void refresh_position(sheet_t *s)
{
    const meshcore_map_config_t *c = meshcore_map_config();
    meshcore_map_position_t pos;
    meshcore_map_position(&pos);
    char line[384], where[MESHCORE_GEO_TEXT_SIZE];
    lv_obj_set_state(s->gps, LV_STATE_CHECKED, c->gps_enabled);
    meshcore_gps_link_status_t gps;
    meshcore_gps_link_status(&gps);
    char detail[160] = "", sats[64] = "", hdop[24] = "", clock[40] = "";
    /* Satellites used (GGA) out of those in view (GSV), the module's UTC (0.8.0). */
    if (gps.satellites > 0 && gps.in_view > 0)
        snprintf(sats, sizeof(sats), " %u satellites utilisés sur %u visibles", gps.satellites, gps.in_view);
    else if (gps.in_view > 0)
        snprintf(sats, sizeof(sats), " %u satellites visibles", gps.in_view);
    else if (gps.satellites > 0)
        snprintf(sats, sizeof(sats), " %u satellites", gps.satellites);
    if (gps.hdop > 0.0f)
        snprintf(hdop, sizeof(hdop), "%sHDOP %.1f", sats[0] ? ", " : " ", (double)gps.hdop);
    if (gps.has_time)
        snprintf(clock, sizeof(clock), "%sheure GPS %02u:%02u:%02u UTC", sats[0] || hdop[0] ? ", " : " ",
                 (unsigned)gps.hour, (unsigned)gps.minute, (unsigned)gps.second);
    if (sats[0] || hdop[0] || clock[0])
        snprintf(detail, sizeof(detail), "%s%s%s.", sats, hdop, clock);
    const char *hint = meshcore_gps_link_hint();
    if (!c->gps_enabled)
        snprintf(line, sizeof(line), "GPS désactivé : ta position est la position fixe ci-dessous, ou un point touché sur "
                                     "la carte (le plus récent des deux).");
    else if (pos.gps_fix) {
        meshcore_geo_format(pos.point, where);
        snprintf(line, sizeof(line), "GPS actif : position reçue (%s).%s Elle passe avant la position fixe.", where, detail);
    } else if (gps.state == MESHCORE_GPS_LINK_SEARCHING)
        snprintf(line, sizeof(line), "GPS actif : le module répond et cherche les satellites.%s En attendant, la position "
                                     "fixe ou un point touché sur la carte sert de position.", detail);
    else if (gps.state == MESHCORE_GPS_LINK_SILENT)
        snprintf(line, sizeof(line), "GPS actif, mais le module ne dit plus rien depuis quelques secondes.%s%s", hint ? " " : "",
                 hint ? hint : "");
    else
        snprintf(line, sizeof(line), "GPS actif, aucun module GPS ne répond : en attendant, la position fixe ou un point "
                                     "touché sur la carte sert de position.%s%s", hint ? " " : "", hint ? hint : "");
    set_text(s->gps_note, line);
    /* Always a count (0.8.1): satellites the module uses for its fix, 0 without. */
    unsigned int used = gps.state == MESHCORE_GPS_LINK_FIX ? gps.satellites : 0U;
    if (!c->gps_enabled)
        snprintf(line, sizeof(line), "Satellites connectés : %u (GPS désactivé)", used);
    else if (gps.in_view > 0)
        snprintf(line, sizeof(line), "Satellites connectés : %u (%u visibles)", used, gps.in_view);
    else
        snprintf(line, sizeof(line), "Satellites connectés : %u", used);
    set_text(s->gps_sats, line);
    if (!c->fixed_set) {
        snprintf(line, sizeof(line), "Aucune position fixe.");
    } else {
        meshcore_geo_format_copy(c->fixed, where);
        snprintf(line, sizeof(line), "%s", where);
    }
    set_text(s->fixed_text, line);
    /* Approximate position (0.9.2). */
    lv_obj_set_state(s->ip, LV_STATE_CHECKED, c->ip_position);
    if (!c->ip_position)
        snprintf(line, sizeof(line), "Coupée : sans GPS ni position fixe, la carte n’a pas de position.");
    else if (pos.source == MESHCORE_MAP_POSITION_APPROX && pos.place[0] != '\0')
        snprintf(line, sizeof(line), "Zone approximative : %s, d’après ton adresse Internet. Pour la carte seulement : "
                                     "jamais envoyée sur le réseau maillé.", pos.place);
    else if (pos.source == MESHCORE_MAP_POSITION_APPROX)
        snprintf(line, sizeof(line), "Zone approximative d’après ton adresse Internet. Pour la carte seulement : jamais "
                                     "envoyée sur le réseau maillé.");
    else
        snprintf(line, sizeof(line), "Sans GPS ni position fixe, la ville de ton adresse Internet (Geoapify, avec ta clé) "
                                     "sert de zone approximative sur la carte. Jamais envoyée sur le réseau maillé.");
    set_text(s->ip_note, line);
    button_text(s->fixed_edit, c->fixed_set ? "MODIFIER" : "SAISIR");
    lv_obj_set_hidden(s->fixed_clear, !c->fixed_set);
}

#define POSITION_HELP                                                                                                 \
    "Colle les coordonnées copiées d’un appui long sur la carte, ou tape-les : 44.49850 N, 0.16600 E ou 44.4985, "   \
    "0.166 (latitude puis longitude ; S et W pour le sud et l’ouest). Aucune connexion nécessaire."

static void open_position_editor(sheet_t *s)
{
    const meshcore_map_config_t *c = meshcore_map_config();
    s->editing_position = true;
    set_text(s->editor_title, "POSITION FIXE");
    wipe_field(s->field);
    meshcore_field_set_sensitive(s->field, false); /* coordinates, copied and pasted freely */
    s->editor_reveal = meshcore_field_eye(s->field);
    lv_textarea_set_placeholder_text(s->field, "44.49850 N, 0.16600 E");
    s->position_initial[0] = '\0';
    if (c->fixed_set)
        meshcore_geo_format_copy(c->fixed, s->position_initial);
    lv_textarea_set_text(s->field, s->position_initial);
    editor_status(s, POSITION_HELP, false);
    lv_obj_set_hidden(s->editor, false);
    lv_obj_move_foreground(s->editor);
    meshcore_overlay_shown(s->editor, &editor_ops, s);
    meshcore_keyboard_show(s->keyboard, true);
    lv_keyboard_set_textarea(s->keyboard, s->field);
    meshcore_keyboard_set_target(s->keyboard, s->field);
    meshcore_keyboard_set_layout(s->keyboard, MESHCORE_KEYBOARD_PLAIN);
    lv_obj_move_foreground(s->keyboard);
    lv_obj_add_state(s->field, LV_STATE_FOCUSED);
    editor_place(s);
}

static void position_save(sheet_t *s)
{
    meshcore_geo_point_t p;
    if (!meshcore_geo_parse(lv_textarea_get_text(s->field), &p)) {
        editor_status(s, "Coordonnées illisibles. Exemple : 44.49850 N, 0.16600 E (latitude puis longitude).", true);
        return;
    }
    set_fixed(p);
    close_editor(s);
    refresh(s);
}

static void fixed_edit_clicked(lv_event_t *e) { open_position_editor(lv_event_get_user_data(e)); }

static void fixed_clear_clicked(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    meshcore_map_config_t c = *meshcore_map_config();
    c.fixed_set = false;
    meshcore_map_set_config(&c);
    refresh(s);
}

/* The GPS section of Options > Système (built in another column, the
 * position editor stays this sheet's). */
static bool build_position(sheet_t *s, lv_obj_t *column)
{
    bool c = s->compact;
    lv_obj_t *row, *p = meshcore_form_section(column, "GPS", c);
    if (p == NULL ||
        (s->gps = toggle(s, p, "GPS : utiliser le module GPS quand il y en a un", switch_changed)) == NULL ||
        (s->gps_sats = text(p, "", c ? meshcore_typography_micro() : meshcore_typography_mono(), 0xF0E8FF, true)) ==
            NULL ||
        (s->gps_note = text(p, "", small(s), 0x81758E, true)) == NULL || (row = row_of(p, c)) == NULL ||
        text(row, "Position fixe", small(s), 0xE6DCF7, false) == NULL ||
        (s->fixed_edit = button(s, row, "SAISIR", true, fixed_edit_clicked)) == NULL ||
        (s->fixed_clear = button(s, row, "EFFACER", false, fixed_clear_clicked)) == NULL ||
        (s->fixed_text = text(p, "", c ? meshcore_typography_micro() : meshcore_typography_mono(), 0xCBB8EA,
                              true)) == NULL ||
        (s->ip = toggle(s, p, "Position approximative par Internet (IP)", switch_changed)) == NULL ||
        (s->ip_note = text(p, "", small(s), 0x81758E, true)) == NULL ||
        (s->position_note = text(p,
                                 "Sur la carte : une touche recentre ; sans position GPS, elle pointe aussi ta position et "
                                 "le viseur s’y verrouille. Un appui long donne les coordonnées du lieu, à copier puis "
                                 "coller ici. Ta position reste sur l’appareil : rien n’est envoyé sur le réseau "
                                 "maillé.",
                                 small(s), 0x81758E, true)) == NULL)
        return false;
    s->gps_section = p;
    refresh_position(s);
    return true;
}

lv_obj_t *meshcore_map_settings_gps(lv_obj_t *section, lv_obj_t *column)
{
    sheet_t *s = state(section);
    if (s == NULL || column == NULL || s->gps_section != NULL)
        return NULL;
    if (!build_position(s, column)) {
        LV_LOG_ERROR("Cannot assemble Options > Système > GPS");
        return NULL;
    }
    return s->gps_section;
}

/* ---- Lists (made again each time the sheet opens) ---------------------------------- */

static void basemap_tag(const meshcore_basemap_t *b, char *out, size_t size)
{
    if (!b->usable)
        snprintf(out, size, "invalide : %s", b->problem);
    else if (b->provider == MESHCORE_PROVIDER_CARTO)
        snprintf(out, size, "en ligne, clé personnelle • cache 30 jours au plus • pas de préchargement");
    else if (b->online)
        snprintf(out, size, "%s • en ligne, clé personnelle • zones permanentes autorisées",
                 b->local ? "tuiles sur la microSD" : "rien sur la microSD");
    else
        snprintf(out, size, "microSD • zooms %u–%u • %s", b->min_zoom, b->max_zoom,
                 b->format == MESHCORE_TILE_FORMAT_PNG ? "PNG" : b->format == MESHCORE_TILE_FORMAT_JPEG ? "JPEG" : "BIN");
}

static void build_lists(sheet_t *s)
{
    const meshcore_basemap_list_t *list = meshcore_map_basemaps();
    lv_obj_clean(s->basemaps);
    lv_obj_clean(s->permanent);
    s->rows = s->permanent_rows = 0;
    memset(s->row, 0, sizeof(s->row));
    for (size_t i = 0; i < list->count && s->rows < MESHCORE_MAP_SETTINGS_ROWS; ++i) {
        const meshcore_basemap_t *b = &list->items[i];
        char tag[160];
        lv_obj_t *r = box(s->basemaps, true);
        lv_obj_t *name = r ? text(r, b->name, s->compact ? meshcore_typography_mono() : meshcore_typography_controls(),
                                  0xF0E8FF, true)
                           : NULL;
        basemap_tag(b, tag, sizeof(tag));
        lv_obj_t *t = name ? text(r, tag, small(s), b->usable ? 0x9D8CBD : 0xFF8FB5, true) : NULL;
        if (t == NULL || lv_obj_add_event_cb(r, basemap_clicked, LV_EVENT_CLICKED, s) == NULL)
            return;
        lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(r, s->compact ? 5 : 10, 0);
        lv_obj_set_style_radius(r, 10, 0);
        lv_obj_set_style_border_width(r, 1, 0);
        lv_obj_set_style_border_color(r, lv_color_hex(0x3A2A55), 0);
        lv_obj_set_style_border_color(r, lv_color_hex(0xC99AFF), LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(r, lv_color_hex(0x160F24), 0);
        lv_obj_set_style_bg_color(r, lv_color_hex(0x2C1B4C), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
        lv_obj_set_style_opa(r, 120, LV_STATE_DISABLED);
        lv_obj_set_state(r, LV_STATE_DISABLED, !b->usable);
        s->row[s->rows] = r;
        snprintf(s->ids[s->rows], sizeof(s->ids[0]), "%s", b->id);
        ++s->rows;
        if (b->local && b->usable) {
            char line[200];
            snprintf(line, sizeof(line), "%s — zooms %u–%u • %s", b->name, b->min_zoom, b->max_zoom, b->licence);
            if (text(s->permanent, line, small(s), 0xCBB8EA, true) != NULL)
                ++s->permanent_rows;
        }
    }
    if (s->permanent_rows == 0)
        text(s->permanent,
             meshcore_map_card_present() ? "Aucune carte permanente sur la microSD (dossier core5/maps)."
                                         : "microSD absente.",
             small(s), 0x81758E, true);
}

/* ---- Refresh -------------------------------------------------------------------------- */

static const char *indicator_word(void)
{
    const meshcore_map_config_t *c = meshcore_map_config();
    return c->offline_only ? "HORS LIGNE STRICT" : meshcore_map_online() && meshcore_map_network_real() ? "EN LIGNE" : "HORS LIGNE";
}

static void summary_text(char *out, size_t size)
{
    const meshcore_basemap_t *b = meshcore_map_current_basemap();
    char used[24], max[24];
    meshcore_map_format_bytes(cache_used(false), used, sizeof(used));
    meshcore_map_format_bytes((uint64_t)meshcore_map_config()->cache_mib << 20, max, sizeof(max));
    snprintf(out, size, "%s • %s • cache %s / %s", b ? b->name : "Aucun fond", indicator_word(), used, max);
}

static void refresh(sheet_t *s)
{
    const meshcore_map_config_t *c = meshcore_map_config();
    const meshcore_basemap_t *b = meshcore_map_current_basemap();
    char line[256], a[32], z[32];
    meshcore_map_settings_update(s->section);
    refresh_keys(s);
    if (s->gps != NULL)
        refresh_position(s);
    for (unsigned int i = 0; i < s->rows; ++i)
        lv_obj_set_state(s->row[i], LV_STATE_CHECKED, b != NULL && strcmp(s->ids[i], b->id) == 0);
    snprintf(line, sizeof(line), "%s • %s", indicator_word(),
             meshcore_map_online() ? "les tuiles manquantes viennent du fournisseur et restent en cache."
                                   : "la microSD et le cache suffisent hors ligne.");
    set_text(s->indicator, line);
    lv_obj_set_state(s->strict, LV_STATE_CHECKED, c->offline_only);
    lv_obj_set_state(s->keep, LV_STATE_CHECKED, c->auto_cache);
    lv_obj_set_state(s->keep, LV_STATE_DISABLED, c->offline_only);
    meshcore_map_format_bytes((uint64_t)c->cache_mib << 20, a, sizeof(a));
    set_text(s->cache_value, a);
    lv_obj_set_state(s->cache_less, LV_STATE_DISABLED, meshcore_map_cache_step(c->cache_mib, -1) == c->cache_mib);
    lv_obj_set_state(s->cache_more, LV_STATE_DISABLED, meshcore_map_cache_step(c->cache_mib, 1) == c->cache_mib);
    meshcore_map_format_bytes(cache_used(false), a, sizeof(a));
    snprintf(line, sizeof(line), "Utilisé : %s. Les cartes permanentes (core5/maps) ne sont jamais effacées seules.", a);
    set_text(s->used, line);

    bool prefetch_ok = b != NULL && b->prefetch_allowed;
    lv_obj_set_state(s->prefetch, LV_STATE_CHECKED, c->prefetch && prefetch_ok);
    lv_obj_set_state(s->prefetch, LV_STATE_DISABLED, !prefetch_ok || c->offline_only);
    if (b == NULL || !b->online)
        snprintf(line, sizeof(line), "Carte locale : rien à précharger.");
    else if (!prefetch_ok)
        snprintf(line, sizeof(line), "%s n’autorise pas le préchargement.", b->provider == MESHCORE_PROVIDER_CARTO ? "CARTO" : b->name);
    else if (c->offline_only)
        snprintf(line, sizeof(line), "Hors ligne strict : aucun préchargement.");
    else
        snprintf(line, sizeof(line), "Autour de la position GPS (jamais d’une position par défaut), seulement les tuiles "
                                     "manquantes, dans le quota ; à nouveau après un déplacement de la moitié du rayon.");
    set_text(s->prefetch_note, line);
    for (size_t i = 0; i < 4; ++i)
        lv_obj_set_state(s->radius[i], LV_STATE_CHECKED, c->radius_km == radii[i]);
    snprintf(z, sizeof(z), "%u", c->zoom_min);
    set_text(s->zoom_value, z);
    snprintf(z, sizeof(z), "%u", c->zoom_max);
    set_text(s->zoom_max_value, z);
    lv_obj_set_state(s->zoom_min_less, LV_STATE_DISABLED, c->zoom_min <= 2);
    lv_obj_set_state(s->zoom_min_more, LV_STATE_DISABLED, c->zoom_min >= c->zoom_max);
    lv_obj_set_state(s->zoom_max_less, LV_STATE_DISABLED, c->zoom_max <= c->zoom_min);
    lv_obj_set_state(s->zoom_max_more, LV_STATE_DISABLED, c->zoom_max >= MESHCORE_BASEMAP_MAX_ZOOM);

    meshcore_geo_point_t centre = meshcore_map_centre();
    meshcore_tile_area_t area = {centre.latitude, centre.longitude, (double)c->radius_km, c->zoom_min, c->zoom_max};
    uint64_t tiles = meshcore_tile_area_count(&area);
    char estimate[160];
    meshcore_map_format_estimate(tiles, tiles * MESHCORE_TILE_AVERAGE_BYTES,
                                 b != NULL && b->provider == MESHCORE_PROVIDER_GEOAPIFY ? GEOAPIFY_TILES_PER_DAY : 0,
                                 estimate, sizeof(estimate));
    char where[MESHCORE_GEO_TEXT_SIZE];
    meshcore_geo_format(centre, where);
    snprintf(line, sizeof(line), "Autour du centre de la carte (%s), %u km : %s", where, c->radius_km, estimate);
    set_text(s->estimate, line);
    refresh_zone(s);
}

/* ---- Zone download -------------------------------------------------------------------------- */

static void refresh_zone(sheet_t *s)
{
    meshcore_fetch_job_t js;
    meshcore_map_zone_status(&js);
    const char *refusal = meshcore_map_zone_refusal();
    char line[200], count[32], total[32];
    if (js.active) {
        set_text(s->download_note, "Une seule zone à la fois ; seules les tuiles manquantes sont demandées.");
    } else {
        set_text(s->download_note, refusal != NULL ? refusal
                                                   : "Zone gardée sur la microSD (core5/maps/geoapify), seulement les "
                                                     "tuiles manquantes, dans le quota du jour.");
    }
    lv_obj_set_state(s->download, LV_STATE_DISABLED, js.active || refusal != NULL);
    int32_t value = js.total ? (int32_t)(js.done * 1000U / js.total) : 0;
    lv_bar_set_value(s->progress, js.active ? value : 0, LV_ANIM_OFF);
    if (!js.active) {
        snprintf(line, sizeof(line), "Aucun téléchargement en cours.");
    } else {
        static const char *const reasons[] = {"", "en pause", "en pause : pas de connexion", "en pause : quota du jour",
                                              "arrêté : clé refusée", "arrêté : microSD pleine", "non autorisé",
                                              "en pause : erreurs répétées"};
        meshcore_map_format_count(js.done, count, sizeof(count));
        meshcore_map_format_count(js.total, total, sizeof(total));
        const char *what = js.state == MESHCORE_JOB_DONE ? "terminé"
                           : js.state == MESHCORE_JOB_RUNNING ? "en cours"
                           : (unsigned int)js.reason < 8 ? reasons[js.reason] : "en pause";
        snprintf(line, sizeof(line), "%s %s : %s / %s tuiles • %llu téléchargées • %llu déjà là", js.permanent ? "Zone" : "Préchargement",
                 what, count, total, (unsigned long long)js.fetched, (unsigned long long)js.skipped);
    }
    set_text(s->progress_note, line);
    lv_obj_set_state(s->pause, LV_STATE_DISABLED, !js.active || js.state != MESHCORE_JOB_RUNNING);
    lv_obj_set_state(s->resume, LV_STATE_DISABLED, !js.active || js.state != MESHCORE_JOB_PAUSED);
    lv_obj_set_state(s->cancel, LV_STATE_DISABLED, !js.active);
}

static void download_clicked(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    meshcore_map_zone_start();
    refresh_zone(s);
}

static void job_clicked(lv_event_t *e)
{
    sheet_t *s = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_current_target(e);
    if (t == s->pause)
        meshcore_map_zone_pause();
    else if (t == s->resume)
        meshcore_map_zone_continue();
    else if (t == s->cancel)
        meshcore_map_zone_cancel();
    refresh_zone(s);
}

/* ---- Construction ----------------------------------------------------------------------- */

static bool stepper(sheet_t *s, lv_obj_t *parent, lv_obj_t **less, lv_obj_t **value, lv_obj_t **more)
{
    *less = button(s, parent, LV_SYMBOL_MINUS, false, step_clicked);
    *value = *less ? text(parent, "", s->compact ? meshcore_typography_mono() : meshcore_typography_controls(),
                          0xF0E8FF, false)
                   : NULL;
    *more = *value ? button(s, parent, LV_SYMBOL_PLUS, false, step_clicked) : NULL;
    return *more != NULL;
}

static bool build_sheet(sheet_t *s)
{
    bool c = s->compact;
    s->scrim = box(s->workspace, true);
    s->panel = s->scrim ? box(s->scrim, false) : NULL;
    lv_obj_t *head = s->panel ? row_of(s->panel, c) : NULL;
    lv_obj_t *title = head ? text(head, "CARTE", meshcore_typography_controls(), 0xE2CCFF, false) : NULL;
    s->close = title ? button(s, head, c ? LV_SYMBOL_CLOSE : "FERMER", false, close_clicked) : NULL;
    s->content = s->close ? box(s->panel, false) : NULL;
    if (s->content == NULL || lv_obj_add_event_cb(s->scrim, scrim_clicked, LV_EVENT_CLICKED, s) == NULL)
        return false;
    lv_obj_set_floating(s->scrim, true);
    lv_obj_set_size(s->scrim, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s->scrim, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s->scrim, 190, 0);
    lv_obj_set_size(s->panel, c ? lv_pct(96) : 760, lv_pct(c ? 92 : 90));
    lv_obj_center(s->panel);
    lv_obj_set_flex_flow(s->panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s->panel, c ? 8 : 18, 0);
    lv_obj_set_style_pad_row(s->panel, c ? 4 : 8, 0);
    lv_obj_set_style_radius(s->panel, 16, 0);
    lv_obj_set_style_border_width(s->panel, 1, 0);
    lv_obj_set_style_border_color(s->panel, lv_color_hex(0x7B4FD0), 0);
    lv_obj_set_style_bg_color(s->panel, lv_color_hex(0x120C1E), 0);
    lv_obj_set_style_bg_opa(s->panel, LV_OPA_COVER, 0);
    meshcore_ui_shadow(s->panel, 40, 0);
    lv_obj_set_style_shadow_color(s->panel, lv_color_hex(0x9A5DFF), 0);
    lv_obj_set_style_shadow_opa(s->panel, 70, 0);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_text_letter_space(title, 3, 0);
    lv_obj_set_width(s->content, lv_pct(100));
    lv_obj_set_flex_grow(s->content, 1);
    lv_obj_set_flex_flow(s->content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s->content, c ? 3 : 6, 0);
    lv_obj_set_style_pad_right(s->content, c ? 6 : 12, 0);
    if (!meshcore_ui_scroller(s->content))
        return false;

    /* FOND DE CARTE */
    if (heading(s, "FOND DE CARTE") == NULL || (s->basemaps = box(s->content, false)) == NULL)
        return false;
    lv_obj_set_size(s->basemaps, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s->basemaps, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s->basemaps, c ? 3 : 6, 0);

    /* CONNEXION */
    if (heading(s, "CONNEXION") == NULL || (s->indicator = text(s->content, "", small(s), 0xCBB8EA, true)) == NULL ||
        (s->strict = toggle(s, s->content, "Hors ligne strict : aucune requête Internet", switch_changed)) == NULL)
        return false;

    /* CLÉS API */
    if (!build_keys(s))
        return false;

    /* CACHE TEMPORAIRE */
    lv_obj_t *size_row;
    if (heading(s, "CACHE TEMPORAIRE") == NULL ||
        (s->keep = toggle(s, s->content, "Garder les tuiles vues en ligne", switch_changed)) == NULL ||
        (size_row = row_of(s->content, c)) == NULL || text(size_row, "Taille maximale", small(s), 0xE6DCF7, false) == NULL ||
        !stepper(s, size_row, &s->cache_less, &s->cache_value, &s->cache_more) ||
        (s->used = text(s->content, "", small(s), 0x9D8CBD, true)) == NULL ||
        (s->clear = button(s, s->content, "VIDER LE CACHE", false, clear_clicked)) == NULL)
        return false;

    /* PRÉCHARGEMENT ET ZONES */
    lv_obj_t *radius_row, *zoom_row, *job_row;
    if (heading(s, "PRÉCHARGEMENT ET ZONES") == NULL ||
        (s->prefetch = toggle(s, s->content, "Préchargement autour de la position GPS", switch_changed)) == NULL ||
        (s->prefetch_note = text(s->content, "", small(s), 0x81758E, true)) == NULL ||
        (radius_row = row_of(s->content, c)) == NULL || text(radius_row, "Rayon", small(s), 0xE6DCF7, false) == NULL)
        return false;
    for (size_t i = 0; i < 4; ++i) {
        static const char *labels[4] = {"5 km", "10 km", "25 km", "50 km"};
        if ((s->radius[i] = button(s, radius_row, labels[i], false, step_clicked)) == NULL)
            return false;
    }
    lv_obj_t *zoom_max_row;
    if ((zoom_row = row_of(s->content, c)) == NULL || text(zoom_row, "Zoom de", small(s), 0xE6DCF7, false) == NULL ||
        !stepper(s, zoom_row, &s->zoom_min_less, &s->zoom_value, &s->zoom_min_more) ||
        (zoom_max_row = c ? row_of(s->content, c) : zoom_row) == NULL ||
        text(zoom_max_row, "à", small(s), 0xE6DCF7, false) == NULL ||
        !stepper(s, zoom_max_row, &s->zoom_max_less, &s->zoom_max_value, &s->zoom_max_more) ||
        (s->estimate = text(s->content, "", small(s), 0xCBB8EA, true)) == NULL ||
        (s->download = button(s, s->content, "TÉLÉCHARGER LA ZONE", true, download_clicked)) == NULL ||
        (s->download_note = text(s->content, "", small(s), 0x81758E, true)) == NULL ||
        (s->progress = lv_bar_create(s->content)) == NULL ||
        (s->progress_note = text(s->content, "Aucun téléchargement en cours.", small(s), 0x81758E, true)) == NULL ||
        (job_row = row_of(s->content, c)) == NULL ||
        (s->pause = button(s, job_row, "PAUSE", false, job_clicked)) == NULL ||
        (s->resume = button(s, job_row, "REPRENDRE", false, job_clicked)) == NULL ||
        (s->cancel = button(s, job_row, "ANNULER", false, job_clicked)) == NULL)
        return false;
    lv_obj_set_size(s->progress, lv_pct(100), c ? 6 : 10);
    lv_bar_set_range(s->progress, 0, 1000);
    lv_bar_set_value(s->progress, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s->progress, lv_color_hex(0x2A1F3D), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s->progress, lv_color_hex(0x9A5DFF), LV_PART_INDICATOR);

    /* CARTES PERMANENTES */
    if (heading(s, "CARTES PERMANENTES") == NULL || (s->permanent = box(s->content, false)) == NULL)
        return false;
    lv_obj_set_size(s->permanent, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s->permanent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s->permanent, c ? 2 : 4, 0);
    lv_obj_set_hidden(s->scrim, true);
    return true;
}

/* While the sheet is open, answers of real checks come in. */
static void live_tick(lv_timer_t *timer)
{
    if (((sheet_t *)lv_timer_get_user_data(timer))->gps != NULL)
        refresh_position(lv_timer_get_user_data(timer));
    refresh_keys(lv_timer_get_user_data(timer));
    refresh_zone(lv_timer_get_user_data(timer));
}

static void configure_clicked(lv_event_t *e) { meshcore_map_settings_open(((sheet_t *)lv_event_get_user_data(e))->section); }

static void workspace_deleted(lv_event_t *e)
{
    if (lv_event_get_target(e) != lv_event_get_current_target(e))
        return;
    sheet_t *s = lv_event_get_user_data(e);
    /* Widgets may be gone already: their own DELETE handlers wiped any
     * key text (wipe_on_delete). */
    for (unsigned int i = 0; i < KEYS; ++i) {
        stop_timer(&s->reveal_timer[i]);
        stop_timer(&s->confirm_timer[i]);
        stop_timer(&s->check_timer[i]);
    }
    stop_timer(&s->live_timer);
    if (s->section != NULL)
        lv_obj_set_user_data(s->section, NULL);
    lv_free(s);
}

lv_obj_t *meshcore_map_settings_create(lv_obj_t *column, lv_obj_t *workspace)
{
    sheet_t *s = column && workspace ? lv_zalloc(sizeof(*s)) : NULL;
    if (s == NULL)
        return NULL;
    if (lv_obj_add_event_cb(workspace, workspace_deleted, LV_EVENT_DELETE, s) == NULL) {
        lv_free(s);
        return NULL;
    }
    s->workspace = workspace;
    s->compact = meshcore_ui_compact(workspace);
    bool c = s->compact;
    s->section = meshcore_ui_panel(column);
    if (s->section == NULL)
        return NULL; /* s is freed with the workspace */
    lv_obj_set_user_data(s->section, s);
    lv_obj_set_size(s->section, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(s->section, c ? 4 : 10, 0);
    lv_obj_set_style_pad_row(s->section, c ? 1 : 4, 0);
    lv_obj_set_style_border_width(s->section, 1, 0);
    lv_obj_set_style_border_color(s->section, lv_color_hex(0x352344), 0);
    lv_obj_set_flex_flow(s->section, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *head = meshcore_ui_label(s->section, "Carte", meshcore_typography_brand(), 0xC4A1FF);
    lv_obj_t *row = head ? box(s->section, false) : NULL;
    s->name = row ? text(row, "", meshcore_typography_navigation(c ? 320 : 1280), 0xF0E8FF, false) : NULL;
    s->configure = s->name ? button(s, row, c ? LV_SYMBOL_SETTINGS : "RÉGLER", true, configure_clicked) : NULL;
    s->summary = s->configure ? text(s->section, "", small(s), 0x81758E, true) : NULL;
    if (s->summary == NULL || !build_sheet(s) || !build_editor(s)) {
        LV_LOG_ERROR("Cannot assemble Options > Carte");
        if (s->scrim != NULL)
            lv_obj_delete(s->scrim);
        if (s->editor != NULL)
            lv_obj_delete(s->editor);
        s->scrim = s->editor = NULL;
        lv_obj_set_user_data(s->section, NULL);
        lv_obj_delete(s->section);
        s->section = NULL;
        return NULL;
    }
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, c ? 6 : 14, 0);
    lv_obj_set_width(s->name, 0);
    lv_obj_set_flex_grow(s->name, 1);
    lv_label_set_long_mode(s->name, LV_LABEL_LONG_MODE_DOTS);
    meshcore_map_settings_update(s->section);
    return s->section;
}

void meshcore_map_settings_update(lv_obj_t *section)
{
    sheet_t *s = state(section);
    if (s == NULL)
        return;
    const meshcore_basemap_t *b = meshcore_map_current_basemap();
    char line[160];
    set_text(s->name, b != NULL ? b->name : "—");
    summary_text(line, sizeof(line));
    set_text(s->summary, line);
    if (s->gps != NULL)
        refresh_position(s);
}

bool meshcore_map_settings_open(lv_obj_t *section)
{
    sheet_t *s = state(section);
    if (s == NULL)
        return false;
    build_lists(s);
    cache_used(true);
    refresh(s);
    lv_obj_set_hidden(s->scrim, false);
    lv_obj_move_foreground(s->scrim);
    meshcore_overlay_shown(s->scrim, &sheet_ops, s);
    lv_obj_scroll_to_y(s->content, 0, LV_ANIM_OFF);
    if (s->live_timer == NULL)
        s->live_timer = lv_timer_create(live_tick, 300, s);
    return true;
}

void meshcore_map_settings_dismiss(lv_obj_t *section)
{
    sheet_t *s = state(section);
    if (s != NULL)
        close_sheet(s);
}

bool meshcore_map_settings_snapshot(lv_obj_t *section, meshcore_map_settings_snapshot_t *out)
{
    sheet_t *s = state(section);
    if (s == NULL || out == NULL)
        return false;
    memset(out, 0, sizeof(*out));
    const meshcore_basemap_t *b = meshcore_map_current_basemap();
    out->open = !lv_obj_is_hidden(s->scrim);
    snprintf(out->basemap, sizeof(out->basemap), "%s", b ? b->id : "");
    snprintf(out->summary, sizeof(out->summary), "%s", lv_label_get_text(s->summary));
    snprintf(out->estimate, sizeof(out->estimate), "%s", lv_label_get_text(s->estimate));
    snprintf(out->download_reason, sizeof(out->download_reason), "%s", lv_label_get_text(s->download_note));
    snprintf(out->prefetch_reason, sizeof(out->prefetch_reason), "%s", lv_label_get_text(s->prefetch_note));
    snprintf(out->used, sizeof(out->used), "%s", lv_label_get_text(s->used));
    out->rows = s->rows;
    out->permanent_rows = s->permanent_rows;
    out->configure = s->configure;
    out->close = s->close;
    out->strict = s->strict;
    out->keep = s->keep;
    out->prefetch = s->prefetch;
    out->cache_less = s->cache_less;
    out->cache_more = s->cache_more;
    out->clear = s->clear;
    out->download = s->download;
    out->pause = s->pause;
    out->resume = s->resume;
    out->cancel = s->cancel;
    out->zoom_min_less = s->zoom_min_less;
    out->zoom_min_more = s->zoom_min_more;
    out->zoom_max_less = s->zoom_max_less;
    out->zoom_max_more = s->zoom_max_more;
    out->progress = s->progress;
    memcpy(out->radius, s->radius, sizeof(out->radius));
    memcpy(out->row, s->row, sizeof(out->row));
    out->sheet = s->panel;
    out->content = s->content;
    for (unsigned int i = 0; i < KEYS; ++i) {
        snprintf(out->key_status[i], sizeof(out->key_status[i]), "%s", lv_label_get_text(s->key_status[i]));
        snprintf(out->key_shown[i], sizeof(out->key_shown[i]), "%s", lv_label_get_text(s->key_masked[i]));
        out->key_show[i] = s->key_show[i];
        out->key_edit[i] = s->key_edit[i];
        out->key_delete[i] = s->key_delete[i];
        out->key_check[i] = s->key_check[i];
        out->key_revealed[i] = s->revealed[i];
    }
    memcpy(out->answer, s->answer, sizeof(out->answer));
    out->answer_row = s->answer_row;
    snprintf(out->keys_note, sizeof(out->keys_note), "%s", lv_label_get_text(s->keys_note));
    snprintf(out->check_note, sizeof(out->check_note), "%s", lv_label_get_text(s->check_note));
    out->editor_open = !lv_obj_is_hidden(s->editor);
    out->editor = s->editor_panel;
    out->field = s->field;
    out->editor_save = s->editor_save;
    out->editor_cancel = s->editor_cancel;
    out->editor_reveal = s->editor_reveal;
    out->keyboard = s->keyboard;
    snprintf(out->editor_status, sizeof(out->editor_status), "%s", lv_label_get_text(s->editor_status));
    snprintf(out->editor_title, sizeof(out->editor_title), "%s", lv_label_get_text(s->editor_title));
    out->editing_position = s->editing_position;
    if (s->gps != NULL) {
        snprintf(out->gps_note, sizeof(out->gps_note), "%s", lv_label_get_text(s->gps_note));
        snprintf(out->gps_sats, sizeof(out->gps_sats), "%s", lv_label_get_text(s->gps_sats));
        snprintf(out->fixed_text, sizeof(out->fixed_text), "%s", lv_label_get_text(s->fixed_text));
        snprintf(out->ip_note, sizeof(out->ip_note), "%s", lv_label_get_text(s->ip_note));
    }
    out->gps = s->gps;
    out->ip = s->ip;
    out->fixed_edit = s->fixed_edit;
    out->fixed_clear = s->fixed_clear;
    return true;
}
