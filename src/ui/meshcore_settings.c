#include "meshcore_settings.h"
#include "meshcore_options_icons.h"
#include "app/meshcore_version.h"
#include "meshcore_device.h"
#include "app/meshcore_prefs.h"
#include "app/meshcore_wifi.h"
#include "meshcore_connectivity.h"
#include "meshcore_device_settings.h"
#include "meshcore_field.h"
#include "meshcore_form.h"
#include "meshcore_map.h"
#include "meshcore_mesh_settings.h"
#include "meshcore_mesh_options.h"
#include "meshcore_keyboard.h"
#include "meshcore_map_settings.h"
#include "meshcore_wifi_settings.h"
#include "meshcore_typography.h"
#include "meshcore_overlay.h"
#include "meshcore_ui_common.h"
#include "meshcore_workspace.h"
#include <stdio.h>
#include <string.h>

#define CATS MESHCORE_OPTIONS_CATEGORIES
#define QUICKS MESHCORE_QUICK_COUNT
#define REFRESH_MS 1000U /* tile and quick-setting states while the tiles show */

typedef struct {
    lv_obj_t *workspace, *frame, *name, *edit, *advertise, *note, *key, *map, *wifi;
    lv_obj_t *display, *mesh, *bluetooth, *gps, *tools, *update;
    /* Landing: quick settings over the tiles. */
    lv_obj_t *landing, *quick_row, *grid;
    lv_obj_t *quick[QUICKS], *quick_name[QUICKS], *quick_state[QUICKS];
    lv_obj_t *tile[CATS], *tile_name[CATS], *tile_state[CATS];
    /* A category's page. */
    lv_obj_t *page, *page_head, *back, *page_title, *page_summary, *column[CATS];
    lv_obj_t *dnd; /* Notifications: Ne pas déranger */
    lv_timer_t *timer;
    int open; /* category shown, -1 tiles */
    lv_obj_t *scrim, *panel, *field, *status, *save, *cancel, *keyboard;
    meshcore_model_t *model; /* borrowed */
    bool compact, waiting, failed, renamed;
    bool narrow; /* interface scale 150 % (0.9.0): landscape under 1000 px, short tile names */
    meshcore_mesh_options_t mesh_options; /* stage 2 sections (0.8.0) */
} settings_t;

static settings_t *state(lv_obj_t *settings) { return settings ? lv_obj_get_user_data(settings) : NULL; }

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
    lv_obj_t *b = lv_obj_create(parent);
    if (b == NULL)
        return NULL;
    meshcore_ui_surface(b);
    lv_obj_set_clickable(b, clickable);
    return b;
}

static lv_obj_t *button(settings_t *s, lv_obj_t *parent, const char *label, bool primary, lv_event_cb_t cb)
{
    bool c = s->compact;
    lv_obj_t *b = box(parent, true);
    lv_obj_t *l = b ? text(b, label, meshcore_typography_controls(), 0xF0E8FF) : NULL;
    if (l == NULL || lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, s) == NULL)
        return NULL;
    lv_obj_set_size(b, LV_SIZE_CONTENT, c ? 34 : 44);
    lv_obj_set_style_pad_hor(b, c ? 10 : 22, 0);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(primary ? 0xC99AFF : 0x7B5BB0), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? 0x3B2368 : 0x1B1230), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x55349A), LV_STATE_PRESSED);
    lv_obj_set_style_opa(b, 110, LV_STATE_DISABLED);
    lv_obj_set_style_text_letter_space(l, c ? 1 : 2, 0);
    lv_obj_center(l);
    return b;
}

/* ---- Name sheet ------------------------------------------------------------------- */

static void set_status(settings_t *s, const char *value, bool failed)
{
    s->failed = failed && value != NULL;
    lv_label_set_text(s->status, value ? value
                                       : "Visible par les autres nœuds dans tes annonces. 31 octets au plus "
                                         "(un accent en compte deux).");
    lv_obj_set_style_text_color(s->status, lv_color_hex(s->failed ? 0xFF8FB5 : 0x8A82A0), 0);
}

static void place(settings_t *s)
{
    bool typing = !lv_obj_is_hidden(s->keyboard);
    if (typing) {
        /* Over the body, down to the body's bottom. */
        lv_obj_t *body = meshcore_workspace_body(s->workspace);
        lv_obj_update_layout(s->scrim);
        lv_area_t b, w;
        lv_obj_get_coords(body, &b);
        lv_obj_get_coords(s->scrim, &w);
        if (!meshcore_keyboard_docked(s->keyboard)) { /* docked: across the screen's bottom already */
            lv_obj_set_width(s->keyboard, lv_area_get_width(&b));
            lv_obj_set_align(s->keyboard, LV_ALIGN_TOP_LEFT); /* lv_keyboard starts bottom-aligned */
            lv_obj_set_pos(s->keyboard, b.x1 - w.x1, b.y2 - w.y1 + 1 - lv_obj_get_height(s->keyboard));
        }
    }
    lv_obj_align(s->panel, typing ? LV_ALIGN_TOP_MID : LV_ALIGN_CENTER, 0, typing ? (s->compact ? 4 : 10) : 0);
}

static void show_keyboard(settings_t *s, bool shown)
{
    meshcore_keyboard_show(s->keyboard, shown);
    lv_keyboard_set_textarea(s->keyboard, shown ? s->field : NULL);
    meshcore_keyboard_set_target(s->keyboard, shown ? s->field : NULL);
    if (shown) {
        meshcore_keyboard_set_layout(s->keyboard, MESHCORE_KEYBOARD_TEXT);
        lv_obj_move_foreground(s->keyboard);
    } else {
        lv_obj_remove_state(s->field, LV_STATE_FOCUSED);
    }
    place(s);
}

static void close_sheet(settings_t *s)
{
    show_keyboard(s, false);
    lv_obj_set_hidden(s->scrim, true);
    meshcore_overlay_hidden(s->scrim);
}

static void close_overlay(void *user) { close_sheet(user); }

/* A name typed but not sent yet. */
static bool name_unsaved(void *user)
{
    settings_t *s = user;
    return !s->waiting && s->model != NULL && strcmp(lv_textarea_get_text(s->field), meshcore_model_self_name(s->model)) != 0;
}

static const meshcore_overlay_ops_t sheet_ops = {close_overlay, name_unsaved};

static void refresh_sheet(settings_t *s)
{
    lv_obj_set_state(s->save, LV_STATE_DISABLED, s->waiting || s->model == NULL);
    lv_obj_set_state(s->field, LV_STATE_DISABLED, s->waiting);
}

/* Name without its outer spaces, into out; false if empty. */
static bool trimmed(const char *in, char out[MESHCORE_MODEL_NAME_SIZE])
{
    while (*in == ' ')
        ++in;
    size_t n = strlen(in);
    while (n > 0 && in[n - 1] == ' ')
        --n;
    if (n == 0 || n >= MESHCORE_MODEL_NAME_SIZE)
        return false;
    memcpy(out, in, n);
    out[n] = '\0';
    return true;
}

static void save(settings_t *s)
{
    if (s->waiting)
        return;
    char name[MESHCORE_MODEL_NAME_SIZE];
    const char *error = NULL;
    if (s->model == NULL)
        error = "Aucun module radio : impossible de renommer.";
    else if (!trimmed(lv_textarea_get_text(s->field), name))
        error = "Donne un nom au nœud (31 octets au plus).";
    else if (strcmp(name, meshcore_model_self_name(s->model)) == 0)
        error = "C’est déjà le nom de ce nœud.";
    else if (!meshcore_model_name_valid(name))
        error = "Nom invalide : caractères non pris en charge.";
    else if (!meshcore_model_request_name(s->model, name))
        error = "Un changement de nom est déjà en cours, réessaie dans un instant.";
    if (error != NULL) {
        set_status(s, error, true);
        return;
    }
    s->waiting = true;
    show_keyboard(s, false);
    set_status(s, "Envoi au module radio…", false);
    refresh_sheet(s);
}

static void edit_clicked(lv_event_t *e)
{
    settings_t *s = lv_event_get_user_data(e);
    if (s->model == NULL)
        return;
    if (!s->waiting) {
        lv_textarea_set_text(s->field, meshcore_model_self_name(s->model));
        set_status(s, NULL, false);
    }
    refresh_sheet(s);
    lv_obj_set_hidden(s->scrim, false);
    lv_obj_move_foreground(s->scrim);
    meshcore_overlay_shown(s->scrim, &sheet_ops, s);
    if (!s->waiting)
        show_keyboard(s, true);
    else
        place(s);
}

static void save_clicked(lv_event_t *e) { save(lv_event_get_user_data(e)); }
static void cancel_clicked(lv_event_t *e) { close_sheet(lv_event_get_user_data(e)); }

static void scrim_clicked(lv_event_t *e)
{
    settings_t *s = lv_event_get_user_data(e);
    if (lv_event_get_target(e) == s->scrim)
        meshcore_overlay_request_close(s->scrim);
}

static void advertise_clicked(lv_event_t *e)
{
    settings_t *s = lv_event_get_user_data(e);
    if (s->model != NULL && meshcore_model_request_advert(s->model, MESHCORE_ADVERT_ZERO_HOP)) {
        s->renamed = false;
        meshcore_settings_update(s->frame);
    }
}

static void field_event(lv_event_t *e)
{
    settings_t *s = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED) {
        if (!s->waiting)
            show_keyboard(s, true);
    } else if (code == LV_EVENT_INSERT) {
        /* The radio keeps 31 bytes of name: refuse anything longer. */
        const char *added = lv_event_get_param(e);
        if (added != NULL && strlen(lv_textarea_get_text(s->field)) + strlen(added) > MESHCORE_MODEL_NAME_SIZE - 1U)
            lv_textarea_set_insert_replace(s->field, "");
    } else if (code == LV_EVENT_VALUE_CHANGED && s->failed) {
        set_status(s, NULL, false); /* the user is fixing it */
    }
}

static void keyboard_action(lv_obj_t *keyboard, meshcore_keyboard_action_t action, void *user_data)
{
    (void)keyboard;
    settings_t *s = user_data;
    if (action == MESHCORE_KEYBOARD_HIDE)
        show_keyboard(s, false);
    else
        save(s);
}

static bool build_sheet(settings_t *s)
{
    bool c = s->compact;
    s->scrim = box(s->workspace, true);
    s->panel = s->scrim ? box(s->scrim, false) : NULL;
    if (s->panel == NULL || lv_obj_add_event_cb(s->scrim, scrim_clicked, LV_EVENT_CLICKED, s) == NULL)
        return false;
    lv_obj_set_floating(s->scrim, true);
    lv_obj_set_scroll_on_focus(s->scrim, false);
    lv_obj_set_size(s->scrim, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s->scrim, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s->scrim, 190, 0);
    lv_obj_set_size(s->panel, c ? lv_pct(94) : 620, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s->panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s->panel, c ? 12 : 22, 0);
    lv_obj_set_style_pad_row(s->panel, c ? 6 : 10, 0);
    lv_obj_set_style_radius(s->panel, 16, 0);
    lv_obj_set_style_border_width(s->panel, 1, 0);
    lv_obj_set_style_border_color(s->panel, lv_color_hex(0x7B4FD0), 0);
    lv_obj_set_style_bg_color(s->panel, lv_color_hex(0x120C1E), 0);
    lv_obj_set_style_bg_opa(s->panel, LV_OPA_COVER, 0);
    meshcore_ui_shadow(s->panel, 40, 0);
    lv_obj_set_style_shadow_color(s->panel, lv_color_hex(0x9A5DFF), 0);
    lv_obj_set_style_shadow_opa(s->panel, 70, 0);
    lv_obj_t *title = text(s->panel, "NOM DU NŒUD", meshcore_typography_controls(), 0xE2CCFF);
    s->field = lv_textarea_create(s->panel);
    s->status = text(s->panel, "", c ? meshcore_typography_micro() : meshcore_typography_mono(), 0x8A82A0);
    lv_obj_t *row = box(s->panel, false);
    if (title == NULL || s->field == NULL || s->status == NULL || row == NULL ||
        lv_obj_add_event_cb(s->field, field_event, LV_EVENT_ALL, s) == NULL)
        return false;
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_textarea_set_one_line(s->field, true);
    lv_textarea_set_placeholder_text(s->field, "T5 Marmande");
    lv_obj_set_size(s->field, lv_pct(100), c ? 34 : 46);
    lv_obj_set_scroll_on_focus(s->field, false);
    lv_obj_set_style_text_font(s->field, meshcore_typography_navigation(c ? 320 : 1280), 0);
    lv_obj_set_style_text_color(s->field, lv_color_hex(0xF0E8FF), 0);
    lv_obj_set_style_text_color(s->field, lv_color_hex(0x7F7598), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_bg_color(s->field, lv_color_hex(0x0E0A18), 0);
    lv_obj_set_style_bg_opa(s->field, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s->field, lv_color_hex(0x514269), 0);
    lv_obj_set_style_border_color(s->field, lv_color_hex(0xB58CF0), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(s->field, 1, 0);
    lv_obj_set_style_radius(s->field, 10, 0);
    lv_obj_set_style_pad_hor(s->field, c ? 6 : 14, 0);
    lv_obj_set_style_pad_ver(s->field, c ? 5 : 10, 0);
    meshcore_ui_text_cursor(s->field);
    if (!meshcore_field_setup(s->field, false)) /* selection, copy and paste */
        return false;
    lv_label_set_long_mode(s->status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s->status, lv_pct(100));
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    s->cancel = button(s, row, "FERMER", false, cancel_clicked);
    s->save = s->cancel ? button(s, row, "ENREGISTRER", true, save_clicked) : NULL;
    s->keyboard = s->save ? meshcore_keyboard_create(s->scrim, c, keyboard_action, s) : NULL;
    if (s->keyboard == NULL)
        return false;
    set_status(s, NULL, false);
    meshcore_keyboard_show(s->keyboard, false);
    lv_obj_set_hidden(s->scrim, true);
    return true;
}

/* ---- Page ----------------------------------------------------------------------------- */

static lv_obj_t *section(lv_obj_t *parent, bool compact)
{
    lv_obj_t *p = meshcore_ui_panel(parent);
    if (p == NULL)
        return NULL;
    lv_obj_set_size(p, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(p, compact ? 4 : 10, 0);
    lv_obj_set_style_pad_row(p, compact ? 1 : 4, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_color(p, lv_color_hex(0x352344), 0);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    return p;
}

static bool build_identity(settings_t *s, lv_obj_t *column, const lv_font_t *small)
{
    bool c = s->compact;
    lv_obj_t *identity = section(column, c);
    lv_obj_t *head = identity ? meshcore_ui_label(identity, "Nœud", meshcore_typography_brand(), 0xC4A1FF) : NULL;
    lv_obj_t *row = head ? box(identity, false) : NULL;
    lv_obj_t *caption = row ? meshcore_ui_label(row, "NOM", small, 0x9D8CBD) : NULL;
    s->name = caption ? text(row, "", meshcore_typography_navigation(c ? 320 : 1280), 0xF0E8FF) : NULL;
    /* Compact: the pictograms alone (antenna: advertise; pencil: edit). */
    s->advertise = s->name ? button(s, row, c ? LV_SYMBOL_WIFI : LV_SYMBOL_WIFI " ANNONCER", false, advertise_clicked)
                           : NULL;
    s->edit = s->advertise ? button(s, row, c ? LV_SYMBOL_EDIT : "MODIFIER", true, edit_clicked) : NULL;
    s->note = s->edit ? meshcore_ui_label(identity, "", small, 0x81758E) : NULL;
    s->key = s->note ? meshcore_ui_label(identity, "", small, 0xCBB8EA) : NULL;
    if (s->key == NULL)
        return false;
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, c ? 6 : 14, 0);
    lv_obj_set_style_pad_ver(row, c ? 2 : 4, 0);
    lv_obj_set_style_text_letter_space(caption, 2, 0);
    lv_obj_set_width(caption, LV_SIZE_CONTENT);
    lv_obj_set_hidden(caption, c);
    lv_obj_set_width(s->name, 0);
    lv_obj_set_flex_grow(s->name, 1);
    lv_label_set_long_mode(s->name, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_long_mode(s->note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s->note, lv_pct(100));
    lv_label_set_long_mode(s->key, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s->key, lv_pct(100));
    return true;
}

/* ---- Categories and quick settings ------------------------------------------------------ */

#define VIOLET 0xA874FFU
#define CYAN 0x4FD1E8U
#define AMBER 0xF5B142U
#define GREY 0x9D92B4U

static const struct {
    const char *name, *summary, *brief; /* brief: the 320 px tile */
    meshcore_options_icon_t icon;
    uint32_t hue;
} cats[CATS] = {
    {"Profil et annonces", "nom, clé publique, annonce automatique, position", "Profil", MESHCORE_OPTIONS_ICON_USER, VIOLET},
    {"Radio LoRa", "réglages LoRa, identifiants de chemin, relevé radio", "Radio", MESHCORE_OPTIONS_ICON_TOWER, AMBER},
    {"Contacts", "ajout automatique, favoris, nettoyage", "Contacts", MESHCORE_OPTIONS_ICON_USERS, VIOLET},
    {"Notifications", "ne pas déranger, nouveaux contacts", "Alertes", MESHCORE_OPTIONS_ICON_BELL, VIOLET},
    {"Position et carte", "GPS, position fixe, fond de carte", "Position", MESHCORE_OPTIONS_ICON_PIN, CYAN},
    {"Wi-Fi", "réseaux, accès Internet", "Wi-Fi", MESHCORE_OPTIONS_ICON_WIFI, CYAN},
    {"Date et heure", "fuseau, heure automatique ou manuelle", "Heure", MESHCORE_OPTIONS_ICON_CLOCK, CYAN},
    {"Stockage et sauvegardes", "sauvegardes, données de la microSD, réinitialisation", "Stockage", MESHCORE_OPTIONS_ICON_CARD,
     GREY},
    {"Écran et verrouillage", "thème, rétroéclairage, veille", "Écran", MESHCORE_OPTIONS_ICON_SUN, GREY},
    {"Clavier et langue", "disposition du clavier, langue", "Clavier", MESHCORE_OPTIONS_ICON_KEYBOARD, GREY},
    {"Diagnostic", "mémoire, fonctionnement, journaux", "Diagnostic", MESHCORE_OPTIONS_ICON_PULSE, GREY},
    {"Mise à jour et à propos", "version installée", "À propos", MESHCORE_OPTIONS_ICON_UPDATE, GREY},
};

static const struct {
    const char *name;
    meshcore_options_icon_t icon;
} quicks[QUICKS] = {
    {"Wi-Fi", MESHCORE_OPTIONS_ICON_WIFI},
    {"GPS", MESHCORE_OPTIONS_ICON_PIN},
    {"Vision nocturne", MESHCORE_OPTIONS_ICON_MOON},
    {"Ne pas déranger", MESHCORE_OPTIONS_ICON_BELL_OFF},
    {"Hors ligne", MESHCORE_OPTIONS_ICON_CLOUD_OFF},
};

/* A label's text, changed only when it differs (no needless redraw). */
static void set_text(lv_obj_t *label, const char *value)
{
    if (label != NULL && strcmp(lv_label_get_text(label), value) != 0)
        lv_label_set_text(label, value);
}

static bool quick_on(const settings_t *s, unsigned int q, char *state, size_t size)
{
    (void)s;
    const meshcore_prefs_t *p = meshcore_device_prefs();
    const meshcore_map_config_t *m = meshcore_map_config();
    meshcore_wifi_t *wifi = meshcore_connectivity_wifi();
    switch (q) {
    case MESHCORE_QUICK_WIFI: {
        const meshcore_wifi_status_t *w = wifi ? meshcore_wifi_status(wifi) : NULL;
        if (w == NULL)
            snprintf(state, size, "%s", "indisponible");
        else if (!w->enabled)
            snprintf(state, size, "%s", "coupé");
        else if (w->link == MESHCORE_WIFI_LINK_CONNECTED)
            snprintf(state, size, "%s", w->ssid);
        else
            snprintf(state, size, "%s", "activé, non connecté");
        return w != NULL && w->enabled;
    }
    case MESHCORE_QUICK_GPS:
        snprintf(state, size, "%s", m->gps_enabled ? "activé" : "coupé");
        return m->gps_enabled;
    case MESHCORE_QUICK_NIGHT:
        snprintf(state, size, "%s", p->theme == MESHCORE_THEME_NIGHT ? "filtre rouge" : "coupée");
        return p->theme == MESHCORE_THEME_NIGHT;
    case MESHCORE_QUICK_DND:
        snprintf(state, size, "%s", p->dnd ? "pas de bannière" : "coupé");
        return p->dnd;
    case MESHCORE_QUICK_OFFLINE:
        snprintf(state, size, "%s", m->offline_only ? "aucune requête Internet" : "Internet autorisé");
        return m->offline_only;
    default:
        state[0] = '\0';
        return false;
    }
}

static void tile_text(const settings_t *s, unsigned int c, char *out, size_t size)
{
    const meshcore_prefs_t *p = meshcore_device_prefs();
    const meshcore_model_t *m = s->model;
    char a[16], b[16];
    switch (c) {
    case MESHCORE_OPTIONS_PROFILE: {
        const char *name = m ? meshcore_model_self_name(m) : "";
        char every[32];
        meshcore_mesh_options_advert_text(p->advert_every_min, every, sizeof(every));
        static const char *const where[] = {"sans position", "position ~1 km", "position exacte"};
        if (!name[0])
            snprintf(out, size, "%s", "aucun module radio");
        else if (p->advert_every_min == 0 && p->advert_position == MESHCORE_ADVERT_POSITION_NONE)
            snprintf(out, size, "%s", name);
        else
            snprintf(out, size, "%s • annonce %s, %s", name, p->advert_every_min ? every : "à la main",
                     where[(unsigned int)p->advert_position % 3U]);
        break;
    }
    case MESHCORE_OPTIONS_RADIO: {
        const meshcore_radio_config_t *r = m ? meshcore_model_radio(m) : NULL;
        if (r == NULL || r->frequency_hz == 0) {
            snprintf(out, size, "%s", "aucun module radio");
            break;
        }
        meshcore_workspace_format_frequency(r->frequency_hz, a);
        meshcore_workspace_format_bandwidth(r->bandwidth_hz, b);
        if (r->has_tx_power)
            snprintf(out, size, "%s MHz • SF%u • %s kHz • %d dBm", a, r->spreading_factor, b, r->tx_power_dbm);
        else
            snprintf(out, size, "%s MHz • SF%u • %s kHz", a, r->spreading_factor, b);
        break;
    }
    case MESHCORE_OPTIONS_CONTACTS: {
        if (m == NULL) {
            snprintf(out, size, "%s", "aucun module radio");
            break;
        }
        const meshcore_autoadd_t *aa = meshcore_model_autoadd(m);
        const char *mode = !aa->manual ? "tous" : (aa->config & MESHCORE_AUTOADD_ALL_TYPES) ? "choisis" : "aucun";
        snprintf(out, size, "Ajout auto : %s • %u nœuds", mode, (unsigned int)meshcore_model_node_count(m));
        break;
    }
    case MESHCORE_OPTIONS_NOTIFICATIONS:
        snprintf(out, size, "%s", p->dnd ? "Ne pas déranger : actif" : "Bannière des nouveaux messages");
        break;
    case MESHCORE_OPTIONS_POSITION: {
        const meshcore_basemap_t *bm = meshcore_map_current_basemap();
        snprintf(out, size, "GPS %s • %s", meshcore_map_config()->gps_enabled ? "activé" : "coupé",
                 bm != NULL ? bm->name : "aucun fond");
        break;
    }
    case MESHCORE_OPTIONS_NETWORK: {
        meshcore_wifi_t *wifi = meshcore_connectivity_wifi();
        const meshcore_wifi_status_t *w = wifi ? meshcore_wifi_status(wifi) : NULL;
        if (w == NULL)
            snprintf(out, size, "%s", "module Wi-Fi absent");
        else if (!w->enabled)
            snprintf(out, size, "%s", "Wi-Fi coupé");
        else if (w->link == MESHCORE_WIFI_LINK_CONNECTED)
            snprintf(out, size, "%s • %s", w->ssid,
                     w->internet == MESHCORE_INTERNET_OK ? "Internet OK" : "sans Internet");
        else
            snprintf(out, size, "%u réseau(x) connu(s)", (unsigned int)w->known_count);
        break;
    }
    case MESHCORE_OPTIONS_CLOCK:
        snprintf(out, size, "%s • %s", p->time_auto ? "Automatique" : "Manuelle",
                 meshcore_prefs_timezone(p->timezone)->label);
        break;
    case MESHCORE_OPTIONS_STORAGE:
        snprintf(out, size, "%s", meshcore_map_card_present() ? "microSD présente" : "aucune microSD");
        break;
    case MESHCORE_OPTIONS_SCREEN:
        snprintf(out, size, "%s • %u %%", meshcore_prefs_theme_name(p->theme), p->backlight);
        break;
    case MESHCORE_OPTIONS_KEYBOARD:
        snprintf(out, size, "%s • %s", meshcore_prefs_layout_name(p->layout), meshcore_prefs_language_name(p->language));
        break;
    case MESHCORE_OPTIONS_DIAGNOSTIC:
        snprintf(out, size, "%s", "Mémoire, journaux");
        break;
    case MESHCORE_OPTIONS_ABOUT:
        snprintf(out, size, "CORE5 %s", MESHCORE_CORE5_VERSION);
        break;
    default:
        out[0] = '\0';
        break;
    }
}

static void refresh_landing(settings_t *s)
{
    char t[96];
    for (unsigned int q = 0; q < QUICKS; ++q) {
        bool on = quick_on(s, q, t, sizeof(t));
        set_text(s->quick_state[q], t);
        if (lv_obj_has_state(s->quick[q], LV_STATE_CHECKED) != on) {
            lv_obj_set_state(s->quick[q], LV_STATE_CHECKED, on);
            lv_obj_invalidate(s->quick[q]); /* its icon's colour */
        }
    }
    lv_obj_set_state(s->quick[MESHCORE_QUICK_WIFI], LV_STATE_DISABLED, meshcore_connectivity_wifi() == NULL);
    for (unsigned int c = 0; c < CATS; ++c) {
        tile_text(s, c, t, sizeof(t));
        set_text(s->tile_state[c], t);
    }
}

static void quick_clicked(lv_event_t *e)
{
    settings_t *s = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_current_target(e);
    meshcore_prefs_t p = *meshcore_device_prefs();
    meshcore_map_config_t m = *meshcore_map_config();
    if (t == s->quick[MESHCORE_QUICK_WIFI]) {
        meshcore_wifi_t *wifi = meshcore_connectivity_wifi();
        if (wifi != NULL)
            meshcore_wifi_enable(wifi, !meshcore_wifi_status(wifi)->enabled);
    } else if (t == s->quick[MESHCORE_QUICK_GPS]) {
        m.gps_enabled = !m.gps_enabled;
        meshcore_map_set_config(&m);
    } else if (t == s->quick[MESHCORE_QUICK_NIGHT]) {
        p.theme = p.theme == MESHCORE_THEME_NIGHT ? MESHCORE_THEME_VIOLET : MESHCORE_THEME_NIGHT;
        meshcore_device_set_prefs(&p);
    } else if (t == s->quick[MESHCORE_QUICK_DND]) {
        p.dnd = !p.dnd;
        meshcore_device_set_prefs(&p);
    } else if (t == s->quick[MESHCORE_QUICK_OFFLINE]) {
        m.offline_only = !m.offline_only;
        meshcore_map_set_config(&m);
    }
    meshcore_settings_update(s->frame);
}

/* Icons, and a tile's colour bar along its top edge. */
static void draw_quick(lv_event_t *e)
{
    settings_t *s = lv_event_get_user_data(e);
    lv_obj_t *o = lv_event_get_current_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (layer == NULL)
        return;
    for (unsigned int q = 0; q < QUICKS; ++q)
        if (s->quick[q] == o) {
            lv_area_t a;
            lv_obj_get_coords(o, &a);
            bool on = lv_obj_has_state(o, LV_STATE_CHECKED);
            int32_t size = s->compact ? 20 : 26;
            int32_t cx = s->compact ? (a.x1 + a.x2) / 2 : a.x1 + 10 + size / 2;
            meshcore_options_icon_draw(layer, quicks[q].icon, cx, (a.y1 + a.y2) / 2, size, 2, on ? 0xF2ECFF : 0x8F84A3);
        }
}

static void draw_tile(lv_event_t *e)
{
    settings_t *s = lv_event_get_user_data(e);
    lv_obj_t *o = lv_event_get_current_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (layer == NULL)
        return;
    for (unsigned int c = 0; c < CATS; ++c)
        if (s->tile[c] == o) {
            lv_area_t a;
            lv_obj_get_coords(o, &a);
            lv_draw_rect_dsc_t bar;
            lv_draw_rect_dsc_init(&bar);
            bar.bg_color = lv_color_hex(cats[c].hue);
            bar.bg_opa = LV_OPA_COVER;
            lv_area_t b = {a.x1 + 12, a.y1 + 1, a.x2 - 12, a.y1 + 3};
            lv_draw_rect(layer, &bar, &b);
            int32_t size = s->compact ? 22 : 32;
            int32_t pad = s->compact ? 8 : 16;
            meshcore_options_icon_draw(layer, cats[c].icon, a.x1 + pad + size / 2, a.y1 + pad + 4 + size / 2, size, 2,
                                       cats[c].hue);
        }
}

static void show_page(settings_t *s, int category)
{
    meshcore_settings_dismiss(s->frame); /* no sheet stays open over another page */
    s->open = category;
    lv_obj_set_hidden(s->landing, category >= 0);
    lv_obj_set_hidden(s->page, category < 0);
    for (int c = 0; c < CATS; ++c)
        lv_obj_set_hidden(s->column[c], c != category);
    if (category >= 0) {
        set_text(s->page_title, cats[category].name);
        set_text(s->page_summary, cats[category].summary);
        lv_obj_scroll_to_y(s->column[category], 0, LV_ANIM_OFF);
    }
    meshcore_settings_update(s->frame);
}

static void tile_clicked(lv_event_t *e)
{
    settings_t *s = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_current_target(e);
    for (int c = 0; c < CATS; ++c)
        if (s->tile[c] == t)
            show_page(s, c);
}

static void back_clicked(lv_event_t *e) { show_page(lv_event_get_user_data(e), -1); }

static void tick(lv_timer_t *timer)
{
    settings_t *s = lv_timer_get_user_data(timer);
    if (s->frame == NULL)
        return;
    if (s->open < 0 && lv_obj_is_visible(s->landing))
        refresh_landing(s); /* the Wi-Fi link, the GPS... change on their own */
    uint32_t now;
    if (s->model == NULL || !meshcore_model_now(s->model, &now))
        now = lv_tick_get();
    meshcore_mesh_options_tick(&s->mesh_options, now); /* the radio survey, while shown */
}

static lv_obj_t *card(settings_t *s, lv_obj_t *parent, lv_event_cb_t clicked, lv_event_cb_t draw)
{
    lv_obj_t *b = box(parent, true);
    if (b == NULL || lv_obj_add_event_cb(b, clicked, LV_EVENT_CLICKED, s) == NULL ||
        lv_obj_add_event_cb(b, draw, LV_EVENT_DRAW_POST, s) == NULL)
        return NULL;
    lv_obj_set_style_radius(b, s->compact ? 8 : 14, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x2E2640), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x7C4CE0), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x0D0B16), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1B1230), LV_STATE_PRESSED);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    return b;
}

static lv_obj_t *wrap_label(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, bool dots)
{
    lv_obj_t *l = text(parent, "", font, colour);
    if (l != NULL) {
        lv_obj_set_width(l, lv_pct(100));
        lv_label_set_long_mode(l, dots ? LV_LABEL_LONG_MODE_DOTS : LV_LABEL_LONG_MODE_WRAP);
    }
    return l;
}

static bool build_landing(settings_t *s)
{
    bool c = s->compact;
    s->landing = meshcore_ui_panel(s->frame);
    s->quick_row = s->landing ? meshcore_ui_panel(s->landing) : NULL;
    s->grid = s->quick_row ? meshcore_ui_panel(s->landing) : NULL;
    if (s->grid == NULL)
        return false;
    lv_obj_set_size(s->landing, lv_pct(100), lv_pct(100));
    lv_obj_set_flex_flow(s->landing, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s->landing, c ? 6 : 12, 0);
    lv_obj_set_size(s->quick_row, lv_pct(100), c ? 44 : 66);
    lv_obj_set_flex_flow(s->quick_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s->quick_row, c ? 4 : 10, 0);
    for (unsigned int q = 0; q < QUICKS; ++q) {
        lv_obj_t *b = card(s, s->quick_row, quick_clicked, draw_quick);
        if (b == NULL)
            return false;
        s->quick[q] = b;
        lv_obj_set_height(b, lv_pct(100));
        lv_obj_set_width(b, 1);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_left(b, c ? 2 : 46, 0);
        lv_obj_set_style_pad_right(b, c ? 2 : 4, 0);
        lv_obj_set_style_pad_row(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x22163C), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(b, lv_color_hex(0x7C4CE0), LV_STATE_CHECKED);
        lv_obj_set_style_opa(b, 110, LV_STATE_DISABLED);
        s->quick_name[q] = wrap_label(b, meshcore_typography_controls(), 0xF0E8FF, true);
        s->quick_state[q] = wrap_label(b, meshcore_typography_micro(), 0xA99DBE, true);
        if (s->quick_state[q] == NULL)
            return false;
        /* One line each, cut with "…" rather than wrapped. */
        lv_obj_set_height(s->quick_name[q], lv_font_get_line_height(meshcore_typography_controls()));
        lv_obj_set_height(s->quick_state[q], lv_font_get_line_height(meshcore_typography_micro()));
        lv_label_set_text_static(s->quick_name[q], quicks[q].name);
        lv_obj_set_hidden(s->quick_name[q], c); /* compact: the icon alone */
        lv_obj_set_hidden(s->quick_state[q], c);
    }
    /* The tiles: 4 × 3 filling the rest; compact, 3 columns that scroll. */
    static const int32_t cols4[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static const int32_t rows3[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static const int32_t cols3[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static const int32_t rows4[] = {84, 84, 84, 84, LV_GRID_TEMPLATE_LAST};
    lv_obj_set_width(s->grid, lv_pct(100));
    lv_obj_set_flex_grow(s->grid, 1);
    lv_obj_set_layout(s->grid, LV_LAYOUT_GRID);
    lv_obj_set_grid_dsc_array(s->grid, c ? cols3 : cols4, c ? rows4 : rows3);
    lv_obj_set_style_pad_column(s->grid, c ? 4 : 12, 0);
    lv_obj_set_style_pad_row(s->grid, c ? 4 : 12, 0);
    if (c && !meshcore_ui_scroller(s->grid))
        return false;
    for (unsigned int i = 0; i < CATS; ++i) {
        lv_obj_t *b = card(s, s->grid, tile_clicked, draw_tile);
        if (b == NULL)
            return false;
        s->tile[i] = b;
        unsigned int per_row = c ? 3 : 4;
        lv_obj_set_grid_cell(b, LV_GRID_ALIGN_STRETCH, (int32_t)(i % per_row), 1, LV_GRID_ALIGN_STRETCH,
                             (int32_t)(i / per_row), 1);
        lv_obj_set_style_pad_all(b, c ? 6 : 16, 0);
        lv_obj_set_style_pad_top(b, c ? 34 : s->narrow ? 46 : 60, 0);
        lv_obj_set_style_pad_row(b, c ? 0 : 4, 0);
        s->tile_name[i] = wrap_label(b, c ? meshcore_typography_micro() : meshcore_typography_navigation(1280), 0xF2ECFF,
                                     false); /* compact: on two lines */
        s->tile_state[i] = wrap_label(b, c ? meshcore_typography_micro() : meshcore_typography_mono(), 0xA99DBE, c);
        if (s->tile_state[i] == NULL)
            return false;
        lv_label_set_text_static(s->tile_name[i], c || s->narrow ? cats[i].brief : cats[i].name);
        lv_obj_set_hidden(s->tile_state[i], c || s->narrow);
    }
    return true;
}

static bool build_page(settings_t *s)
{
    bool c = s->compact;
    s->page = meshcore_ui_panel(s->frame);
    s->page_head = s->page ? meshcore_ui_panel(s->page) : NULL;
    s->back = s->page_head ? button(s, s->page_head, c ? LV_SYMBOL_LEFT : LV_SYMBOL_LEFT " OPTIONS", false, back_clicked)
                           : NULL;
    s->page_title = s->back ? text(s->page_head, "", c ? meshcore_typography_controls() : meshcore_typography_section(),
                                   0xF2ECFF)
                            : NULL;
    s->page_summary = s->page_title ? text(s->page_head, "", meshcore_typography_micro(), 0x8A82A0) : NULL;
    if (s->page_summary == NULL)
        return false;
    lv_obj_set_size(s->page, lv_pct(100), lv_pct(100));
    lv_obj_set_flex_flow(s->page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s->page, c ? 4 : 10, 0);
    lv_obj_set_size(s->page_head, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s->page_head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s->page_head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s->page_head, c ? 6 : 16, 0);
    lv_label_set_long_mode(s->page_title, LV_LABEL_LONG_MODE_DOTS);
    if (c) { /* the title takes the room left by the back button */
        lv_obj_set_width(s->page_title, 1);
        lv_obj_set_flex_grow(s->page_title, 1);
    }
    lv_label_set_long_mode(s->page_summary, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s->page_summary, 1);
    lv_obj_set_flex_grow(s->page_summary, 1);
    lv_obj_set_hidden(s->page_summary, c);
    for (unsigned int i = 0; i < CATS; ++i) {
        lv_obj_t *col = meshcore_ui_panel(s->page);
        if (col == NULL || !meshcore_ui_scroller(col))
            return false;
        s->column[i] = col;
        lv_obj_set_width(col, lv_pct(100));
        lv_obj_set_flex_grow(col, 1);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(col, c ? 3 : 10, 0);
        lv_obj_set_style_pad_right(col, c ? 6 : 14, 0); /* clear of the scroll bar */
        lv_obj_set_hidden(col, true);
    }
    return true;
}

static void dnd_changed(lv_event_t *e)
{
    settings_t *s = lv_event_get_user_data(e);
    meshcore_prefs_t p = *meshcore_device_prefs();
    p.dnd = lv_obj_has_state(s->dnd, LV_STATE_CHECKED);
    meshcore_device_set_prefs(&p);
    meshcore_settings_update(s->frame);
}

/* Child i of holder, or NULL. */
static lv_obj_t *child(lv_obj_t *holder, int32_t i)
{
    return holder != NULL && (uint32_t)i < lv_obj_get_child_count(holder) ? lv_obj_get_child(holder, i) : NULL;
}

static bool move(lv_obj_t *obj, lv_obj_t *to)
{
    if (obj == NULL || to == NULL)
        return false;
    lv_obj_set_parent(obj, to);
    return true;
}

/* A section title (its first child, a label) said otherwise. */
static void retitle(lv_obj_t *sec, const char *title)
{
    lv_obj_t *l = child(sec, 0);
    if (l != NULL && lv_obj_check_type(l, &lv_label_class))
        lv_label_set_text(l, title);
}

/* The parts, built as before, then their sections spread over the pages. */
static bool build_parts(settings_t *s)
{
    bool c = s->compact;
    const lv_font_t *small = c ? meshcore_typography_micro() : meshcore_typography_mono();
    lv_obj_t **col = s->column;
    /* Profil et annonces */
    if (!build_identity(s, col[MESHCORE_OPTIONS_PROFILE], small))
        return false;
    /* Radio LoRa, Contacts: one holder, its Contacts section moved. */
    s->mesh = meshcore_mesh_settings_create(col[MESHCORE_OPTIONS_RADIO], s->workspace, c);
    if (s->mesh == NULL || !move(child(s->mesh, 1), col[MESHCORE_OPTIONS_CONTACTS]))
        return false;
    /* Notifications */
    lv_obj_t *sec = meshcore_form_section(col[MESHCORE_OPTIONS_NOTIFICATIONS], "Messages reçus", c);
    if (sec == NULL || (s->dnd = meshcore_form_switch(sec, "Ne pas déranger", c, dnd_changed, s)) == NULL ||
        meshcore_form_text(sec, "Plus de bannière à l’arrivée d’un message : ils t’attendent, non lus, dans Messages.",
                           true, 0x81758E, true, c) == NULL)
        return false;
    /* MeshCore options (0.8.0): adverts, path identifiers, radio survey,
     * new-contact alert. */
    if (!meshcore_mesh_options_build(&s->mesh_options, col[MESHCORE_OPTIONS_PROFILE], col[MESHCORE_OPTIONS_RADIO],
                                     col[MESHCORE_OPTIONS_NOTIFICATIONS], c))
        return false;
    /* Position et carte: GPS first, then the map. */
    if ((s->map = meshcore_map_settings_create(col[MESHCORE_OPTIONS_POSITION], s->workspace)) == NULL ||
        (s->gps = meshcore_map_settings_gps(s->map, col[MESHCORE_OPTIONS_POSITION])) == NULL)
        return false;
    lv_obj_move_to_index(s->gps, 0);
    /* Wi-Fi; Bluetooth hidden: no driver on the Tab5 yet. */
    if ((s->wifi = meshcore_wifi_settings_create(col[MESHCORE_OPTIONS_NETWORK], s->workspace)) == NULL ||
        (s->bluetooth = meshcore_bluetooth_settings_create(col[MESHCORE_OPTIONS_NETWORK], c)) == NULL)
        return false;
    lv_obj_set_hidden(s->bluetooth, true);
    /* Écran, Clavier et langue, Date et heure: the display holder's
     * sections (Thème, Son, Clavier, Langue, Horloge, Affichage, Veille). */
    if ((s->display = meshcore_display_settings_create(col[MESHCORE_OPTIONS_SCREEN], c)) == NULL)
        return false;
    lv_obj_t *theme = child(s->display, 0), *sound = child(s->display, 1), *layout = child(s->display, 2),
             *language = child(s->display, 3), *clock = child(s->display, 4);
    if (theme == NULL || !move(layout, col[MESHCORE_OPTIONS_KEYBOARD]) || !move(language, col[MESHCORE_OPTIONS_KEYBOARD]) ||
        !move(clock, col[MESHCORE_OPTIONS_CLOCK]) || sound == NULL)
        return false;
    /* Son (0.9.0): with the notifications, where its sounds come from. */
    if (!move(sound, col[MESHCORE_OPTIONS_NOTIFICATIONS]))
        return false;
    /* Stockage, Diagnostic: the tools holder's sections (Outils, Sauvegardes,
     * Données de la microSD, Journaux); the reset goes to a danger zone. */
    if ((s->tools = meshcore_tools_settings_create(col[MESHCORE_OPTIONS_STORAGE], c)) == NULL)
        return false;
    lv_obj_t *tools = child(s->tools, 0), *logs = child(s->tools, 3);
    meshcore_device_settings_snapshot_t ds;
    if (!meshcore_device_settings_snapshot(s->tools, &ds) || ds.reset == NULL || !move(tools, col[MESHCORE_OPTIONS_DIAGNOSTIC]) ||
        !move(logs, col[MESHCORE_OPTIONS_DIAGNOSTIC]))
        return false;
    retitle(tools, "Appareil");
    lv_obj_t *danger = meshcore_form_section(col[MESHCORE_OPTIONS_STORAGE], "Zone de danger", c);
    if (danger == NULL || !move(lv_obj_get_parent(ds.reset), danger) ||
        meshcore_form_text(danger, "Remet tous les réglages de CORE5 à zéro. Les messages, les contacts de la radio et "
                                   "les données de la microSD restent.",
                           true, 0x81758E, true, c) == NULL)
        return false;
    retitle(danger, "Zone de danger");
    /* Mise à jour et à propos: the version, RECHERCHER (GitHub Releases,
     * 0.8.1) and the automatic check (0.9.0). */
    if ((s->update = meshcore_update_settings_create(col[MESHCORE_OPTIONS_ABOUT], c)) == NULL)
        return false;
    return true;
}

static void workspace_deleted(lv_event_t *e)
{
    if (lv_event_get_target(e) != lv_event_get_current_target(e))
        return;
    settings_t *s = lv_event_get_user_data(e);
    if (s->timer != NULL)
        lv_timer_delete(s->timer);
    if (s->frame != NULL)
        lv_obj_set_user_data(s->frame, NULL);
    lv_free(s);
}

lv_obj_t *meshcore_settings_create(lv_obj_t *workspace)
{
    lv_obj_t *body = meshcore_workspace_body(workspace);
    settings_t *s = body ? lv_zalloc(sizeof(*s)) : NULL;
    if (s == NULL)
        return NULL;
    if (lv_obj_add_event_cb(workspace, workspace_deleted, LV_EVENT_DELETE, s) == NULL) {
        lv_free(s);
        return NULL;
    }
    s->workspace = workspace;
    s->compact = meshcore_ui_compact(workspace);
    {
        lv_display_t *d = lv_obj_get_display(workspace);
        s->narrow = !s->compact && d != NULL && lv_display_get_horizontal_resolution(d) < 1000;
    }
    s->open = -1;
    s->frame = meshcore_ui_panel(body);
    if (s->frame == NULL)
        goto fail;
    lv_obj_set_user_data(s->frame, s);
    lv_obj_set_size(s->frame, lv_pct(100), lv_pct(100));
    if (!build_landing(s) || !build_page(s) || !build_parts(s) || !build_sheet(s) ||
        (s->timer = lv_timer_create(tick, REFRESH_MS, s)) == NULL)
        goto fail;
    /* The whole page for the settings: no header, no cards (0.7.0). */
    meshcore_workspace_set_headless(workspace, true);
    show_page(s, -1);
    return s->frame;
fail:
    LV_LOG_ERROR("Cannot assemble the Options screen");
    if (s->timer != NULL)
        lv_timer_delete(s->timer);
    s->timer = NULL;
    if (s->scrim != NULL)
        lv_obj_delete(s->scrim);
    s->scrim = NULL;
    if (s->frame != NULL) {
        lv_obj_set_user_data(s->frame, NULL);
        lv_obj_delete(s->frame);
        s->frame = NULL;
    }
    return NULL; /* s is freed with the workspace */
}

void meshcore_settings_bind_model(lv_obj_t *settings, meshcore_model_t *model)
{
    settings_t *s = state(settings);
    if (s == NULL)
        return;
    close_sheet(s);
    s->model = model;
    s->waiting = s->renamed = false;
    meshcore_mesh_settings_bind_model(s->mesh, model);
    meshcore_mesh_options_bind_model(&s->mesh_options, model);
    meshcore_tools_settings_bind_model(s->tools, model);
    meshcore_settings_update(settings);
}

void meshcore_settings_update(lv_obj_t *settings)
{
    settings_t *s = state(settings);
    if (s == NULL)
        return;
    const char *name = s->model ? meshcore_model_self_name(s->model) : "";
    set_text(s->name, name[0] ? name : "—");
    if (s->waiting && s->model != NULL) {
        meshcore_action_state_t st = meshcore_model_name_state(s->model);
        if (st == MESHCORE_ACTION_IDLE) {
            s->waiting = false;
            s->renamed = true;
            close_sheet(s);
        } else if (st == MESHCORE_ACTION_FAILED) {
            s->waiting = false;
            set_status(s, "Échec : le module radio n’a pas enregistré le nom. Vérifie la connexion.", true);
        }
    }
    bool advert_busy = s->model != NULL && (meshcore_model_advert_state(s->model) == MESHCORE_ACTION_QUEUED ||
                                            meshcore_model_advert_state(s->model) == MESHCORE_ACTION_RUNNING);
    lv_obj_set_hidden(s->advertise, !s->renamed);
    lv_obj_set_state(s->advertise, LV_STATE_DISABLED, advert_busy);
    lv_obj_set_state(s->edit, LV_STATE_DISABLED, s->model == NULL);
    const char *note = s->model == NULL ? "Aucun module radio : nom indisponible."
                       : s->renamed     ? "Nom enregistré : les autres le verront à ta prochaine annonce."
                       : advert_busy    ? "Annonce en cours…"
                                        : "Le nom que les autres nœuds voient dans tes annonces (CMD_SET_ADVERT_NAME).";
    set_text(s->note, note);
    const uint8_t *key = s->model ? meshcore_model_self_key(s->model) : NULL;
    char t[96] = "Clé publique : inconnue (aucun module radio).";
    if (key != NULL)
        snprintf(t, sizeof(t), "Clé publique : %02X%02X%02X%02X%02X%02X%02X%02X… (partagée par le QR de Contacts)", key[0],
                 key[1], key[2], key[3], key[4], key[5], key[6], key[7]);
    set_text(s->key, t);
    lv_obj_set_state(s->dnd, LV_STATE_CHECKED, meshcore_device_prefs()->dnd);
    meshcore_mesh_options_update(&s->mesh_options);
    refresh_sheet(s);
    if (s->open < 0) { /* the tiles: their states */
        refresh_landing(s);
        return;
    }
    switch (s->open) { /* the page shown, and the parts on it */
    case MESHCORE_OPTIONS_RADIO:
    case MESHCORE_OPTIONS_CONTACTS:
        meshcore_mesh_settings_update(s->mesh);
        break;
    case MESHCORE_OPTIONS_POSITION:
        meshcore_map_settings_update(s->map);
        break;
    case MESHCORE_OPTIONS_NETWORK:
        meshcore_wifi_settings_update(s->wifi);
        break;
    case MESHCORE_OPTIONS_CLOCK:
    case MESHCORE_OPTIONS_SCREEN:
    case MESHCORE_OPTIONS_KEYBOARD:
        meshcore_device_settings_update(s->display);
        break;
    case MESHCORE_OPTIONS_STORAGE:
    case MESHCORE_OPTIONS_DIAGNOSTIC:
        meshcore_device_settings_update(s->tools);
        break;
    case MESHCORE_OPTIONS_ABOUT:
        meshcore_device_settings_update(s->update);
        break;
    default:
        break;
    }
}

void meshcore_settings_dismiss(lv_obj_t *settings)
{
    settings_t *s = state(settings);
    if (s != NULL) {
        close_sheet(s);
        meshcore_map_settings_dismiss(s->map);
        meshcore_wifi_settings_dismiss(s->wifi);
        meshcore_mesh_settings_dismiss(s->mesh);
    }
}

void meshcore_settings_leave(lv_obj_t *settings)
{
    settings_t *s = state(settings);
    if (s == NULL)
        return;
    if (s->open >= 0)
        show_page(s, -1); /* closes the sheets too */
    else
        meshcore_settings_dismiss(settings);
}

lv_obj_t *meshcore_settings_wifi(lv_obj_t *settings)
{
    settings_t *s = state(settings);
    return s ? s->wifi : NULL;
}

bool meshcore_settings_open(lv_obj_t *settings, int category)
{
    settings_t *s = state(settings);
    if (s == NULL || category < -1 || category >= CATS)
        return false;
    show_page(s, category);
    return true;
}

int meshcore_settings_opened(lv_obj_t *settings)
{
    settings_t *s = state(settings);
    return s ? s->open : -1;
}

lv_obj_t *meshcore_settings_part(lv_obj_t *settings, meshcore_settings_part_t part)
{
    settings_t *s = state(settings);
    if (s == NULL)
        return NULL;
    switch (part) {
    case MESHCORE_SETTINGS_DISPLAY:
        return s->display;
    case MESHCORE_SETTINGS_MESH:
        return s->mesh;
    case MESHCORE_SETTINGS_BLUETOOTH:
        return s->bluetooth;
    case MESHCORE_SETTINGS_GPS:
        return s->gps;
    case MESHCORE_SETTINGS_TOOLS:
        return s->tools;
    case MESHCORE_SETTINGS_UPDATE:
        return s->update;
    }
    return NULL;
}

const meshcore_mesh_options_t *meshcore_settings_mesh_options(lv_obj_t *settings)
{
    settings_t *s = state(settings);
    return s ? &s->mesh_options : NULL;
}

lv_obj_t *meshcore_settings_map(lv_obj_t *settings)
{
    settings_t *s = state(settings);
    return s ? s->map : NULL;
}

bool meshcore_settings_snapshot(lv_obj_t *settings, meshcore_settings_snapshot_t *out)
{
    settings_t *s = state(settings);
    if (s == NULL || out == NULL)
        return false;
    memset(out, 0, sizeof(*out));
    snprintf(out->name, sizeof(out->name), "%s", s->model ? meshcore_model_self_name(s->model) : "");
    out->editing = !lv_obj_is_hidden(s->scrim);
    out->keyboard = !lv_obj_is_hidden(s->keyboard);
    out->waiting = s->waiting;
    out->renamed = s->renamed;
    if (s->failed)
        snprintf(out->error, sizeof(out->error), "%s", lv_label_get_text(s->status));
    out->edit = s->edit;
    out->field = s->field;
    out->save = s->save;
    out->cancel = s->cancel;
    out->advertise = s->advertise;
    out->open = s->open;
    out->landing = s->landing;
    out->page = s->page;
    out->back = s->back;
    out->dnd = s->dnd;
    for (unsigned int c = 0; c < CATS; ++c) {
        out->tiles[c] = s->tile[c];
        out->columns[c] = s->column[c];
        snprintf(out->tile_name[c], sizeof(out->tile_name[c]), "%s", lv_label_get_text(s->tile_name[c]));
        snprintf(out->tile_state[c], sizeof(out->tile_state[c]), "%s", lv_label_get_text(s->tile_state[c]));
    }
    for (unsigned int q = 0; q < QUICKS; ++q) {
        out->quick[q] = s->quick[q];
        out->quick_on[q] = lv_obj_has_state(s->quick[q], LV_STATE_CHECKED);
        snprintf(out->quick_state[q], sizeof(out->quick_state[q]), "%s", lv_label_get_text(s->quick_state[q]));
    }
    snprintf(out->page_title, sizeof(out->page_title), "%s", s->open >= 0 ? lv_label_get_text(s->page_title) : "");
    return true;
}
