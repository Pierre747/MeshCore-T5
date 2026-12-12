#include "meshcore_device_settings.h"
#include "app/meshcore_backup.h"
#include "app/meshcore_logbook.h"
#include "app/meshcore_storage.h"
#include "app/meshcore_trace.h"
#include "app/meshcore_update.h"
#include "app/meshcore_version.h"
#include "meshcore_connectivity.h"
#include "meshcore_device.h"
#include "meshcore_form.h"
#include "meshcore_map.h"
#include "meshcore_typography.h"
#include "meshcore_ui_common.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define CONFIRM_MS 4000U
/* The update check (0.8.1): one for the program, its thread outlives the
 * screens; a result is shown by the section that asked. */
static meshcore_update_check_t updates;
static bool updates_ready;
/* Automatic check (0.9.0): when it last ran (lv tick), whether it ever did,
 * the version already announced, and who shows the banner. */
static uint32_t auto_last_ms;
static bool auto_ran;
static char auto_told[24]; /* as meshcore_update_release_t.tag */
static void (*auto_notice)(void *, const char *, bool);
static void *auto_notice_context;
#define TICK_MS 300U

typedef enum { DISPLAY, BLUETOOTH, TOOLS, UPDATE } kind_t;

typedef struct {
    kind_t kind;
    bool compact;
    lv_obj_t *holder;
    lv_timer_t *timer;
    meshcore_model_t *model; /* borrowed (tools) */
    /* display */
    lv_obj_t *theme[2], *sound, *volume, *volume_text, *touch_sound, *sound_test, *layout[3], *language[2], *language_note,
        *clock_24h, *zone_less, *zone_more, *zone, *time_auto, *time_row, *hour_less, *hour_more, *minute_less,
        *minute_more, *time, *set_time, *backlight, *backlight_text, *scale, *scale_note, *sleep_less, *sleep_more, *sleep, *lock_less,
        *lock_more, *lock, *saver, *off_row, *off_less, *off_more, *off;
    int hour, minute; /* time being set by hand */
    /* Bluetooth */
    lv_obj_t *bt, *bt_scan, *bt_status, *bt_paired_box, *bt_found_box, *bt_paired_head, *bt_found_head;
    lv_obj_t *bt_found[MESHCORE_BT_MAX_FOUND], *bt_pair[MESHCORE_BT_MAX_FOUND];
    lv_obj_t *bt_paired[MESHCORE_BT_MAX_PAIRED], *bt_forget[MESHCORE_BT_MAX_PAIRED];
    unsigned int bt_found_rows, bt_paired_rows;
    char bt_seen[512]; /* what the lists show, to rebuild only on a change */
    /* tools */
    lv_obj_t *info, *reset, *export_backup, *restore, *backup_status, *logs, *logs_status, *card_recover, *card_status;
    char card_note[96]; /* the last RÉCUPÉRER, shown under the summary */
    uint32_t reset_at, restore_at;
    /* What needs the microSD or a heap walk is read when the section comes
     * into view, after an action, and the memory line every 10 s: on the
     * Tab5 each read blocks the interface (0.3.7: Options sluggish). */
    uint32_t info_at; /* 0: due */
    bool card_known, card, backup_any, was_visible;
    /* update */
    lv_obj_t *check, *update_status, *auto_check, *beta;
    bool checking;
    bool auto_run; /* the check under way is the automatic one */
    /* Its sections, which Options may move to other pages (0.7.0): the
     * holder is in view when one of them is. */
    lv_obj_t *sections[8];
} holder_t;

static void show(lv_obj_t *o, bool visible)
{
    if (o == NULL) return;
    lv_obj_set_hidden(o, !visible);
}

static holder_t *state(lv_obj_t *holder) { return holder ? lv_obj_get_user_data(holder) : NULL; }

static void holder_deleted(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    if (lv_event_get_target(e) != obj)
        return;
    holder_t *h = lv_obj_get_user_data(obj);
    if (h == NULL)
        return;
    if (h->timer != NULL)
        lv_timer_delete(h->timer);
    lv_obj_set_user_data(obj, NULL);
    lv_free(h);
}

static holder_t *new_holder(lv_obj_t *column, kind_t kind, bool compact)
{
    holder_t *h = column ? lv_zalloc(sizeof(*h)) : NULL;
    if (h == NULL)
        return NULL;
    h->holder = lv_obj_create(column);
    if (h->holder == NULL || lv_obj_add_event_cb(h->holder, holder_deleted, LV_EVENT_DELETE, NULL) == NULL) {
        if (h->holder != NULL)
            lv_obj_delete(h->holder);
        lv_free(h);
        return NULL;
    }
    lv_obj_set_user_data(h->holder, h);
    h->kind = kind;
    h->compact = compact;
    meshcore_ui_surface(h->holder);
    lv_obj_set_size(h->holder, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(h->holder, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(h->holder, compact ? 3 : 10, 0);
    return h;
}

static lv_obj_t *fail(holder_t *h, const char *what)
{
    LV_LOG_ERROR("Options: cannot build %s", what);
    if (h != NULL && h->holder != NULL)
        lv_obj_delete(h->holder); /* frees h */
    return NULL;
}

static void remember_sections(holder_t *h)
{
    uint32_t n = lv_obj_get_child_count(h->holder);
    for (uint32_t i = 0; i < n && i < sizeof(h->sections) / sizeof(h->sections[0]); ++i)
        h->sections[i] = lv_obj_get_child(h->holder, (int32_t)i);
}

static meshcore_prefs_t prefs_copy(void) { return *meshcore_device_prefs(); }

/* ---- Affichage et verrouillage -------------------------------------------------------- */

static void refresh_display(holder_t *h)
{
    const meshcore_prefs_t *p = meshcore_device_prefs();
    char t[96];
    meshcore_form_choose(h->theme, 2, p->theme);
    lv_obj_set_state(h->sound, LV_STATE_CHECKED, p->sound);
    lv_slider_set_value(h->volume, (int32_t)p->volume, LV_ANIM_OFF);
    lv_obj_set_state(h->volume, LV_STATE_DISABLED, !p->sound);
    snprintf(t, sizeof(t), "%u %%", p->volume);
    meshcore_form_set(h->volume_text, t);
    lv_obj_set_state(h->touch_sound, LV_STATE_CHECKED, p->touch_sound);
    lv_obj_set_state(h->touch_sound, LV_STATE_DISABLED, !p->sound);
    lv_obj_set_state(h->sound_test, LV_STATE_DISABLED, p->volume == 0);
    meshcore_form_choose(h->layout, 3, p->layout);
    meshcore_form_choose(h->language, 2, p->language);
    meshcore_form_set(h->language_note, p->language == MESHCORE_LANGUAGE_FR
                                            ? "Langue de l’interface. L’anglais complet arrive avec l’étape suivante."
                                            : "Interface language: the full English version comes with the next step.");
    lv_obj_set_state(h->clock_24h, LV_STATE_CHECKED, p->clock_24h);
    meshcore_form_set(h->zone, meshcore_prefs_timezone(p->timezone)->label);
    lv_obj_set_state(h->zone_less, LV_STATE_DISABLED, p->timezone == 0);
    lv_obj_set_state(h->zone_more, LV_STATE_DISABLED, p->timezone + 1 >= meshcore_prefs_timezone_count());
    lv_obj_set_state(h->time_auto, LV_STATE_CHECKED, p->time_auto);
    lv_obj_set_hidden(h->time_row, p->time_auto);
    snprintf(t, sizeof(t), "%02d:%02d", h->hour, h->minute);
    meshcore_form_set(h->time, t);
    lv_slider_set_value(h->backlight, (int32_t)p->backlight, LV_ANIM_OFF);
    snprintf(t, sizeof(t), "%u %%", p->backlight);
    meshcore_form_set(h->backlight_text, t);
    lv_obj_set_state(h->scale, LV_STATE_CHECKED, p->ui_scale == 125);
    meshcore_form_set(h->scale_note,
                      meshcore_device_ui_scale() == p->ui_scale
                          ? "Boutons, textes et carte un quart plus grands, au prix d’un peu de netteté. Tab5 "
                            "seulement ; s’applique au redémarrage."
                          : "Redémarre la Tab5 pour appliquer ce réglage.");
    meshcore_prefs_duration_text(p->sleep_s, t, sizeof(t));
    meshcore_form_set(h->sleep, t);
    meshcore_prefs_duration_text(p->lock_s, t, sizeof(t));
    meshcore_form_set(h->lock, t);
    lv_obj_set_state(h->sleep_less, LV_STATE_DISABLED, p->sleep_s == 0);
    lv_obj_set_state(h->sleep_more, LV_STATE_DISABLED, meshcore_prefs_sleep_step(p->sleep_s, 1) == p->sleep_s);
    lv_obj_set_state(h->lock_less, LV_STATE_DISABLED, p->lock_s == 0);
    lv_obj_set_state(h->lock_more, LV_STATE_DISABLED, meshcore_prefs_lock_step(p->lock_s, 1) == p->lock_s);
    lv_obj_set_state(h->saver, LV_STATE_CHECKED, p->screensaver);
    lv_obj_set_hidden(h->off_row, !p->screensaver);
    meshcore_prefs_duration_text(p->screen_off_s, t, sizeof(t));
    meshcore_form_set(h->off, t);
    lv_obj_set_state(h->off_less, LV_STATE_DISABLED, p->screen_off_s == 0);
    lv_obj_set_state(h->off_more, LV_STATE_DISABLED, meshcore_prefs_screen_off_step(p->screen_off_s, 1) == p->screen_off_s);
}

static void display_clicked(lv_event_t *e)
{
    holder_t *h = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_current_target(e);
    meshcore_prefs_t p = prefs_copy();
    for (unsigned int i = 0; i < 2; ++i) {
        if (t == h->theme[i])
            p.theme = (meshcore_theme_t)i;
        if (t == h->language[i])
            p.language = (meshcore_language_t)i;
    }
    for (unsigned int i = 0; i < 3; ++i)
        if (t == h->layout[i])
            p.layout = (meshcore_layout_t)i;
    if (t == h->zone_less && p.timezone > 0)
        --p.timezone;
    else if (t == h->zone_more)
        ++p.timezone;
    else if (t == h->sleep_less || t == h->sleep_more)
        p.sleep_s = meshcore_prefs_sleep_step(p.sleep_s, t == h->sleep_more ? 1 : -1);
    else if (t == h->lock_less || t == h->lock_more)
        p.lock_s = meshcore_prefs_lock_step(p.lock_s, t == h->lock_more ? 1 : -1);
    else if (t == h->off_less || t == h->off_more)
        p.screen_off_s = meshcore_prefs_screen_off_step(p.screen_off_s, t == h->off_more ? 1 : -1);
    else if (t == h->hour_less || t == h->hour_more)
        h->hour = (h->hour + (t == h->hour_more ? 1 : 23)) % 24;
    else if (t == h->minute_less || t == h->minute_more)
        h->minute = (h->minute + (t == h->minute_more ? 1 : 59)) % 60;
    else if (t == h->set_time)
        meshcore_device_set_time(h->hour, h->minute);
    meshcore_device_set_prefs(&p);
    refresh_display(h);
}

/* ESSAYER: the message chime at the chosen volume, even in Ne pas déranger. */
static void sound_test(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED)
        meshcore_device_play(MESHCORE_SOUND_MESSAGE, true);
}

static void display_changed(lv_event_t *e)
{
    holder_t *h = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_current_target(e);
    meshcore_prefs_t p = prefs_copy();
    bool on = lv_obj_has_state(t, LV_STATE_CHECKED);
    if (t == h->sound)
        p.sound = on;
    else if (t == h->touch_sound)
        p.touch_sound = on;
    else if (t == h->clock_24h)
        p.clock_24h = on;
    else if (t == h->time_auto)
        p.time_auto = on;
    else if (t == h->saver)
        p.screensaver = on;
    else if (t == h->scale)
        p.ui_scale = on ? 125U : 100U;
    else if (t == h->volume)
        p.volume = (unsigned int)lv_slider_get_value(t);
    else if (t == h->backlight)
        p.backlight = (unsigned int)lv_slider_get_value(t);
    meshcore_device_set_prefs(&p);
    refresh_display(h);
}

static bool stepper(holder_t *h, lv_obj_t *parent, const char *label, lv_obj_t **less, lv_obj_t **value, lv_obj_t **more)
{
    return meshcore_form_stepper(parent, label, h->compact, display_clicked, h, less, value, more);
}

lv_obj_t *meshcore_display_settings_create(lv_obj_t *column, bool compact)
{
    holder_t *h = new_holder(column, DISPLAY, compact);
    if (h == NULL)
        return NULL;
    bool c = compact;
    lv_obj_t *sec, *row;
    /* Thème */
    if ((sec = meshcore_form_section(h->holder, "Thème", c)) == NULL || (row = meshcore_form_row(sec, c)) == NULL ||
        (h->theme[0] = meshcore_form_button(row, "VIOLET", false, c, display_clicked, h)) == NULL ||
        (h->theme[1] = meshcore_form_button(row, "VISION NOCTURNE", false, c, display_clicked, h)) == NULL ||
        meshcore_form_text(sec, "Vision nocturne : un filtre rouge sur tout l’écran garde ta vision de nuit.", true,
                           0x81758E, true, c) == NULL)
        return fail(h, "Thème");
    /* Son */
    if ((sec = meshcore_form_section(h->holder, "Son", c)) == NULL ||
        (h->sound = meshcore_form_switch(sec, "Sons", c, display_changed, h)) == NULL || (row = meshcore_form_row(sec, c)) == NULL ||
        meshcore_form_text(row, "Volume", true, 0xE6DCF7, false, c) == NULL ||
        (h->volume = meshcore_form_slider(row, 0, 100, c, display_changed, h)) == NULL ||
        (h->volume_text = meshcore_form_text(row, "", true, 0xF0E8FF, false, c)) == NULL ||
        (h->touch_sound = meshcore_form_switch(sec, "Clic à chaque toucher", c, display_changed, h)) == NULL ||
        (h->sound_test = meshcore_form_button(sec, "ESSAYER", false, c, sound_test, h)) == NULL ||
        meshcore_form_text(sec, "Un carillon à chaque nouveau message ou nouveau contact, par le haut-parleur de la "
                                "Tab5. Muet en Ne pas déranger et dans la conversation ouverte ; le simulateur reste "
                                "muet.",
                           true, 0x81758E, true, c) == NULL)
        return fail(h, "Son");
    /* The click at each touch waits: one sound per notification for now. */
    lv_obj_set_hidden(lv_obj_get_parent(h->touch_sound), true);
    /* Clavier */
    if ((sec = meshcore_form_section(h->holder, "Clavier", c)) == NULL || (row = meshcore_form_row(sec, c)) == NULL)
        return fail(h, "Clavier");
    for (unsigned int i = 0; i < 3; ++i)
        if ((h->layout[i] = meshcore_form_button(row, meshcore_prefs_layout_name((meshcore_layout_t)i), false, c,
                                                 display_clicked, h)) == NULL)
            return fail(h, "Clavier");
    if (meshcore_form_text(sec, "Disposition du clavier CORE5 à l’écran et des claviers Bluetooth.", true, 0x81758E, true, c) == NULL)
        return fail(h, "Clavier");
    /* Langue */
    if ((sec = meshcore_form_section(h->holder, "Langue", c)) == NULL || (row = meshcore_form_row(sec, c)) == NULL ||
        (h->language[0] = meshcore_form_button(row, "FRANÇAIS", false, c, display_clicked, h)) == NULL ||
        (h->language[1] = meshcore_form_button(row, "ENGLISH", false, c, display_clicked, h)) == NULL ||
        (h->language_note = meshcore_form_text(sec, "", true, 0x81758E, true, c)) == NULL)
        return fail(h, "Langue");
    /* Horloge et heure */
    if ((sec = meshcore_form_section(h->holder, "Horloge et heure", c)) == NULL ||
        (h->clock_24h = meshcore_form_switch(sec, "Format 24 heures", c, display_changed, h)) == NULL ||
        !stepper(h, sec, "Fuseau", &h->zone_less, &h->zone, &h->zone_more) ||
        (h->time_auto = meshcore_form_switch(sec, "Heure automatique (Internet ou réseau maillé)", c, display_changed, h)) == NULL ||
        (h->time_row = meshcore_form_row(sec, c)) == NULL)
        return fail(h, "Horloge");
    lv_obj_set_style_text_font(h->zone, c ? meshcore_typography_micro() : meshcore_typography_mono(), 0);
    if (!stepper(h, h->time_row, "Heure", &h->hour_less, &h->time, &h->hour_more) ||
        (h->minute_less = meshcore_form_button(h->time_row, "− MIN", false, c, display_clicked, h)) == NULL ||
        (h->minute_more = meshcore_form_button(h->time_row, "+ MIN", false, c, display_clicked, h)) == NULL ||
        (h->set_time = meshcore_form_button(h->time_row, "RÉGLER", true, c, display_clicked, h)) == NULL)
        return fail(h, "Horloge");
    /* Affichage */
    if ((sec = meshcore_form_section(h->holder, "Affichage", c)) == NULL || (row = meshcore_form_row(sec, c)) == NULL ||
        meshcore_form_text(row, "Rétroéclairage", true, 0xE6DCF7, false, c) == NULL ||
        (h->backlight = meshcore_form_slider(row, 10, 100, c, display_changed, h)) == NULL ||
        (h->backlight_text = meshcore_form_text(row, "", true, 0xF0E8FF, false, c)) == NULL ||
        (h->scale = meshcore_form_switch(sec, "Interface agrandie (125 %)", c, display_changed, h)) == NULL ||
        (h->scale_note = meshcore_form_text(sec, "", true, 0x81758E, true, c)) == NULL)
        return fail(h, "Affichage");
    /* Veille et verrouillage */
    if ((sec = meshcore_form_section(h->holder, "Veille et verrouillage", c)) == NULL ||
        !stepper(h, sec, "Mise en veille après", &h->sleep_less, &h->sleep, &h->sleep_more) ||
        (h->saver = meshcore_form_switch(sec, "Écran de veille : heure et résumé", c, display_changed, h)) == NULL ||
        (h->off_row = lv_obj_create(sec)) == NULL)
        return fail(h, "Veille");
    meshcore_ui_surface(h->off_row);
    lv_obj_set_size(h->off_row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(h->off_row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_clickable(h->off_row, false);
    if (!stepper(h, h->off_row, "Puis écran éteint après", &h->off_less, &h->off, &h->off_more) ||
        !stepper(h, sec, "Verrouillage après", &h->lock_less, &h->lock, &h->lock_more) ||
        meshcore_form_text(sec, "Veille : l’heure, la date et un résumé à 10 % de luminosité, puis l’écran s’éteint "
                                "(sans écran de veille : éteint tout de suite). Le premier toucher rallume sans rien "
                                "déclencher. Verrouillage : touche deux fois l’écran pour le déverrouiller.",
                           true, 0x81758E, true, c) == NULL)
        return fail(h, "Veille");
    h->hour = 12;
    remember_sections(h);
    refresh_display(h);
    return h->holder;
}

/* ---- Bluetooth ------------------------------------------------------------------------ */

static void bt_clicked(lv_event_t *e);

static void bt_signature(const meshcore_bt_t *bt, char *out, size_t size)
{
    size_t n = (size_t)snprintf(out, size, "%d%d|", bt->enabled, bt->scanning);
    for (size_t i = 0; i < bt->found_count && n < size; ++i)
        n += (size_t)snprintf(out + n, size - n, "%s%d;", bt->found[i].address, bt->found[i].state);
    for (size_t i = 0; i < bt->paired_count && n < size; ++i)
        n += (size_t)snprintf(out + n, size - n, "P%s%d;", bt->paired[i].address, bt->paired[i].state);
}

static void refresh_bt(holder_t *h)
{
    meshcore_bt_t *bt = meshcore_device_bt();
    lv_obj_set_state(h->bt, LV_STATE_CHECKED, bt->enabled);
    lv_obj_set_state(h->bt_scan, LV_STATE_DISABLED, !bt->enabled || bt->scanning);
    meshcore_form_set_button(h->bt_scan, bt->scanning ? "RECHERCHE…" : "RECHERCHER");
    char status[160];
    if (!bt->enabled)
        snprintf(status, sizeof(status), "Bluetooth désactivé.");
    else
        snprintf(status, sizeof(status), "%s", bt->message[0] ? bt->message : "Bluetooth activé : lance une recherche.");
    meshcore_form_set(h->bt_status, status);
    char seen[sizeof(h->bt_seen)];
    bt_signature(bt, seen, sizeof(seen));
    if (strcmp(seen, h->bt_seen) == 0)
        return;
    snprintf(h->bt_seen, sizeof(h->bt_seen), "%s", seen);
    lv_obj_clean(h->bt_paired_box);
    lv_obj_clean(h->bt_found_box);
    memset(h->bt_paired, 0, sizeof(h->bt_paired));
    memset(h->bt_forget, 0, sizeof(h->bt_forget));
    memset(h->bt_found, 0, sizeof(h->bt_found));
    memset(h->bt_pair, 0, sizeof(h->bt_pair));
    h->bt_paired_rows = h->bt_found_rows = 0;
    char line[128];
    for (size_t i = 0; i < bt->paired_count; ++i) {
        lv_obj_t *r = meshcore_form_row(h->bt_paired_box, h->compact);
        const meshcore_bt_device_t *d = &bt->paired[i];
        snprintf(line, sizeof(line), "%s • %s • %s", d->name, meshcore_bt_kind_name(d->kind), meshcore_bt_state_name(d->state));
        h->bt_paired[i] = r ? meshcore_form_text(r, line, true, d->state == MESHCORE_BT_CONNECTED ? 0x7FE0B0 : 0xCBB8EA,
                                                 false, h->compact)
                            : NULL;
        h->bt_forget[i] = h->bt_paired[i] ? meshcore_form_button(r, "OUBLIER", false, h->compact, bt_clicked, h) : NULL;
        if (h->bt_forget[i] != NULL)
            h->bt_paired_rows = (unsigned int)i + 1U;
    }
    for (size_t i = 0; i < bt->found_count; ++i) {
        const meshcore_bt_device_t *d = &bt->found[i];
        lv_obj_t *r = meshcore_form_row(h->bt_found_box, h->compact);
        snprintf(line, sizeof(line), "%s • %s • %d dBm%s%s", d->name, meshcore_bt_kind_name(d->kind), d->rssi,
                 d->state != MESHCORE_BT_SEEN ? " • " : "", d->state != MESHCORE_BT_SEEN ? meshcore_bt_state_name(d->state) : "");
        h->bt_found[i] = r ? meshcore_form_text(r, line, true, d->kind == MESHCORE_BT_OTHER ? 0x81758E : 0xE6DCF7, false,
                                                h->compact)
                           : NULL;
        h->bt_pair[i] = h->bt_found[i] ? meshcore_form_button(r, "APPAIRER", true, h->compact, bt_clicked, h) : NULL;
        if (h->bt_pair[i] == NULL)
            continue;
        h->bt_found_rows = (unsigned int)i + 1U;
        lv_obj_set_state(h->bt_pair[i], LV_STATE_DISABLED,
                         d->kind == MESHCORE_BT_OTHER || d->state == MESHCORE_BT_CONNECTED || d->state == MESHCORE_BT_AWAY ||
                             d->state == MESHCORE_BT_PAIRING || bt->pairing[0] != '\0');
    }
    if (bt->found_count == 0 && bt->enabled)
        meshcore_form_text(h->bt_found_box, bt->scanning ? "Recherche en cours…" : "Aucun appareil trouvé pour l’instant.",
                           true, 0x81758E, true, h->compact);
    /* An empty list takes no room (and has no zero-height box in the layout). */
    show(h->bt_paired_box, lv_obj_get_child_count(h->bt_paired_box) > 0);
    show(h->bt_found_box, lv_obj_get_child_count(h->bt_found_box) > 0);
    show(h->bt_paired_head, lv_obj_get_child_count(h->bt_paired_box) > 0); /* no heading over nothing */
    show(h->bt_found_head, lv_obj_get_child_count(h->bt_found_box) > 0);
}

static void bt_clicked(lv_event_t *e)
{
    holder_t *h = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_current_target(e);
    meshcore_bt_t *bt = meshcore_device_bt();
    if (t == h->bt_scan)
        meshcore_bt_scan(bt, lv_tick_get());
    for (unsigned int i = 0; i < h->bt_found_rows; ++i)
        if (t == h->bt_pair[i])
            meshcore_bt_pair(bt, i, lv_tick_get());
    for (unsigned int i = 0; i < h->bt_paired_rows; ++i)
        if (t == h->bt_forget[i])
            meshcore_bt_forget(bt, i);
    refresh_bt(h);
}

static void bt_switched(lv_event_t *e)
{
    holder_t *h = lv_event_get_user_data(e);
    meshcore_prefs_t p = prefs_copy();
    p.bluetooth = lv_obj_has_state(h->bt, LV_STATE_CHECKED);
    meshcore_device_set_prefs(&p);
    refresh_bt(h);
}

static void update_holder(holder_t *h);

static void auto_update(holder_t *h);
static void refresh_update(holder_t *h);

static void tick(lv_timer_t *timer)
{
    holder_t *h = lv_timer_get_user_data(timer);
    if (h->kind == UPDATE) { /* the automatic check runs out of view too */
        auto_update(h);
        if (h->checking)
            refresh_update(h);
    }
    bool visible = false;
    for (unsigned int i = 0; i < sizeof(h->sections) / sizeof(h->sections[0]) && h->sections[i] != NULL; ++i)
        visible = visible || lv_obj_is_visible(h->sections[i]);
    if (visible && !h->was_visible) { /* coming into view: read the card again */
        h->card_known = false;
        h->info_at = 0;
    }
    h->was_visible = visible;
    if (!visible)
        return;
    if (h->kind == BLUETOOTH)
        refresh_bt(h);
    update_holder(h); /* the cached reads stay cached */
}

lv_obj_t *meshcore_bluetooth_settings_create(lv_obj_t *column, bool compact)
{
    holder_t *h = new_holder(column, BLUETOOTH, compact);
    if (h == NULL)
        return NULL;
    bool c = compact;
    lv_obj_t *sec = meshcore_form_section(h->holder, "Bluetooth", c), *row;
    if (sec == NULL || (h->bt = meshcore_form_switch(sec, "Bluetooth : clavier et souris", c, bt_switched, h)) == NULL ||
        (h->bt_status = meshcore_form_text(sec, "", true, 0xCBB8EA, true, c)) == NULL || (row = meshcore_form_row(sec, c)) == NULL ||
        (h->bt_scan = meshcore_form_button(row, "RECHERCHER", true, c, bt_clicked, h)) == NULL ||
        (h->bt_paired_head = meshcore_form_text(sec, "APPAIRÉS", true, 0x9D8CBD, false, c)) == NULL ||
        (h->bt_paired_box = meshcore_form_section(sec, NULL, c)) == NULL ||
        (h->bt_found_head = meshcore_form_text(sec, "À PROXIMITÉ", true, 0x9D8CBD, false, c)) == NULL ||
        (h->bt_found_box = meshcore_form_section(sec, NULL, c)) == NULL ||
        meshcore_form_text(sec, "Claviers et souris Bluetooth basse consommation (HID), par le module ESP32-C6. Le "
                                "clavier suit la disposition choisie dans Affichage. Simulateur : appareils fictifs.",
                           true, 0x81758E, true, c) == NULL ||
        (h->timer = lv_timer_create(tick, TICK_MS, h)) == NULL)
        return fail(h, "Bluetooth");
    lv_obj_set_style_border_width(h->bt_paired_box, 0, 0);
    lv_obj_set_style_border_width(h->bt_found_box, 0, 0);
    lv_obj_set_style_pad_all(h->bt_paired_box, 0, 0);
    lv_obj_set_style_pad_all(h->bt_found_box, 0, 0);
    remember_sections(h);
    refresh_bt(h);
    return h->holder;
}

/* ---- Outils, sauvegardes, journaux ---------------------------------------------------------- */

static bool card_dir(const char *sub, char *out, size_t size)
{
    const char *root = meshcore_device_storage();
    int n = snprintf(out, size, "%s/core5/%s", root, sub);
    return root[0] != '\0' && meshcore_storage_is_dir(root) && n > 0 && (size_t)n < size;
}

/* "Données de la microSD": what the card holds for this Tab5. */
static void refresh_card_secrets(holder_t *h)
{
    char line[320];
    meshcore_card_secrets_t c;
    bool on_card = meshcore_device_card_secrets(&c);
    lv_obj_set_state(h->card_recover, LV_STATE_DISABLED, !on_card);
    if (!meshcore_device_card_secrets_available()) {
        snprintf(line, sizeof(line), "Simulateur : rien de chiffré sur une microSD ici.");
    } else if (!on_card) {
        snprintf(line, sizeof(line), "Pas de microSD utilisable : clés et mots de passe gardés jusqu’au redémarrage.");
    } else {
        char keys[80], wifi[80];
        if (!c.keys_readable)
            snprintf(keys, sizeof(keys), "clés API illisibles (autre Tab5 ou fichier abîmé)");
        else if (c.keys == 0)
            snprintf(keys, sizeof(keys), "aucune clé API");
        else
            snprintf(keys, sizeof(keys), "%u clé%s API", c.keys, c.keys > 1 ? "s" : "");
        if (!c.wifi_known)
            snprintf(wifi, sizeof(wifi), "Wi-Fi pas encore démarré");
        else if (!c.wifi_readable)
            snprintf(wifi, sizeof(wifi), "mots de passe Wi-Fi illisibles (autre Tab5 ou fichier abîmé)");
        else
            snprintf(wifi, sizeof(wifi), "%u réseau%s Wi-Fi", c.wifi_networks, c.wifi_networks > 1 ? "x" : "");
        snprintf(line, sizeof(line), "Sur la microSD : %s, %s.%s%s", keys, wifi, h->card_note[0] ? " " : "", h->card_note);
    }
    meshcore_form_set(h->card_status, line);
}

static void refresh_tools(holder_t *h)
{
    if (h->info_at == 0 || lv_tick_elaps(h->info_at) >= 10000U) {
        h->info_at = lv_tick_get() | 1U;
        lv_mem_monitor_t mem;
        lv_mem_monitor(&mem);
        uint32_t up = lv_tick_get() / 1000U;
        char info[160];
        snprintf(info, sizeof(info), "CORE5 %s • LVGL %d.%d • mémoire libre %lu Kio • en marche depuis %lu h %02lu min",
                 MESHCORE_CORE5_VERSION, LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, (unsigned long)(mem.free_size / 1024U),
                 (unsigned long)(up / 3600U), (unsigned long)(up / 60U % 60U));
        meshcore_form_set(h->info, info);
    }
    bool resetting = meshcore_form_armed(h->reset_at, CONFIRM_MS);
    bool restoring = meshcore_form_armed(h->restore_at, CONFIRM_MS);
    if (!resetting)
        h->reset_at = 0;
    if (!restoring)
        h->restore_at = 0;
    meshcore_form_set_button(h->reset, resetting ? "CONFIRMER" : "RÉINITIALISER LES RÉGLAGES");
    meshcore_form_set_button(h->restore, restoring ? "CONFIRMER" : "RESTAURER");
    if (!h->card_known) {
        char dir[MESHCORE_STORAGE_PATH_SIZE + 32];
        char latest[MESHCORE_STORAGE_PATH_SIZE + 64];
        h->card = card_dir("backup", dir, sizeof(dir));
        h->backup_any = h->card && meshcore_backup_latest_path(dir, latest, sizeof(latest));
        h->card_known = true;
    }
    lv_obj_set_state(h->export_backup, LV_STATE_DISABLED, !h->card);
    lv_obj_set_state(h->logs, LV_STATE_DISABLED, !h->card);
    lv_obj_set_state(h->restore, LV_STATE_DISABLED, !h->card || !h->backup_any);
    refresh_card_secrets(h);
}

static void backup_now(holder_t *h)
{
    char dir[MESHCORE_STORAGE_PATH_SIZE + 32], path[MESHCORE_STORAGE_PATH_SIZE + 64], text[MESHCORE_BACKUP_MAX], line[200];
    meshcore_backup_t b;
    memset(&b, 0, sizeof(b));
    b.prefs = *meshcore_device_prefs();
    b.map = *meshcore_map_config();
    const meshcore_autoadd_t *a = h->model != NULL ? meshcore_model_autoadd(h->model) : NULL;
    if (a != NULL) {
        b.autoadd = *a;
        b.has_autoadd = true;
    }
    size_t n = meshcore_backup_compose(&b, text, sizeof(text));
    bool ok = n > 0 && card_dir("backup", dir, sizeof(dir)) && meshcore_storage_make_dirs(dir) &&
              meshcore_backup_next_path(dir, path, sizeof(path)) && meshcore_storage_write_atomic(path, text, n);
    if (ok)
        snprintf(line, sizeof(line), "Sauvegarde écrite : %s", strrchr(path, '/') + 1);
    else
        snprintf(line, sizeof(line), "Sauvegarde impossible : microSD absente, pleine ou protégée.");
    meshcore_form_set(h->backup_status, line);
    meshcore_logbook_add("options", ok ? "sauvegarde écrite sur la microSD" : "sauvegarde impossible");
}

static void restore_now(holder_t *h)
{
    char dir[MESHCORE_STORAGE_PATH_SIZE + 32], path[MESHCORE_STORAGE_PATH_SIZE + 64], line[200];
    static uint8_t text[MESHCORE_BACKUP_MAX + 1];
    size_t size = 0;
    meshcore_backup_t b;
    memset(&b, 0, sizeof(b));
    b.prefs = *meshcore_device_prefs();
    b.map = *meshcore_map_config();
    unsigned int sections = 0;
    bool ok = card_dir("backup", dir, sizeof(dir)) && meshcore_backup_latest_path(dir, path, sizeof(path)) &&
              meshcore_storage_read(path, text, sizeof(text) - 1, &size);
    if (ok) {
        text[size] = '\0';
        ok = meshcore_backup_parse((const char *)text, &b, &sections);
    }
    if (ok) {
        meshcore_device_set_prefs(&b.prefs);
        meshcore_map_set_config(&b.map);
        if (b.has_autoadd && h->model != NULL)
            meshcore_model_set_autoadd(h->model, &b.autoadd); /* sent to the radio */
        snprintf(line, sizeof(line), "Restaurée depuis %s (%u parties). Clés et mots de passe restent à saisir.",
                 strrchr(path, '/') + 1, sections);
    } else {
        snprintf(line, sizeof(line), "Restauration impossible : aucune sauvegarde CORE5 lisible sur la microSD.");
    }
    meshcore_form_set(h->backup_status, line);
    meshcore_logbook_add("options", ok ? "sauvegarde restaurée" : "restauration impossible");
}

static void logs_now(holder_t *h)
{
    char dir[MESHCORE_STORAGE_PATH_SIZE + 32], path[MESHCORE_STORAGE_PATH_SIZE + 64], header[1600], line[200];
    bool ok = card_dir("logs", dir, sizeof(dir)) && meshcore_storage_make_dirs(dir);
    unsigned int n = 1;
    for (; ok && n <= 999; ++n) {
        snprintf(path, sizeof(path), "%s/core5-journal-%03u.txt", dir, n);
        if (!meshcore_storage_is_file(path))
            break;
    }
    if (ok && n > 999)
        ok = false;
    if (ok) {
        char prefs[1024];
        meshcore_prefs_write(meshcore_device_prefs(), prefs, sizeof(prefs));
        const meshcore_radio_config_t *r = h->model != NULL ? meshcore_model_radio(h->model) : NULL;
        snprintf(header, sizeof(header),
                 "# Journal CORE5 %s (aucune clé, aucun mot de passe)\n# radio : %lu Hz, BW %lu Hz, SF%u, CR 4/%u\n%s",
                 MESHCORE_CORE5_VERSION, r ? (unsigned long)r->frequency_hz : 0UL, r ? (unsigned long)r->bandwidth_hz : 0UL,
                 r ? r->spreading_factor : 0U, r ? r->coding_rate : 0U, prefs);
        meshcore_logbook_add("options", "journal écrit sur la microSD");
        ok = meshcore_logbook_write(path, header);
    }
    if (ok)
        snprintf(line, sizeof(line), "Journal écrit : %s (%u lignes).", strrchr(path, '/') + 1,
                 (unsigned int)meshcore_logbook_count());
    else
        snprintf(line, sizeof(line), "Journal impossible : microSD absente, pleine ou protégée.");
    meshcore_form_set(h->logs_status, line);
}

static void tools_clicked(lv_event_t *e)
{
    holder_t *h = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_current_target(e);
    if (t == h->reset) {
        if (!meshcore_form_armed(h->reset_at, CONFIRM_MS)) { /* first touch, or too late */
            h->reset_at = meshcore_form_arm();
        } else {
            h->reset_at = 0;
            meshcore_prefs_t p;
            meshcore_prefs_defaults(&p);
            meshcore_device_set_prefs(&p);
            meshcore_form_set(h->backup_status, "Réglages d’affichage et du système remis par défaut.");
        }
    } else if (t == h->restore) {
        if (!meshcore_form_armed(h->restore_at, CONFIRM_MS)) {
            h->restore_at = meshcore_form_arm();
        } else {
            h->restore_at = 0;
            restore_now(h);
        }
    } else if (t == h->export_backup) {
        backup_now(h);
    } else if (t == h->logs) {
        logs_now(h);
    } else if (t == h->card_recover) {
        meshcore_card_secrets_t c;
        snprintf(h->card_note, sizeof(h->card_note), "%s",
                 meshcore_device_card_recover(&c) ? "Relu à l’instant." : "Relecture impossible.");
    }
    h->card_known = false; /* an export may have added a backup, a card may have gone */
    refresh_tools(h);
}

lv_obj_t *meshcore_tools_settings_create(lv_obj_t *column, bool compact)
{
    holder_t *h = new_holder(column, TOOLS, compact);
    if (h == NULL)
        return NULL;
    bool c = compact;
    lv_obj_t *sec, *row;
    if ((sec = meshcore_form_section(h->holder, "Outils", c)) == NULL ||
        (h->info = meshcore_form_text(sec, "", true, 0xCBB8EA, true, c)) == NULL || (row = meshcore_form_row(sec, c)) == NULL ||
        (h->reset = meshcore_form_button(row, "RÉINITIALISER LES RÉGLAGES", false, c, tools_clicked, h)) == NULL)
        return fail(h, "Outils");
    if ((sec = meshcore_form_section(h->holder, "Sauvegardes", c)) == NULL ||
        meshcore_form_text(sec, "Réglages de CORE5, de la carte et de l’ajout automatique, dans core5/backup sur la "
                                "microSD. Jamais de clé API, de mot de passe Wi-Fi ni de clé de canal.",
                           true, 0x81758E, true, c) == NULL ||
        (row = meshcore_form_row(sec, c)) == NULL ||
        (h->export_backup = meshcore_form_button(row, "EXPORTER", true, c, tools_clicked, h)) == NULL ||
        (h->restore = meshcore_form_button(row, "RESTAURER", false, c, tools_clicked, h)) == NULL ||
        (h->backup_status = meshcore_form_text(sec, "", true, 0xCBB8EA, true, c)) == NULL)
        return fail(h, "Sauvegardes");
    if ((sec = meshcore_form_section(h->holder, "Données de la microSD", c)) == NULL ||
        meshcore_form_text(sec, "Clés API de la carte et mots de passe Wi-Fi, chiffrés pour cette Tab5 dans core5 sur "
                                "la microSD : relus à chaque démarrage, après une mise à jour aussi. RÉCUPÉRER les "
                                "relit maintenant (carte insérée après le démarrage, par exemple).",
                           true, 0x81758E, true, c) == NULL ||
        (row = meshcore_form_row(sec, c)) == NULL ||
        (h->card_recover = meshcore_form_button(row, "RÉCUPÉRER", true, c, tools_clicked, h)) == NULL ||
        (h->card_status = meshcore_form_text(sec, "", true, 0xCBB8EA, true, c)) == NULL)
        return fail(h, "Données de la microSD");
    if ((sec = meshcore_form_section(h->holder, "Journaux", c)) == NULL ||
        meshcore_form_text(sec, "Les derniers événements (carte, réseau, réglages) dans core5/logs sur la microSD, pour "
                                "un signalement de bug. Clés et mots de passe effacés de chaque ligne.",
                           true, 0x81758E, true, c) == NULL ||
        (row = meshcore_form_row(sec, c)) == NULL ||
        (h->logs = meshcore_form_button(row, "GÉNÉRER LES JOURNAUX", true, c, tools_clicked, h)) == NULL ||
        (h->logs_status = meshcore_form_text(sec, "", true, 0xCBB8EA, true, c)) == NULL ||
        (h->timer = lv_timer_create(tick, 1000, h)) == NULL)
        return fail(h, "Journaux");
    remember_sections(h);
    refresh_tools(h);
    return h->holder;
}

void meshcore_tools_settings_bind_model(lv_obj_t *tools, meshcore_model_t *model)
{
    holder_t *h = state(tools);
    if (h != NULL && h->kind == TOOLS)
        h->model = model;
}

/* ---- Mise à jour ---------------------------------------------------------------------------- */

void meshcore_update_settings_set_transport(const meshcore_http_transport_t *t)
{
    if (updates_ready || t == NULL)
        return;
    updates_ready = meshcore_update_check_init(&updates, t, MESHCORE_CORE5_REPOSITORY, MESHCORE_CORE5_VERSION);
}

void meshcore_update_settings_shutdown(void)
{
    if (updates_ready)
        meshcore_update_check_deinit(&updates);
    updates_ready = false;
}

/* "2026-12-11" → "11/12/2026". */
static void french_date(const char *iso, char *out, size_t size)
{
    if (strlen(iso) == 10)
        snprintf(out, size, "%.2s/%.2s/%.4s", iso + 8, iso + 5, iso);
    else
        snprintf(out, size, "%s", "?");
}

static void result_text(const meshcore_update_result_t *r, char *line, size_t size)
{
    char date[16], when[24] = "", beta[160] = "";
    french_date(r->newest.date, date, sizeof(date));
    if (r->newest.date[0])
        snprintf(when, sizeof(when), ", le %s", date);
    if (r->betas_hidden) {
        french_date(r->newest_beta.date, date, sizeof(date));
        snprintf(beta, sizeof(beta), " Une bêta plus récente existe (%s) : active « Proposer aussi les versions bêta ».",
                 r->newest_beta.tag);
    }
    switch (r->state) {
    case MESHCORE_UPDATE_NEWER:
        snprintf(line, size, "Nouvelle version disponible : %s%s%s. Elle s’installe encore par USB : paquet de flash "
                             "sur github.com/" MESHCORE_CORE5_REPOSITORY "/releases.%s",
                 r->newest.tag, r->newest.prerelease ? " (bêta)" : "", when, beta);
        break;
    case MESHCORE_UPDATE_UP_TO_DATE:
        snprintf(line, size, "CORE5 %s est à jour : c’est la dernière version publiée%s.%s", MESHCORE_CORE5_VERSION, when,
                 beta);
        break;
    case MESHCORE_UPDATE_AHEAD:
        snprintf(line, size, "CORE5 %s est plus récente que la dernière version publiée (%s%s).%s",
                 MESHCORE_CORE5_VERSION, r->newest.tag, when, beta);
        break;
    case MESHCORE_UPDATE_NOTHING:
        snprintf(line, size, "Aucune version publiée sur GitHub (" MESHCORE_CORE5_REPOSITORY ") pour l’instant.%s", beta);
        break;
    case MESHCORE_UPDATE_NOT_FOUND:
        snprintf(line, size, "%s", "Dépôt " MESHCORE_CORE5_REPOSITORY " introuvable sur GitHub : il est peut-être privé.");
        break;
    case MESHCORE_UPDATE_LIMITED:
        snprintf(line, size, "%s", "GitHub limite les vérifications (60 par heure) : réessaie plus tard.");
        break;
    default:
        snprintf(line, size, "%s", "Vérification impossible (réseau ou serveur GitHub) : réessaie plus tard.");
        break;
    }
}

void meshcore_update_settings_set_notice(void (*notice)(void *context, const char *version, bool beta), void *context)
{
    auto_notice = notice;
    auto_notice_context = context;
}

void meshcore_update_settings_clear_notice(void *context)
{
    if (auto_notice_context == context) {
        auto_notice = NULL;
        auto_notice_context = NULL;
    }
}

void meshcore_update_settings_auto_reset(void)
{
    auto_ran = false;
    auto_last_ms = 0;
    auto_told[0] = '\0';
}

/* Automatic check: MESHCORE_UPDATE_AUTO_FIRST_MS after the start, then every
 * MESHCORE_UPDATE_AUTO_EVERY_MS; when it could not answer, again after
 * MESHCORE_UPDATE_AUTO_RETRY_MS. Only with Internet and Hors ligne off. */
static void auto_update(holder_t *h)
{
    const meshcore_prefs_t *p = meshcore_device_prefs();
    if (h->checking || !p->update_check || !updates_ready || !meshcore_map_network() ||
        meshcore_map_config()->offline_only)
        return;
    uint32_t now = lv_tick_get();
    bool due = auto_ran ? lv_tick_diff(now, auto_last_ms) >= MESHCORE_UPDATE_AUTO_EVERY_MS
                        : now >= MESHCORE_UPDATE_AUTO_FIRST_MS;
    if (!due || !meshcore_update_check_start(&updates, p->update_beta))
        return;
    auto_ran = true;
    auto_last_ms = now;
    h->checking = h->auto_run = true;
    meshcore_notice("mise à jour", "vérification automatique lancée");
}

static void refresh_update(holder_t *h)
{
    const meshcore_prefs_t *p = meshcore_device_prefs();
    lv_obj_set_state(h->auto_check, LV_STATE_CHECKED, p->update_check);
    lv_obj_set_state(h->beta, LV_STATE_CHECKED, p->update_beta);
    if (h->checking) {
        meshcore_update_result_t r = meshcore_update_check_result(&updates);
        if (r.state != MESHCORE_UPDATE_CHECKING) {
            h->checking = false;
            if (h->auto_run) {
                h->auto_run = false;
                if (r.state == MESHCORE_UPDATE_FAILED || r.state == MESHCORE_UPDATE_LIMITED) /* again sooner */
                    auto_last_ms = lv_tick_get() - (MESHCORE_UPDATE_AUTO_EVERY_MS - MESHCORE_UPDATE_AUTO_RETRY_MS);
                else if (r.state == MESHCORE_UPDATE_NEWER && strcmp(auto_told, r.newest.tag) != 0) {
                    snprintf(auto_told, sizeof(auto_told), "%s", r.newest.tag); /* once per version */
                    if (auto_notice != NULL)
                        auto_notice(auto_notice_context, r.newest.tag, r.newest.prerelease);
                }
            }
            char line[320], clock[48] = "";
            time_t now = time(NULL);
            struct tm local;
            if (now > 1600000000 && localtime_r(&now, &local) != NULL)
                snprintf(clock, sizeof(clock), " (vérifié à %02d:%02d)", local.tm_hour, local.tm_min);
            result_text(&r, line, sizeof(line) - sizeof(clock));
            meshcore_notice("mise à jour", "réponse de GitHub : HTTP %d, %s", r.http_status, line);
            strncat(line, clock, sizeof(line) - strlen(line) - 1);
            meshcore_form_set(h->update_status, line);
        }
    }
    lv_obj_set_state(h->check, LV_STATE_DISABLED, h->checking);
    meshcore_form_set_button(h->check, h->checking ? "RECHERCHE…" : "RECHERCHER");
}

static void update_clicked(lv_event_t *e)
{
    holder_t *h = lv_event_get_user_data(e);
    if (h->checking)
        return;
    /* Why not, said precisely (0.8.3: "Pas d'accès Internet" while the
     * Wi-Fi worked: Hors ligne was on, or the check had not answered yet). */
    const char *why = NULL;
    const meshcore_wifi_t *wifi = meshcore_connectivity_wifi();
    const meshcore_wifi_status_t *ws = wifi != NULL ? meshcore_wifi_status(wifi) : NULL;
    if (!updates_ready)
        why = "Pas de connexion réseau sur cet appareil.";
    else if (meshcore_map_config()->offline_only)
        why = "Mode Hors ligne actif (réglages rapides des Options) : aucune requête Internet. Désactive-le pour "
              "vérifier.";
    else if (!meshcore_map_network())
        why = ws == NULL || ws->link != MESHCORE_WIFI_LINK_CONNECTED
                  ? "Wi-Fi non connecté : vérification impossible pour l’instant."
              : ws->internet == MESHCORE_INTERNET_NONE
                  ? "Wi-Fi connecté, mais Internet ne répond pas (dernier test) : réessaie dans un instant."
                  : "Accès Internet en cours de vérification : réessaie dans quelques secondes.";
    meshcore_notice("mise à jour", "RECHERCHER : %s (Internet %s, Hors ligne %s, Wi-Fi %s)", why ? "refusé" : "lancé",
                   meshcore_map_network() ? "oui" : "non", meshcore_map_config()->offline_only ? "oui" : "non",
                   ws == NULL ? "absent" : ws->link == MESHCORE_WIFI_LINK_CONNECTED ? "connecté" : "non connecté");
    if (why != NULL) {
        meshcore_form_set(h->update_status, why);
        return;
    }
    if (!meshcore_update_check_start(&updates, meshcore_device_prefs()->update_beta)) {
        meshcore_form_set(h->update_status, "Une vérification est déjà en cours, réessaie dans un instant.");
        return;
    }
    h->checking = true;
    meshcore_form_set(h->update_status, "Recherche d’une nouvelle version sur GitHub…");
    refresh_update(h);
}

static void update_switched(lv_event_t *e)
{
    holder_t *h = lv_event_get_user_data(e);
    meshcore_prefs_t p = prefs_copy();
    p.update_check = lv_obj_has_state(h->auto_check, LV_STATE_CHECKED);
    p.update_beta = lv_obj_has_state(h->beta, LV_STATE_CHECKED);
    meshcore_device_set_prefs(&p);
    refresh_update(h);
}

lv_obj_t *meshcore_update_settings_create(lv_obj_t *column, bool compact)
{
    holder_t *h = new_holder(column, UPDATE, compact);
    if (h == NULL)
        return NULL;
    bool c = compact;
    char version[96];
    snprintf(version, sizeof(version), "Version installée : CORE5 %s", MESHCORE_CORE5_VERSION);
    lv_obj_t *sec = meshcore_form_section(h->holder, "Mise à jour", c), *row;
    if (sec == NULL || meshcore_form_text(sec, version, false, 0xF0E8FF, true, c) == NULL ||
        (h->update_status = meshcore_form_text(sec, "Dernière vérification : jamais.", true, 0xCBB8EA, true, c)) == NULL ||
        (row = meshcore_form_row(sec, c)) == NULL ||
        (h->check = meshcore_form_button(row, "RECHERCHER", true, c, update_clicked, h)) == NULL ||
        (h->auto_check = meshcore_form_switch(sec, "Rechercher les mises à jour automatiquement", c, update_switched, h)) == NULL ||
        (h->beta = meshcore_form_switch(sec, "Proposer aussi les versions bêta", c, update_switched, h)) == NULL ||
        meshcore_form_text(sec, "RECHERCHER compare cette version aux « Releases » publiées sur GitHub ("
                                MESHCORE_CORE5_REPOSITORY "). En automatique : une minute après le démarrage, puis une "
                                "fois par jour, un bandeau quand une nouvelle version paraît. Rien n’est téléchargé : "
                                "la mise à jour se fait encore par USB, avec le paquet de flash.",
                           true, 0x81758E, true, c) == NULL ||
        (h->timer = lv_timer_create(tick, 150, h)) == NULL)
        return fail(h, "Mise à jour");
    remember_sections(h);
    refresh_update(h);
    return h->holder;
}

/* ---- Common ------------------------------------------------------------------------------ */

/* Asked from outside (a card inserted, a test): read everything again. */
void meshcore_device_settings_update(lv_obj_t *holder)
{
    holder_t *h = state(holder);
    if (h == NULL)
        return;
    h->card_known = false;
    h->info_at = 0;
    update_holder(h);
}

static void update_holder(holder_t *h)
{
    switch (h->kind) {
    case DISPLAY:
        refresh_display(h);
        break;
    case BLUETOOTH:
        refresh_bt(h);
        break;
    case TOOLS:
        refresh_tools(h);
        break;
    case UPDATE:
        refresh_update(h);
        break;
    }
}

bool meshcore_device_settings_snapshot(lv_obj_t *holder, meshcore_device_settings_snapshot_t *out)
{
    holder_t *h = state(holder);
    if (h == NULL || out == NULL)
        return false;
    switch (h->kind) {
    case DISPLAY:
        memcpy(out->theme, h->theme, sizeof(out->theme));
        out->sound = h->sound;
        out->volume = h->volume;
        out->touch_sound = h->touch_sound;
        out->sound_test = h->sound_test;
        memcpy(out->layout, h->layout, sizeof(out->layout));
        memcpy(out->language, h->language, sizeof(out->language));
        out->clock_24h = h->clock_24h;
        out->zone_less = h->zone_less;
        out->zone_more = h->zone_more;
        out->time_auto = h->time_auto;
        out->hour_less = h->hour_less;
        out->hour_more = h->hour_more;
        out->minute_less = h->minute_less;
        out->minute_more = h->minute_more;
        out->set_time = h->set_time;
        out->backlight = h->backlight;
        out->sleep_less = h->sleep_less;
        out->sleep_more = h->sleep_more;
        out->lock_less = h->lock_less;
        out->lock_more = h->lock_more;
        out->saver = h->saver;
        out->scale = h->scale;
        snprintf(out->scale_note, sizeof(out->scale_note), "%s", lv_label_get_text(h->scale_note));
        out->off_less = h->off_less;
        out->off_more = h->off_more;
        snprintf(out->off, sizeof(out->off), "%s", lv_label_get_text(h->off));
        snprintf(out->zone, sizeof(out->zone), "%s", lv_label_get_text(h->zone));
        snprintf(out->time, sizeof(out->time), "%s", lv_label_get_text(h->time));
        snprintf(out->backlight_text, sizeof(out->backlight_text), "%s", lv_label_get_text(h->backlight_text));
        snprintf(out->sleep, sizeof(out->sleep), "%s", lv_label_get_text(h->sleep));
        snprintf(out->lock, sizeof(out->lock), "%s", lv_label_get_text(h->lock));
        break;
    case BLUETOOTH:
        out->bt = h->bt;
        out->bt_scan = h->bt_scan;
        memcpy(out->bt_found, h->bt_found, sizeof(out->bt_found));
        memcpy(out->bt_pair, h->bt_pair, sizeof(out->bt_pair));
        memcpy(out->bt_paired, h->bt_paired, sizeof(out->bt_paired));
        memcpy(out->bt_forget, h->bt_forget, sizeof(out->bt_forget));
        out->bt_found_rows = h->bt_found_rows;
        out->bt_paired_rows = h->bt_paired_rows;
        snprintf(out->bt_status, sizeof(out->bt_status), "%s", lv_label_get_text(h->bt_status));
        break;
    case TOOLS:
        out->reset = h->reset;
        out->export_backup = h->export_backup;
        out->restore = h->restore;
        out->logs = h->logs;
        out->card_recover = h->card_recover;
        snprintf(out->card_status, sizeof(out->card_status), "%s", lv_label_get_text(h->card_status));
        snprintf(out->info, sizeof(out->info), "%s", lv_label_get_text(h->info));
        snprintf(out->backup_status, sizeof(out->backup_status), "%s", lv_label_get_text(h->backup_status));
        snprintf(out->logs_status, sizeof(out->logs_status), "%s", lv_label_get_text(h->logs_status));
        break;
    case UPDATE:
        out->check = h->check;
        out->auto_check = h->auto_check;
        out->beta = h->beta;
        snprintf(out->update_status, sizeof(out->update_status), "%s", lv_label_get_text(h->update_status));
        break;
    }
    return true;
}
