#define _POSIX_C_SOURCE 200809L
#include "meshcore_device.h"
#include "app/meshcore_logbook.h"
#include "app/meshcore_seen.h"
#include "app/meshcore_storage.h"
#include "meshcore_keyboard.h"
#include "meshcore_screensaver.h"
#include "meshcore_statusbar.h"
#include "meshcore_typography.h"
#include "meshcore_ui_common.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define TICK_MS 250U
#define DOUBLE_TOUCH_MS 450U
#define SAVER_PERCENT 10U /* backlight of the screensaver */

static struct {
    meshcore_prefs_t prefs;
    bool ready;
    char root[MESHCORE_STORAGE_PATH_SIZE];
    lv_display_t *display;
    lv_obj_t *night, *veil, *sleep, *lock, *lock_time, *lock_date, *saver;
    lv_timer_t *timer;
    bool asleep, locked;
    bool dark;          /* asleep, screen off (no screensaver, or its time is up) */
    uint32_t asleep_at; /* lv_tick of going to sleep */
    bool (*saver_source)(meshcore_screensaver_info_t *, void *);
    void *saver_context;
    uint32_t last_touch;
    void (*backlight)(unsigned int);
    void (*time)(bool, const char *, int, int);
    bool (*secrets)(meshcore_card_secrets_t *);
    bool (*recover)(meshcore_card_secrets_t *);
    meshcore_bt_t bt;
    bool bt_ready;
} dev;

static void ensure(void)
{
    if (!dev.ready) {
        meshcore_prefs_defaults(&dev.prefs);
        dev.ready = true;
    }
}

meshcore_bt_t *meshcore_device_bt(void)
{
    if (!dev.bt_ready) {
        meshcore_bt_init(&dev.bt, true);
        dev.bt_ready = true;
    }
    return &dev.bt;
}

static bool prefs_path(char *out, size_t size)
{
    int n = snprintf(out, size, "%s/core5/config/prefs.txt", dev.root);
    return dev.root[0] != '\0' && n > 0 && (size_t)n < size;
}

static void save(void)
{
    char path[MESHCORE_STORAGE_PATH_SIZE + 32], dir[MESHCORE_STORAGE_PATH_SIZE + 32], text[1024];
    if (!prefs_path(path, sizeof(path)) || !meshcore_storage_is_dir(dev.root))
        return;
    snprintf(dir, sizeof(dir), "%s/core5/config", dev.root);
    size_t n = meshcore_prefs_write(&dev.prefs, text, sizeof(text));
    if (n == 0 || !meshcore_storage_make_dirs(dir) || !meshcore_storage_write_atomic(path, text, n))
        LV_LOG_WARN("Options: settings not written to the microSD");
}

/* What the settings do on screen. */
static void apply(void)
{
    meshcore_keyboard_set_letters(dev.prefs.layout);
    meshcore_statusbar_set_24h(dev.prefs.clock_24h);
    if (dev.night != NULL)
        lv_obj_set_hidden(dev.night, dev.prefs.theme != MESHCORE_THEME_NIGHT);
    unsigned int level = !dev.asleep ? dev.prefs.backlight
                         : dev.dark  ? 0U
                                     : (dev.prefs.backlight < SAVER_PERCENT ? dev.prefs.backlight : SAVER_PERCENT);
    if (dev.backlight != NULL)
        dev.backlight(level);
    if (dev.veil != NULL) {
        /* No hardware: a black veil, 0 at 100 %, 200 at 10 %. */
        unsigned int opa = dev.backlight != NULL ? 0U : (100U - dev.prefs.backlight) * 200U / 90U;
        lv_obj_set_style_bg_opa(dev.veil, (lv_opa_t)opa, 0);
        lv_obj_set_hidden(dev.veil, opa == 0);
    }
    meshcore_bt_t *bt = meshcore_device_bt();
    meshcore_bt_set_enabled(bt, dev.prefs.bluetooth, lv_tick_get());
    if (dev.time != NULL && dev.prefs.time_auto)
        dev.time(true, meshcore_prefs_timezone(dev.prefs.timezone)->posix, -1, -1);
}

const meshcore_prefs_t *meshcore_device_prefs(void)
{
    ensure();
    return &dev.prefs;
}

void meshcore_device_set_prefs(const meshcore_prefs_t *prefs)
{
    if (prefs == NULL)
        return;
    ensure();
    meshcore_prefs_t before = dev.prefs;
    dev.prefs = *prefs;
    meshcore_prefs_sanitize(&dev.prefs);
    if (memcmp(&before, &dev.prefs, sizeof(before)) == 0)
        return;
    apply();
    save();
    char line[96];
    snprintf(line, sizeof(line), "réglages : thème %s, rétroéclairage %u %%, clavier %s",
             meshcore_prefs_theme_name(dev.prefs.theme), dev.prefs.backlight, meshcore_prefs_layout_name(dev.prefs.layout));
    meshcore_logbook_add("options", line);
}

void meshcore_device_set_storage(const char *root)
{
    ensure();
    snprintf(dev.root, sizeof(dev.root), "%s", root != NULL ? root : "");
    meshcore_seen_set_storage(dev.root); /* nodes already announced (0.8.2) */
    char path[MESHCORE_STORAGE_PATH_SIZE + 32];
    static uint8_t text[2048];
    size_t size = 0;
    if (prefs_path(path, sizeof(path)) && meshcore_storage_read(path, text, sizeof(text) - 1, &size)) {
        text[size] = '\0';
        meshcore_prefs_read(&dev.prefs, (const char *)text);
    }
    apply();
}

const char *meshcore_device_storage(void) { return dev.root; }

void meshcore_device_set_backlight_hook(void (*hook)(unsigned int percent))
{
    dev.backlight = hook;
    apply();
}

void meshcore_device_set_time_hook(void (*hook)(bool, const char *, int, int)) { dev.time = hook; }

static unsigned int ui_scale = 100U;

void meshcore_device_set_ui_scale(unsigned int percent) { ui_scale = percent; }
unsigned int meshcore_device_ui_scale(void) { return ui_scale; }

static bool (*sound_hook)(meshcore_sound_t, unsigned int);
static unsigned int sounds;

void meshcore_device_set_sound_hook(bool (*hook)(meshcore_sound_t, unsigned int)) { sound_hook = hook; }

bool meshcore_device_play(meshcore_sound_t sound, bool force)
{
    if (!force && (!dev.prefs.sound || dev.prefs.dnd))
        return false;
    if (dev.prefs.volume == 0 || sound >= MESHCORE_SOUND_COUNT)
        return false;
    ++sounds;
    return sound_hook != NULL && sound_hook(sound, dev.prefs.volume);
}

unsigned int meshcore_device_sounds(void) { return sounds; }

void meshcore_device_set_card_secrets_hooks(bool (*describe)(meshcore_card_secrets_t *),
                                            bool (*recover)(meshcore_card_secrets_t *))
{
    dev.secrets = describe;
    dev.recover = recover;
}

bool meshcore_device_card_secrets_available(void) { return dev.secrets != NULL && dev.recover != NULL; }

bool meshcore_device_card_secrets(meshcore_card_secrets_t *out)
{
    if (out == NULL)
        return false;
    memset(out, 0, sizeof(*out));
    return dev.secrets != NULL && dev.secrets(out);
}

bool meshcore_device_card_recover(meshcore_card_secrets_t *out)
{
    if (out == NULL)
        return false;
    memset(out, 0, sizeof(*out));
    bool ok = dev.recover != NULL && dev.recover(out);
    meshcore_logbook_add("options", ok ? "clés et mots de passe relus sur la microSD" : "relecture de la microSD impossible");
    return ok;
}

void meshcore_device_set_time(int hour, int minute)
{
    if (dev.time != NULL && hour >= 0 && hour < 24 && minute >= 0 && minute < 60)
        dev.time(false, meshcore_prefs_timezone(meshcore_device_prefs()->timezone)->posix, hour, minute);
}

/* ---- Overlays ------------------------------------------------------------------------- */

static bool detaching;

/* The display (and its system layer) going away: forget everything. */
static void overlay_deleted(lv_event_t *e)
{
    if (detaching)
        return;
    lv_obj_t *o = lv_event_get_current_target(e);
    if (o == dev.veil || o == dev.night || o == dev.lock || o == dev.sleep) {
        if (dev.timer != NULL)
            lv_timer_delete(dev.timer);
        dev.timer = NULL;
        dev.veil = dev.night = dev.lock = dev.sleep = dev.lock_time = dev.lock_date = dev.saver = NULL;
        dev.display = NULL;
        dev.asleep = dev.locked = dev.dark = false;
    }
}

static lv_obj_t *overlay(lv_obj_t *layer, uint32_t colour, bool clickable)
{
    lv_obj_t *o = lv_obj_create(layer);
    if (o == NULL)
        return NULL;
    if (lv_obj_add_event_cb(o, overlay_deleted, LV_EVENT_DELETE, NULL) == NULL) {
        lv_obj_delete(o);
        return NULL;
    }
    meshcore_ui_surface(o);
    lv_obj_set_size(o, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(o, lv_color_hex(colour), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_clickable(o, clickable);
    lv_obj_set_hidden(o, true);
    return o;
}

static void refresh_lock_time(void)
{
    if (dev.lock_time == NULL)
        return;
    time_t now = time(NULL);
    struct tm local;
    char hm[16] = "--:--", date[48] = "";
    if (localtime_r(&now, &local) != NULL) {
        if (dev.prefs.clock_24h)
            strftime(hm, sizeof(hm), "%H:%M", &local);
        else
            snprintf(hm, sizeof(hm), "%d:%02d %s", local.tm_hour % 12 == 0 ? 12 : local.tm_hour % 12, local.tm_min,
                     local.tm_hour < 12 ? "AM" : "PM");
        static const char *const days[] = {"DIMANCHE", "LUNDI", "MARDI", "MERCREDI", "JEUDI", "VENDREDI", "SAMEDI"};
        snprintf(date, sizeof(date), "%s %02d/%02d/%04d", days[local.tm_wday % 7], local.tm_mday, local.tm_mon + 1,
                 local.tm_year + 1900);
    }
    if (strcmp(lv_label_get_text(dev.lock_time), hm) != 0)
        lv_label_set_text(dev.lock_time, hm);
    if (strcmp(lv_label_get_text(dev.lock_date), date) != 0)
        lv_label_set_text(dev.lock_date, date);
}

static void refresh_saver(void)
{
    if (dev.saver == NULL || lv_obj_is_hidden(dev.saver))
        return;
    meshcore_screensaver_info_t info;
    memset(&info, 0, sizeof(info));
    bool known = dev.saver_source != NULL && dev.saver_source(&info, dev.saver_context);
    meshcore_screensaver_refresh(dev.saver, known ? &info : NULL, dev.prefs.clock_24h, time(NULL));
}

/* Asleep, the screen off: the screensaver hidden, backlight 0. */
static void set_dark(bool dark)
{
    if (dev.dark == dark)
        return;
    dev.dark = dark;
    if (dev.saver != NULL)
        lv_obj_set_hidden(dev.saver, dark || !dev.asleep);
    apply();
    if (dark && dev.asleep)
        meshcore_logbook_add("options", "écran éteint");
}

/* Over everything, the night filter over it (dark-adapted eyes stay so). */
static void sleep_to_front(void)
{
    lv_obj_move_foreground(dev.sleep);
    if (dev.night != NULL)
        lv_obj_move_foreground(dev.night);
}

static void set_asleep(bool asleep)
{
    if (dev.asleep == asleep)
        return;
    dev.asleep = asleep;
    dev.dark = asleep && !dev.prefs.screensaver;
    dev.asleep_at = lv_tick_get();
    if (dev.saver != NULL)
        lv_obj_set_hidden(dev.saver, !asleep || dev.dark);
    if (dev.sleep != NULL) {
        lv_obj_set_hidden(dev.sleep, !asleep);
        if (asleep)
            sleep_to_front();
    }
    refresh_saver();
    apply();
    meshcore_logbook_add("options", !asleep ? "écran réveillé" : dev.dark ? "écran en veille (éteint)"
                                                                          : "écran en veille (horloge)");
}

static void set_locked(bool locked)
{
    if (dev.locked == locked)
        return;
    dev.locked = locked;
    if (dev.lock != NULL) {
        refresh_lock_time();
        lv_obj_set_hidden(dev.lock, !locked);
        if (locked) { /* over the screen, under the veil and the night filter */
            lv_obj_move_foreground(dev.lock);
            lv_obj_move_foreground(dev.veil);
            lv_obj_move_foreground(dev.night);
            if (dev.sleep != NULL && dev.asleep)
                sleep_to_front();
        }
    }
}

void meshcore_device_sleep_now(void) { set_asleep(true); }
void meshcore_device_lock_now(void) { set_locked(true); }

static void sleep_pressed(lv_event_t *e)
{
    (void)e;
    set_asleep(false); /* the touch only wakes */
    if (dev.display != NULL)
        lv_display_trigger_activity(dev.display);
}

static void lock_clicked(lv_event_t *e)
{
    (void)e;
    uint32_t now = lv_tick_get();
    if (dev.last_touch != 0 && lv_tick_diff(now, dev.last_touch) <= DOUBLE_TOUCH_MS) {
        dev.last_touch = 0;
        set_locked(false);
    } else {
        dev.last_touch = now;
    }
}

static void tick(lv_timer_t *timer)
{
    (void)timer;
    if (dev.display == NULL)
        return;
    uint32_t idle = lv_display_get_inactive_time(dev.display);
    if (dev.prefs.lock_s != 0 && !dev.locked && idle >= dev.prefs.lock_s * 1000U)
        set_locked(true);
    if (dev.prefs.sleep_s != 0 && !dev.asleep && idle >= dev.prefs.sleep_s * 1000U)
        set_asleep(true);
    if (dev.asleep && !dev.dark) {
        if (!dev.prefs.screensaver ||
            (dev.prefs.screen_off_s != 0 && lv_tick_elaps(dev.asleep_at) >= dev.prefs.screen_off_s * 1000U))
            set_dark(true);
        else
            refresh_saver();
    }
    if (dev.locked)
        refresh_lock_time();
    meshcore_bt_advance(meshcore_device_bt(), lv_tick_get());
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, int32_t letter)
{
    lv_obj_t *l = lv_label_create(parent);
    if (l == NULL)
        return NULL;
    lv_label_set_text(l, "");
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
    lv_obj_set_style_text_letter_space(l, letter, 0);
    return l;
}

bool meshcore_device_attach(lv_display_t *display)
{
    ensure();
    if (display == NULL)
        return false;
    if (dev.display == display && dev.timer != NULL)
        return true;
    meshcore_device_detach();
    lv_obj_t *layer = lv_display_get_layer_sys(display);
    if (layer == NULL)
        return false;
    dev.display = display;
    dev.veil = overlay(layer, 0x000000, false);
    dev.night = dev.veil ? overlay(layer, 0xFF3C3C, false) : NULL;
    dev.lock = dev.night ? overlay(layer, 0x07060C, true) : NULL;
    dev.sleep = dev.lock ? overlay(layer, 0x000000, true) : NULL;
    bool compact = lv_display_get_horizontal_resolution(display) < 640;
    lv_obj_t *word = dev.lock ? label(dev.lock, meshcore_typography_controls(), 0xC4A1FF, 4) : NULL;
    dev.lock_time = word ? label(dev.lock, meshcore_typography_value(false), 0xF0E8FF, 2) : NULL;
    dev.lock_date = dev.lock_time ? label(dev.lock, compact ? meshcore_typography_micro() : meshcore_typography_mono(),
                                          0xCBB8EA, 2)
                                  : NULL;
    lv_obj_t *hint = dev.lock_date ? label(dev.lock, compact ? meshcore_typography_micro() : meshcore_typography_mono(),
                                           0x8A7FA3, 1)
                                   : NULL;
    dev.saver = hint ? meshcore_screensaver_create(dev.sleep, compact) : NULL;
    dev.timer = dev.saver ? lv_timer_create(tick, TICK_MS, NULL) : NULL;
    if (dev.timer == NULL || lv_obj_add_event_cb(dev.sleep, sleep_pressed, LV_EVENT_PRESSED, NULL) == NULL ||
        lv_obj_add_event_cb(dev.lock, lock_clicked, LV_EVENT_CLICKED, NULL) == NULL) {
        LV_LOG_ERROR("Options: cannot build the display overlays");
        meshcore_device_detach();
        return false;
    }
    /* The night filter multiplies every pixel by a red: dark stays dark,
     * violet turns to deep red. */
    lv_obj_set_style_blend_mode(dev.night, LV_BLEND_MODE_MULTIPLY, 0);
    lv_label_set_text(word, "CORE5 • VERROUILLÉ");
    lv_label_set_text(hint, "Touche deux fois pour déverrouiller");
    lv_obj_align(word, LV_ALIGN_CENTER, 0, compact ? -70 : -110);
    lv_obj_align(dev.lock_time, LV_ALIGN_CENTER, 0, compact ? -30 : -45);
    lv_obj_align(dev.lock_date, LV_ALIGN_CENTER, 0, compact ? 10 : 20);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, compact ? -30 : -60);
    lv_obj_set_style_border_width(dev.lock, 0, 0);
    lv_obj_set_hidden(dev.saver, true);
    apply();
    return true;
}

void meshcore_device_detach(void)
{
    detaching = true;
    if (dev.timer != NULL)
        lv_timer_delete(dev.timer);
    lv_obj_t *objs[] = {dev.veil, dev.night, dev.lock, dev.sleep};
    for (size_t i = 0; i < 4; ++i)
        if (objs[i] != NULL)
            lv_obj_delete(objs[i]);
    dev.timer = NULL;
    dev.veil = dev.night = dev.lock = dev.sleep = dev.lock_time = dev.lock_date = dev.saver = NULL;
    dev.display = NULL;
    dev.asleep = dev.locked = dev.dark = false;
    detaching = false;
}

bool meshcore_device_snapshot(meshcore_device_snapshot_t *out)
{
    if (out == NULL)
        return false;
    memset(out, 0, sizeof(*out));
    out->night = dev.night != NULL && !lv_obj_is_hidden(dev.night);
    out->veil = dev.veil != NULL && !lv_obj_is_hidden(dev.veil) ? lv_obj_get_style_bg_opa(dev.veil, 0) : 0;
    out->asleep = dev.asleep;
    out->locked = dev.locked;
    out->sleep = dev.sleep;
    out->lock = dev.lock;
    out->dark = dev.asleep && dev.dark;
    out->saver = dev.saver != NULL && !lv_obj_is_hidden(dev.saver) && dev.asleep ? dev.saver : NULL;
    return true;
}

void meshcore_device_set_saver_source(bool (*source)(meshcore_screensaver_info_t *out, void *context), void *context)
{
    dev.saver_source = source;
    dev.saver_context = context;
}

void meshcore_device_clear_saver_source(void *context)
{
    if (dev.saver_context == context) {
        dev.saver_source = NULL;
        dev.saver_context = NULL;
    }
}
