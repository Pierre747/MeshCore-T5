#define _GNU_SOURCE /* memmem */
/* Options, the screens of phase 1a: Affichage et verrouillage (theme, night
 * filter, backlight veil and hook, keyboard letters, 12/24 h, time zone,
 * manual time, sleep and lock), Système (MeshCore radio editor, auto-add,
 * purge, Bluetooth keyboard and mouse, tools: backup, restore, logs, reset)
 * and Mise à jour (simulated check). At 1280×720 and 320×480. */
#include "ui_test_helpers.h"
#include "app/meshcore_radio_presets.h"
#include "app/meshcore_logbook.h"
#include "app/meshcore_sim.h"
#include "app/meshcore_storage.h"
#include "app/meshcore_version.h"
#include "ui/meshcore_device.h"
#include "ui/meshcore_device_settings.h"
#include "ui/meshcore_gps_link.h"
#include "ui/meshcore_map.h"
#include "ui/meshcore_map_settings.h"
#include "app/meshcore_gps.h"
#include "ui/meshcore_keyboard.h"
#include "ui/meshcore_mesh_settings.h"
#include "ui/meshcore_navigation.h"
#include "ui/meshcore_notify.h"
#include "ui/meshcore_overlay.h"
#include "ui/meshcore_settings.h"
#include "ui/meshcore_statusbar.h"
#include <math.h>
#include <stdint.h>
#include <unistd.h>

static uint32_t now = 1000;
static uint32_t clock_now(void) { return now; }
static meshcore_model_t model;
static meshcore_sim_t sim;
static lv_obj_t *nav, *settings;
static char card[64];
static const char *const SECRET = "6dc7fb95a3b246cfa0f3bcef5ce9ed9a";

static void run(uint32_t elapsed)
{
    for (uint32_t done = 0; done < elapsed;) {
        uint32_t step = elapsed - done < 50U ? elapsed - done : 50U;
        meshcore_sim_advance(&sim, step);
        now += step;
        done += step;
        lv_timer_handler();
    }
}

static void click(lv_obj_t *obj)
{
    CHECK(obj != NULL && !lv_obj_has_state(obj, LV_STATE_DISABLED));
    lv_obj_send_event(obj, LV_EVENT_CLICKED, NULL);
}

static void flip(lv_obj_t *sw)
{
    CHECK(sw != NULL && !lv_obj_has_state(sw, LV_STATE_DISABLED));
    if (lv_obj_has_state(sw, LV_STATE_CHECKED))
        lv_obj_remove_state(sw, LV_STATE_CHECKED);
    else
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
}

static void slide(lv_obj_t *slider, int32_t value)
{
    lv_slider_set_value(slider, value, LV_ANIM_OFF);
    lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, NULL);
}

/* Shown on screen: no hidden ancestor. */
static bool shown(lv_obj_t *obj)
{
    for (; obj != NULL; obj = lv_obj_get_parent(obj))
        if (lv_obj_is_hidden(obj))
            return false;
    return true;
}

static bool file_has(const char *path, const char *needle)
{
    static uint8_t text[65536];
    size_t size = 0;
    if (!meshcore_storage_read(path, text, sizeof(text), &size))
        return false;
    return memmem(text, size, needle, strlen(needle)) != NULL;
}

static lv_obj_t *part(meshcore_settings_part_t p)
{
    lv_obj_t *holder = meshcore_settings_part(settings, p);
    CHECK(holder != NULL);
    return holder;
}

/* Brings a holder in view (its timer only refreshes what is visible). */
static void into_view(lv_obj_t *obj)
{
    lv_obj_scroll_to_view_recursive(obj, LV_ANIM_OFF);
    lv_obj_update_layout(nav);
}

/* Index of a key in the keyboard map, -1 when absent. */
static int key_index(lv_obj_t *keyboard, const char *key)
{
    const char *const *map = lv_keyboard_get_map_array(keyboard);
    for (int i = 0; map[i] != NULL && map[i][0] != '\0'; ++i)
        if (strcmp(map[i], key) == 0)
            return i;
    return -1;
}

static void keyboard_cb(lv_obj_t *kb, meshcore_keyboard_action_t a, void *u)
{
    (void)kb;
    (void)a;
    (void)u;
}

static void check_letters(meshcore_layout_t layout, bool compact)
{
    CHECK(meshcore_keyboard_letters() == layout);
    lv_obj_t *kb = meshcore_keyboard_create(lv_display_get_screen_active(lv_display_get_default()), compact, keyboard_cb, NULL);
    CHECK(kb != NULL);
    int a = key_index(kb, "a"), q = key_index(kb, "q"), y = key_index(kb, "y"), z = key_index(kb, "z");
    CHECK(a >= 0 && q >= 0 && y >= 0 && z >= 0);
    if (layout == MESHCORE_LAYOUT_AZERTY)
        CHECK(a < z && z < q);
    else if (layout == MESHCORE_LAYOUT_QWERTY)
        CHECK(q < y && y < a && a < z);
    else
        CHECK(q < z && z < a && a < y);
    lv_obj_delete(kb);
}

/* 0.6.5: a key press redraws the key, not the whole keyboard (0.6.4 redrew
 * 1280x320 on every press and release: 150 ms a frame on the Tab5). */
static int64_t invalidated;
static lv_indev_state_t pointer_state;
static lv_point_t pointer_at;
static void count_invalidated(lv_event_t *e)
{
    const lv_area_t *a = lv_event_get_param(e);
    if (a != NULL)
        invalidated += lv_area_get_size(a);
}
static void pointer_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->state = pointer_state;
    data->point = pointer_at;
}
static void flush_nothing(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}
static void test_keyboard_redraw(void)
{
    static uint16_t band[1280 * 36];
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, band, NULL, sizeof(band), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_nothing);
    lv_indev_t *pointer = lv_indev_create();
    CHECK(pointer);
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer, pointer_read);
    lv_indev_set_display(pointer, display);
    lv_timer_pause(lv_indev_get_read_timer(pointer));
    lv_obj_t *kb = meshcore_keyboard_create(lv_display_get_screen_active(display), false, keyboard_cb, NULL);
    CHECK(kb);
    meshcore_keyboard_show(kb, true);
    lv_obj_update_layout(kb);
    lv_refr_now(display);
    lv_display_add_event_cb(display, count_invalidated, LV_EVENT_INVALIDATE_AREA, NULL);
    lv_area_t c;
    lv_obj_get_coords(kb, &c);
    int64_t whole = lv_area_get_size(&c);
    CHECK(whole > 200000);
    pointer_at = (lv_point_t){c.x1 + 60, c.y1 + 40};
    for (int i = 0; i < 3; ++i) {
        invalidated = 0;
        pointer_state = LV_INDEV_STATE_PRESSED;
        lv_indev_read(pointer);
        CHECK(lv_obj_has_state(kb, LV_STATE_PRESSED));
        CHECK(lv_buttonmatrix_get_selected_button(kb) != LV_BUTTONMATRIX_BUTTON_NONE);
        lv_refr_now(display);
        CHECK(invalidated > 0 && invalidated < whole / 10);
        invalidated = 0;
        pointer_state = LV_INDEV_STATE_RELEASED;
        lv_indev_read(pointer);
        lv_refr_now(display);
        CHECK(invalidated > 0 && invalidated < whole / 10);
    }
    lv_indev_delete(pointer);
    lv_obj_delete(kb);
    lv_display_delete(display);
}

/* 0.6.6: every printable ASCII character can be typed (API keys,
 * passwords), on every letter layout, through letters, "?123" and "#+=". */
static bool on_page(lv_obj_t *kb, const char *key) { return key_index(kb, key) >= 0; }
static void press(lv_obj_t *kb, const char *key)
{
    const char *const *map = lv_keyboard_get_map_array(kb);
    uint32_t id = 0;
    for (size_t i = 0; map[i][0] != '\0'; ++i) {
        if (strcmp(map[i], "\n") == 0)
            continue;
        if (strcmp(map[i], key) == 0) {
            lv_buttonmatrix_set_selected_button(kb, id);
            lv_obj_send_event(kb, LV_EVENT_VALUE_CHANGED, NULL);
            return;
        }
        ++id;
    }
    CHECK(!"key not on this page");
}
static void to_letters(lv_obj_t *kb)
{
    if (on_page(kb, "abc")) /* on "?123" or "#+=" */
        press(kb, "abc");
}
/* Goes to the page that has c (letters, "?123", "#+=") and types it. */
static void type_char(lv_obj_t *kb, char c)
{
    char key[2] = {c, '\0'};
    if (c >= 'A' && c <= 'Z') {
        to_letters(kb);
        press(kb, LV_SYMBOL_UP); /* one capital */
    } else if (!on_page(kb, key)) {
        to_letters(kb);
        if (!on_page(kb, key)) {
            press(kb, "?123");
            if (!on_page(kb, key))
                press(kb, "#+=");
        }
    }
    press(kb, key);
}
static void test_keyboard_ascii(void)
{
    const meshcore_layout_t layouts[] = {MESHCORE_LAYOUT_AZERTY, MESHCORE_LAYOUT_QWERTY, MESHCORE_LAYOUT_QWERTZ};
    meshcore_layout_t before = meshcore_keyboard_letters();
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    for (size_t l = 0; l < sizeof(layouts) / sizeof(layouts[0]); ++l) {
        meshcore_keyboard_set_letters(layouts[l]);
        lv_obj_t *screen = lv_display_get_screen_active(lv_display_get_default());
        lv_obj_t *ta = lv_textarea_create(screen);
        lv_obj_t *kb = meshcore_keyboard_create(screen, false, keyboard_cb, NULL);
        CHECK(ta && kb);
        lv_textarea_set_one_line(ta, true);
        lv_textarea_set_max_length(ta, 0);
        meshcore_keyboard_set_target(kb, ta);
        char all[128];
        size_t n = 0;
        for (char c = '!'; c <= '~'; ++c)
            all[n++] = c;
        all[n] = '\0';
        for (size_t i = 0; i < n; ++i)
            type_char(kb, all[i]);
        CHECK(strcmp(lv_textarea_get_text(ta), all) == 0);
        /* "#+=" and back: "?123" returns, "abc" goes to the letters. */
        to_letters(kb);
        press(kb, "?123");
        press(kb, "#+=");
        CHECK(on_page(kb, "_") && on_page(kb, "[") && on_page(kb, "?123") && !on_page(kb, "1"));
        press(kb, "?123");
        CHECK(on_page(kb, "1") && on_page(kb, "#+="));
        press(kb, "#+=");
        press(kb, "abc");
        CHECK(on_page(kb, "a") && on_page(kb, "?123"));
        /* 0.6.7: shift twice quickly locks the capitals until shift again;
         * twice slowly is one capital, then none. */
        lv_textarea_set_text(ta, "");
        to_letters(kb);
        press(kb, LV_SYMBOL_UP);
        press(kb, LV_SYMBOL_UP); /* same instant: locked */
        press(kb, "A");
        press(kb, "B");
        press(kb, LV_SYMBOL_UP); /* unlocked */
        press(kb, "c");
        press(kb, LV_SYMBOL_UP);
        now += 1000;
        press(kb, LV_SYMBOL_UP); /* too slow: back to lower case */
        press(kb, "d");
        press(kb, LV_SYMBOL_UP);
        press(kb, LV_SYMBOL_UP);
        press(kb, "?123"); /* leaving the letters unlocks */
        press(kb, "abc");
        press(kb, "e");
        CHECK(strcmp(lv_textarea_get_text(ta), "ABcde") == 0);
        lv_obj_delete(kb);
        lv_obj_delete(ta);
    }
    lv_display_delete(display);
    meshcore_keyboard_set_letters(before);
}

static unsigned int backlight_seen = 1000;
static void backlight_hook(unsigned int percent) { backlight_seen = percent; }
static struct {
    bool automatic;
    int hour, minute, calls;
    char zone[64];
} time_seen;
static void time_hook(bool automatic, const char *zone, int hour, int minute)
{
    time_seen.automatic = automatic;
    time_seen.hour = hour;
    time_seen.minute = minute;
    snprintf(time_seen.zone, sizeof(time_seen.zone), "%s", zone != NULL ? zone : "");
    ++time_seen.calls;
}

/* ---- Affichage et verrouillage ---------------------------------------------------------- */

/* The screensaver shows the time, the date, and the model's summary. */
static void check_saver(lv_obj_t *saver)
{
    meshcore_screensaver_snapshot_t s;
    CHECK(meshcore_screensaver_snapshot(saver, &s));
    CHECK(strlen(s.time) == 5 && s.time[2] == ':' && s.date[0] != '\0');
    CHECK(strcmp(s.hint, "TOUCHE L’ÉCRAN POUR RÉVEILLER") == 0);
    char t[64];
    meshcore_screensaver_unread_text((int)meshcore_model_unread(&model), t, sizeof(t));
    CHECK(strcmp(s.unread, t) == 0 && s.unread_lit == (meshcore_model_unread(&model) > 0));
    uint32_t now;
    CHECK(meshcore_model_now(&model, &now));
    meshcore_screensaver_heard_text((int)meshcore_model_heard_within(&model, 3600000U, now), t, sizeof(t));
    CHECK(strcmp(s.heard, t) == 0);
    CHECK(strncmp(s.radio, "Radio prête • ", strlen("Radio prête • ")) == 0 && strstr(s.radio, " MHz") != NULL);
    CHECK(s.drift_x >= -12 && s.drift_x <= 12 && s.drift_y >= -12 && s.drift_y <= 12);
}

static void test_display(bool compact)
{
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_SCREEN));
    lv_obj_t *holder = part(MESHCORE_SETTINGS_DISPLAY);
    meshcore_device_settings_snapshot_t d;
    meshcore_device_snapshot_t dev;
    CHECK(meshcore_device_settings_snapshot(holder, &d));
    const meshcore_prefs_t *p = meshcore_device_prefs();

    /* Theme: the red night filter over everything. */
    CHECK(lv_obj_has_state(d.theme[0], LV_STATE_CHECKED) && !lv_obj_has_state(d.theme[1], LV_STATE_CHECKED));
    click(d.theme[1]);
    CHECK(p->theme == MESHCORE_THEME_NIGHT && meshcore_device_snapshot(&dev) && dev.night);
    CHECK(lv_obj_has_state(d.theme[1], LV_STATE_CHECKED) && !lv_obj_has_state(d.theme[0], LV_STATE_CHECKED));
    click(d.theme[0]);
    CHECK(p->theme == MESHCORE_THEME_VIOLET && meshcore_device_snapshot(&dev) && !dev.night);

    /* Backlight: without hardware, a black veil (none at 100 %). */
    slide(d.backlight, 10);
    CHECK(p->backlight == 10 && meshcore_device_settings_snapshot(holder, &d) && strcmp(d.backlight_text, "10 %") == 0);
    CHECK(meshcore_device_snapshot(&dev) && dev.veil == 200);
    slide(d.backlight, 55);
    CHECK(meshcore_device_snapshot(&dev) && dev.veil == 100);
    slide(d.backlight, 100);
    CHECK(meshcore_device_snapshot(&dev) && dev.veil == 0);
    /* With the hardware hook: no veil, the level goes to the hook; asleep: 0. */
    meshcore_device_set_backlight_hook(backlight_hook);
    slide(d.backlight, 40);
    CHECK(backlight_seen == 40 && meshcore_device_snapshot(&dev) && dev.veil == 0);
    /* Asleep: the screensaver at 10 %, then after screen_off_s the screen off. */
    meshcore_device_sleep_now();
    CHECK(backlight_seen == 10 && meshcore_device_snapshot(&dev) && dev.asleep && !dev.dark && shown(dev.sleep));
    CHECK(dev.saver != NULL && shown(dev.saver) && lv_obj_get_parent(dev.saver) == dev.sleep);
    check_saver(dev.saver);
    CHECK(!lv_obj_is_clickable(dev.saver)); /* the touch goes to the sleep screen */
    lv_obj_send_event(dev.sleep, LV_EVENT_PRESSED, NULL); /* the touch only wakes */
    CHECK(backlight_seen == 40 && meshcore_device_snapshot(&dev) && !dev.asleep && !shown(dev.sleep) && dev.saver == NULL);
    {
        meshcore_prefs_t q = *meshcore_device_prefs();
        q.screen_off_s = 60;
        meshcore_device_set_prefs(&q);
        meshcore_device_sleep_now();
        run(59000);
        CHECK(backlight_seen == 10 && meshcore_device_snapshot(&dev) && dev.asleep && !dev.dark && dev.saver != NULL);
        run(1500);
        CHECK(backlight_seen == 0 && meshcore_device_snapshot(&dev) && dev.asleep && dev.dark && dev.saver == NULL &&
              shown(dev.sleep));
        lv_obj_send_event(dev.sleep, LV_EVENT_PRESSED, NULL);
        CHECK(backlight_seen == 40 && meshcore_device_snapshot(&dev) && !dev.asleep && !dev.dark);
        /* Without the screensaver: off at once, as before 0.8.2. */
        q.screensaver = false;
        meshcore_device_set_prefs(&q);
        meshcore_device_sleep_now();
        CHECK(backlight_seen == 0 && meshcore_device_snapshot(&dev) && dev.asleep && dev.dark && dev.saver == NULL);
        lv_obj_send_event(dev.sleep, LV_EVENT_PRESSED, NULL);
        CHECK(backlight_seen == 40 && meshcore_device_snapshot(&dev) && !dev.asleep);
        q.screensaver = true;
        q.screen_off_s = 600;
        meshcore_device_set_prefs(&q);
    }
    meshcore_device_set_backlight_hook(NULL);
    slide(d.backlight, 100);

    /* Keyboard letters, for every keyboard created from now on. */
    check_letters(MESHCORE_LAYOUT_AZERTY, compact);
    click(d.layout[1]);
    CHECK(p->layout == MESHCORE_LAYOUT_QWERTY);
    check_letters(MESHCORE_LAYOUT_QWERTY, compact);
    click(d.layout[2]);
    check_letters(MESHCORE_LAYOUT_QWERTZ, compact);
    click(d.layout[0]);
    check_letters(MESHCORE_LAYOUT_AZERTY, compact);

    /* Language: chosen and kept (the English texts come with phase 1b). */
    click(d.language[1]);
    CHECK(p->language == MESHCORE_LANGUAGE_EN && lv_obj_has_state(d.language[1], LV_STATE_CHECKED));
    click(d.language[0]);
    CHECK(p->language == MESHCORE_LANGUAGE_FR);

    /* 12 / 24 hours in the status bar. */
    meshcore_device_status_t st;
    memset(&st, 0, sizeof(st));
    st.has_clock = true;
    st.hour = 21;
    st.minute = 27;
    char clock[MESHCORE_STATUSBAR_CLOCK_SIZE];
    meshcore_statusbar_clock_text(&st, clock);
    CHECK(strcmp(clock, "21:27") == 0);
    flip(d.clock_24h);
    CHECK(!p->clock_24h);
    meshcore_statusbar_clock_text(&st, clock);
    CHECK(strcmp(clock, "9:27 PM") == 0);
    st.hour = 0;
    meshcore_statusbar_clock_text(&st, clock);
    CHECK(strcmp(clock, "12:27 AM") == 0);
    flip(d.clock_24h);
    meshcore_statusbar_clock_text(&st, clock);
    CHECK(p->clock_24h && strcmp(clock, "00:27") == 0);

    /* Time zone, automatic time, a time set by hand: on Date et heure. */
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_CLOCK));
    meshcore_device_set_time_hook(time_hook);
    unsigned int zone = p->timezone;
    char before[64];
    snprintf(before, sizeof(before), "%s", d.zone);
    click(d.zone_more);
    CHECK(p->timezone == zone + 1 && meshcore_device_settings_snapshot(holder, &d) && strcmp(d.zone, before) != 0);
    CHECK(time_seen.automatic && strcmp(time_seen.zone, meshcore_prefs_timezone(p->timezone)->posix) == 0);
    click(d.zone_less);
    CHECK(p->timezone == zone && meshcore_device_settings_snapshot(holder, &d) && strcmp(d.zone, before) == 0);
    CHECK(p->time_auto && !shown(d.hour_more));
    flip(d.time_auto);
    CHECK(!p->time_auto && shown(d.hour_more) && shown(d.set_time));
    click(d.hour_more);
    click(d.minute_less);
    CHECK(meshcore_device_settings_snapshot(holder, &d) && strcmp(d.time, "13:59") == 0);
    int calls = time_seen.calls;
    click(d.set_time);
    CHECK(time_seen.calls == calls + 1 && !time_seen.automatic && time_seen.hour == 13 && time_seen.minute == 59);
    flip(d.time_auto);
    CHECK(p->time_auto && !shown(d.hour_more) && time_seen.automatic);
    meshcore_device_set_time_hook(NULL);

    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_SCREEN));
    /* Sleep after 30 s, lock after 1 min of no touch. */
    CHECK(p->sleep_s == 0 && p->lock_s == 0 && lv_obj_has_state(d.sleep_less, LV_STATE_DISABLED));
    click(d.sleep_more);
    click(d.lock_more);
    CHECK(p->sleep_s == 30 && p->lock_s == 60);
    CHECK(meshcore_device_settings_snapshot(holder, &d) && strcmp(d.sleep, "30 s") == 0 && strcmp(d.lock, "1 min") == 0);
    lv_display_trigger_activity(NULL);
    run(20000);
    CHECK(meshcore_device_snapshot(&dev) && !dev.asleep && !dev.locked);
    run(11000);
    CHECK(meshcore_device_snapshot(&dev) && dev.asleep && !dev.locked);
    run(30500);
    CHECK(meshcore_device_snapshot(&dev) && dev.asleep && dev.locked);
    lv_obj_send_event(dev.sleep, LV_EVENT_PRESSED, NULL);
    CHECK(meshcore_device_snapshot(&dev) && !dev.asleep && dev.locked && shown(dev.lock));
    CHECK(find_text(dev.lock, "CORE5 • VERROUILLÉ") != NULL);
    /* One touch does not unlock; two within the moment do. */
    lv_obj_send_event(dev.lock, LV_EVENT_CLICKED, NULL);
    run(600);
    lv_obj_send_event(dev.lock, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_device_snapshot(&dev) && dev.locked);
    run(200);
    lv_obj_send_event(dev.lock, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_device_snapshot(&dev) && !dev.locked && !shown(dev.lock));
    click(d.sleep_less);
    click(d.lock_less);
    CHECK(p->sleep_s == 0 && p->lock_s == 0);
    lv_display_trigger_activity(NULL);
    run(90000); /* off: never asleep, never locked */
    CHECK(meshcore_device_snapshot(&dev) && !dev.asleep && !dev.locked);
    /* Screensaver switch and "Puis écran éteint après". */
    CHECK(meshcore_device_settings_snapshot(holder, &d) && strcmp(d.off, "10 min") == 0 && shown(d.off_more));
    CHECK(lv_obj_has_state(d.saver, LV_STATE_CHECKED));
    click(d.off_more);
    CHECK(p->screen_off_s == 1800 && meshcore_device_settings_snapshot(holder, &d) && strcmp(d.off, "30 min") == 0);
    click(d.off_less);
    click(d.off_less);
    CHECK(p->screen_off_s == 300);
    flip(d.saver);
    CHECK(!p->screensaver && !shown(d.off_more));
    flip(d.saver);
    CHECK(p->screensaver && shown(d.off_more));

    /* Saved on the card, read back. */
    char path[256];
    snprintf(path, sizeof(path), "%s/core5/config/prefs.txt", card);
    click(d.theme[1]);
    CHECK(file_has(path, "theme=night"));
    meshcore_device_set_storage(card);
    CHECK(p->theme == MESHCORE_THEME_NIGHT);
    click(d.theme[0]);
    CHECK(file_has(path, "theme=violet"));
}

/* ---- Système: radio and contacts ---------------------------------------------------------- */

static void test_mesh(void)
{
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_RADIO));
    lv_obj_t *mesh = part(MESHCORE_SETTINGS_MESH);
    meshcore_mesh_settings_snapshot_t m;
    meshcore_settings_update(settings);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && strstr(m.radio, " MHz • ") != NULL && !m.editor_open);
    const meshcore_radio_config_t *r = meshcore_model_radio(&model);
    CHECK(r != NULL);
    meshcore_radio_config_t was = *r;

    /* MODIFIER: MeshCore's presets, the one in use marked; ANNULER: nothing sent. */
    click(m.edit);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && m.editor_open && meshcore_overlay_count() == 1);
    CHECK(m.preset_count == meshcore_radio_preset_count() && m.preset_count >= 20);
    for (size_t i = 0; i < m.preset_count; ++i)
        CHECK(m.presets[i] != NULL && lv_obj_is_clickable(m.presets[i]));
    CHECK(m.choice == meshcore_radio_preset_find(&was));
    CHECK(m.choice < 0 || lv_obj_has_state(m.presets[m.choice], LV_STATE_CHECKED));
    CHECK(lv_obj_is_hidden(m.current) == (m.choice >= 0)); /* own settings named when no preset has them */
    CHECK(find_text(m.editor, "EU/UK (Narrow)") && find_text(m.editor, "869,618 MHz • 62,5 kHz • SF8 • CR 4/8"));
    click(m.presets[0]);
    click(m.cancel);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && !m.editor_open && meshcore_overlay_count() == 0);
    CHECK(meshcore_model_radio(&model)->frequency_hz == was.frequency_hz);

    /* A preset (Portugal 868: 869,618 / 62,5 / SF7 / CR 4/6) and a lower power:
     * APPLIQUER asks CONFIRMER first. */
    size_t pt = 0;
    while (pt < m.preset_count && strcmp(meshcore_radio_preset(pt)->name, "Portugal 868") != 0)
        ++pt;
    CHECK(pt < m.preset_count);
    click(m.edit);
    click(m.presets[pt]);
    click(m.power_less);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && m.choice == (int)pt);
    CHECK(strncmp(m.edited, "869,618|62,5|SF7|4/6|", 21) == 0);
    CHECK(lv_obj_has_state(m.presets[pt], LV_STATE_CHECKED) && !lv_obj_has_state(m.presets[0], LV_STATE_CHECKED));
    CHECK(lv_obj_is_hidden(m.current));
    click(m.apply);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && !m.waiting && find_text(m.apply, "CONFIRMER") != NULL);
    /* The moment passes: back to APPLIQUER, nothing sent. */
    run(4500);
    meshcore_settings_update(settings);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && m.editor_open && !m.waiting);
    click(m.presets[pt]); /* any change refreshes the button */
    CHECK(find_text(m.apply, "APPLIQUER") != NULL);
    click(m.apply);
    click(m.apply);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && m.waiting && lv_obj_has_state(m.apply, LV_STATE_DISABLED));
    run(MESHCORE_SIM_RADIO_MS + 200);
    meshcore_settings_update(settings);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && !m.editor_open && !m.waiting);
    CHECK(strcmp(m.radio_status, "Réglages radio appliqués par le module.") == 0);
    r = meshcore_model_radio(&model);
    CHECK(r->frequency_hz == 869618000U && r->bandwidth_hz == 62500U && r->spreading_factor == 7 && r->coding_rate == 6);
    CHECK(strstr(m.radio, "869,618 MHz • 62,5 kHz • SF7 • CR 4/6") == m.radio);

    /* Reopened: Portugal 868 marked. Another preset, then Escape. */
    click(m.edit);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && m.choice == (int)pt);
    click(m.presets[0]);
    /* Escape: changed, so asked first; discarding closes. */
    meshcore_overlay_request_close(meshcore_overlay_top());
    lv_obj_t *keep = NULL, *discard = NULL;
    CHECK(meshcore_overlay_confirmation(&keep, &discard) != NULL && discard != NULL);
    click(discard);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && !m.editor_open && meshcore_overlay_count() == 0);

    /* Back to the settings it had, for the other tests. */
    CHECK(meshcore_model_request_radio(&model, &was));
    run(MESHCORE_SIM_RADIO_MS + 200);

    /* Auto-add: TOUS / CHOISIS (types) / AUCUN, hops, overwrite. */
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_CONTACTS)); /* its own page since 0.7.0 */
    click(m.mode[2]);
    const meshcore_autoadd_t *a = meshcore_model_autoadd(&model);
    CHECK(a->manual && (a->config & MESHCORE_AUTOADD_ALL_TYPES) == 0);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && lv_obj_has_state(m.mode[2], LV_STATE_CHECKED) && !shown(m.types[0]));
    click(m.mode[1]);
    CHECK(a->manual && (a->config & MESHCORE_AUTOADD_ALL_TYPES) == MESHCORE_AUTOADD_ALL_TYPES && shown(m.types[0]));
    click(m.types[1]);
    CHECK((a->config & MESHCORE_AUTOADD_REPEATER) == 0 && (a->config & MESHCORE_AUTOADD_CHAT) != 0);
    CHECK(!lv_obj_has_state(m.types[1], LV_STATE_CHECKED) && lv_obj_has_state(m.types[0], LV_STATE_CHECKED));
    click(m.mode[0]);
    CHECK(!a->manual && !shown(m.types[0]));
    CHECK(a->max_hops == 0 && meshcore_mesh_settings_snapshot(mesh, &m) && strcmp(m.hops, "sans limite") == 0);
    CHECK(lv_obj_has_state(m.hops_less, LV_STATE_DISABLED));
    click(m.hops_more);
    click(m.hops_more);
    CHECK(a->max_hops == 2 && meshcore_mesh_settings_snapshot(mesh, &m) && strcmp(m.hops, "2") == 0);
    click(m.hops_less);
    click(m.hops_less);
    CHECK(a->max_hops == 0);
    bool overwrite = (a->config & MESHCORE_AUTOADD_OVERWRITE_OLDEST) != 0;
    flip(m.overwrite);
    CHECK(((a->config & MESHCORE_AUTOADD_OVERWRITE_OLDEST) != 0) == !overwrite);
    flip(m.overwrite);

    /* Purge of inactive contacts: the delay chosen, CONFIRMER, then the radio. */
    for (unsigned int i = 0; i < 3; ++i) {
        click(m.age[i]);
        CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && lv_obj_has_state(m.age[i], LV_STATE_CHECKED));
        CHECK(strstr(m.purge_count, "depuis ce délai") != NULL);
    }
    click(m.age[0]); /* 7 days */
    const uint32_t week = 7U * 24U * 3600U * 1000U;
    uint32_t model_now = 0;
    CHECK(meshcore_model_now(&model, &model_now));
    CHECK(meshcore_model_purge_count(&model, week, model_now) == 0); /* everyone was just heard */
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && lv_obj_has_state(m.purge, LV_STATE_DISABLED));
    CHECK(strncmp(m.purge_count, "Aucun contact inactif", 21) == 0);
    /* Eight days later (the model's clock only: no one was heard meanwhile). */
    model_now += 8U * 24U * 3600U * 1000U;
    CHECK(meshcore_model_set_time(&model, model_now));
    meshcore_settings_update(settings);
    size_t count = meshcore_model_purge_count(&model, week, model_now), nodes = meshcore_model_node_count(&model);
    CHECK(count > 0 && count <= nodes);
    CHECK(meshcore_mesh_settings_snapshot(mesh, &m));
    {
        CHECK(strstr(m.purge_count, " sans conversation.") != NULL);
        click(m.purge);
        CHECK(find_text(m.purge, "CONFIRMER") != NULL);
        click(m.purge);
        CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && strncmp(m.purge_status, "Suppression en cours", 20) == 0);
        run(MESHCORE_SIM_PURGE_MS + 300);
        meshcore_settings_update(settings);
        CHECK(meshcore_mesh_settings_snapshot(mesh, &m) && strcmp(m.purge_status, "Contacts inactifs supprimés du module radio.") == 0);
        CHECK(meshcore_model_node_count(&model) <= nodes - count + 2); /* a few may be heard again meanwhile */
    }
}

/* ---- Système: Bluetooth -------------------------------------------------------------------- */

static void test_bluetooth(void)
{
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_NETWORK));
    lv_obj_t *holder = part(MESHCORE_SETTINGS_BLUETOOTH);
    /* 0.7.0: hidden in Options until the Tab5 has a Bluetooth driver; its
     * logic is still checked here, shown for the test. */
    CHECK(lv_obj_is_hidden(holder));
    lv_obj_set_hidden(holder, false);
    into_view(holder);
    meshcore_device_settings_snapshot_t b;
    meshcore_bt_t *bt = meshcore_device_bt();
    CHECK(meshcore_device_settings_snapshot(holder, &b));
    if (meshcore_device_prefs()->bluetooth)
        flip(b.bt);
    CHECK(meshcore_device_settings_snapshot(holder, &b) && strcmp(b.bt_status, "Bluetooth désactivé.") == 0);
    CHECK(lv_obj_has_state(b.bt_scan, LV_STATE_DISABLED) && b.bt_found_rows == 0);
    CHECK(find_text(holder, "APPAIRÉS") && !shown(find_text(holder, "APPAIRÉS")) && !shown(find_text(holder, "À PROXIMITÉ")));
    flip(b.bt);
    CHECK(meshcore_device_prefs()->bluetooth && bt->enabled && !lv_obj_has_state(b.bt_scan, LV_STATE_DISABLED));
    click(b.bt_scan);
    CHECK(bt->scanning && lv_obj_has_state(b.bt_scan, LV_STATE_DISABLED));
    run(MESHCORE_BT_SCAN_MS + 600);
    into_view(holder);
    run(400); /* the holder's timer */
    CHECK(!bt->scanning && meshcore_device_settings_snapshot(holder, &b) && b.bt_found_rows >= 3);
    CHECK(b.bt_found_rows == bt->found_count);
    int keyboard = -1;
    for (unsigned int i = 0; i < b.bt_found_rows; ++i) {
        bool other = bt->found[i].kind == MESHCORE_BT_OTHER;
        CHECK(lv_obj_has_state(b.bt_pair[i], LV_STATE_DISABLED) == other); /* a speaker cannot be paired */
        if (bt->found[i].kind == MESHCORE_BT_KEYBOARD && keyboard < 0)
            keyboard = (int)i;
    }
    CHECK(keyboard >= 0);
    click(b.bt_pair[keyboard]);
    CHECK(meshcore_device_settings_snapshot(holder, &b));
    for (unsigned int i = 0; i < b.bt_found_rows; ++i) /* one pairing at a time */
        CHECK(lv_obj_has_state(b.bt_pair[i], LV_STATE_DISABLED));
    run(MESHCORE_BT_PAIR_MS + 600);
    CHECK(meshcore_device_settings_snapshot(holder, &b) && b.bt_paired_rows == 1);
    CHECK(meshcore_bt_connected(bt, MESHCORE_BT_KEYBOARD) == 1);
    CHECK(strstr(lv_label_get_text(b.bt_paired[0]), "connecté") != NULL);
    CHECK(shown(find_text(holder, "APPAIRÉS")) && shown(find_text(holder, "À PROXIMITÉ")));
    /* Off: disconnected, still paired; on again: it comes back. */
    flip(b.bt);
    CHECK(meshcore_bt_connected(bt, MESHCORE_BT_KEYBOARD) == 0 && bt->paired_count == 1);
    flip(b.bt);
    run(6000);
    CHECK(meshcore_bt_connected(bt, MESHCORE_BT_KEYBOARD) == 1);
    CHECK(meshcore_device_settings_snapshot(holder, &b) && b.bt_paired_rows == 1);
    click(b.bt_forget[0]);
    CHECK(bt->paired_count == 0 && meshcore_device_settings_snapshot(holder, &b) && b.bt_paired_rows == 0);
    flip(b.bt);
    CHECK(!bt->enabled && meshcore_device_settings_snapshot(holder, &b) && b.bt_found_rows == 0);
    lv_obj_set_hidden(holder, true); /* as Options keeps it */
}

/* ---- Système: tools ------------------------------------------------------------------------ */

static meshcore_card_secrets_t secrets_fake;
static unsigned int recovered;
static bool secrets_describe(meshcore_card_secrets_t *out)
{
    *out = secrets_fake;
    return secrets_fake.card;
}
static bool secrets_recover(meshcore_card_secrets_t *out)
{
    ++recovered;
    return secrets_describe(out);
}

static void test_tools(void)
{
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_STORAGE));
    lv_obj_t *holder = part(MESHCORE_SETTINGS_TOOLS);
    meshcore_device_settings_snapshot_t t;
    char path[256];
    snprintf(path, sizeof(path), "%s/core5/backup", card); /* left by the other screen size */
    CHECK(!meshcore_storage_is_dir(path) || meshcore_storage_remove_tree(path));
    snprintf(path, sizeof(path), "%s/core5/logs", card);
    CHECK(!meshcore_storage_is_dir(path) || meshcore_storage_remove_tree(path));
    meshcore_settings_update(settings);
    CHECK(meshcore_device_settings_snapshot(holder, &t) && strstr(t.info, "CORE5 " MESHCORE_CORE5_VERSION) == t.info);
    CHECK(!lv_obj_has_state(t.export_backup, LV_STATE_DISABLED) && lv_obj_has_state(t.restore, LV_STATE_DISABLED));
    meshcore_prefs_t p = *meshcore_device_prefs();

    /* EXPORTER: core5/backup/core5-sauvegarde-001.txt, no secret in it. */
    p.backlight = 70;
    meshcore_device_set_prefs(&p);
    meshcore_logbook_add("test", "key=6dc7fb95a3b246cfa0f3bcef5ce9ed9a apikey=6dc7fb95a3b246cfa0f3bcef5ce9ed9a");
    click(t.export_backup);
    snprintf(path, sizeof(path), "%s/core5/backup/core5-sauvegarde-001.txt", card);
    CHECK(meshcore_device_settings_snapshot(holder, &t) &&
          strcmp(t.backup_status, "Sauvegarde écrite : core5-sauvegarde-001.txt") == 0);
    CHECK(file_has(path, "# CORE5 sauvegarde v1") && file_has(path, "backlight=70") && !file_has(path, SECRET));
    CHECK(!lv_obj_has_state(t.restore, LV_STATE_DISABLED));

    /* RESTAURER asks CONFIRMER, then brings the settings back. */
    p.backlight = 20;
    meshcore_device_set_prefs(&p);
    click(t.restore);
    CHECK(find_text(t.restore, "CONFIRMER") != NULL && meshcore_device_prefs()->backlight == 20);
    click(t.restore);
    CHECK(meshcore_device_prefs()->backlight == 70 && meshcore_device_settings_snapshot(holder, &t));
    CHECK(strncmp(t.backup_status, "Restaurée depuis core5-sauvegarde-001.txt", 41) == 0);
    CHECK(find_text(t.restore, "RESTAURER") != NULL);
    /* A second export does not overwrite the first. */
    click(t.export_backup);
    snprintf(path, sizeof(path), "%s/core5/backup/core5-sauvegarde-002.txt", card);
    CHECK(meshcore_storage_is_file(path));

    /* Logs: keys wiped from every line. */
    click(t.logs);
    snprintf(path, sizeof(path), "%s/core5/logs/core5-journal-001.txt", card);
    CHECK(meshcore_device_settings_snapshot(holder, &t) && strncmp(t.logs_status, "Journal écrit : core5-journal-001.txt", 37) == 0);
    CHECK(file_has(path, "# Journal CORE5 " MESHCORE_CORE5_VERSION) && file_has(path, "key=") && !file_has(path, SECRET));

    /* RÉINITIALISER asks CONFIRMER; the moment passes, nothing happens. */
    click(t.reset);
    CHECK(find_text(t.reset, "CONFIRMER") != NULL);
    run(4500);
    meshcore_settings_update(settings); /* (its timer only refreshes it on screen) */
    CHECK(find_text(t.reset, "RÉINITIALISER LES RÉGLAGES") != NULL && meshcore_device_prefs()->backlight == 70);
    click(t.reset); /* too late: asked again, not reset */
    CHECK(find_text(t.reset, "CONFIRMER") != NULL && meshcore_device_prefs()->backlight == 70);
    click(t.reset);
    meshcore_prefs_t defaults;
    meshcore_prefs_defaults(&defaults);
    CHECK(memcmp(meshcore_device_prefs(), &defaults, sizeof(defaults)) == 0);

    /* No card: nothing to write to. */
    meshcore_device_set_storage(NULL);
    meshcore_settings_update(settings);
    CHECK(lv_obj_has_state(t.export_backup, LV_STATE_DISABLED) && lv_obj_has_state(t.logs, LV_STATE_DISABLED) &&
          lv_obj_has_state(t.restore, LV_STATE_DISABLED));
    meshcore_device_set_storage(card);
    meshcore_settings_update(settings);
    CHECK(!lv_obj_has_state(t.export_backup, LV_STATE_DISABLED));

    /* 0.6.7: Données de la microSD. Simulator: nothing, RÉCUPÉRER off. */
    meshcore_device_set_card_secrets_hooks(NULL, NULL);
    meshcore_settings_update(settings);
    CHECK(meshcore_device_settings_snapshot(holder, &t) && t.card_recover != NULL);
    CHECK(strstr(t.card_status, "Simulateur") != NULL && lv_obj_has_state(t.card_recover, LV_STATE_DISABLED));
    /* The Tab5: what the card holds, then RÉCUPÉRER reads it again. */
    secrets_fake = (meshcore_card_secrets_t){.card = true, .keys = 1, .keys_readable = true, .wifi_known = true,
                                             .wifi_networks = 2, .wifi_readable = true};
    recovered = 0;
    meshcore_device_set_card_secrets_hooks(secrets_describe, secrets_recover);
    meshcore_settings_update(settings);
    CHECK(meshcore_device_settings_snapshot(holder, &t) && !lv_obj_has_state(t.card_recover, LV_STATE_DISABLED));
    CHECK(strcmp(t.card_status, "Sur la microSD : 1 clé API, 2 réseaux Wi-Fi.") == 0);
    secrets_fake.keys = 2;
    click(t.card_recover);
    CHECK(recovered == 1 && meshcore_device_settings_snapshot(holder, &t));
    CHECK(strcmp(t.card_status, "Sur la microSD : 2 clés API, 2 réseaux Wi-Fi. Relu à l’instant.") == 0);
    /* Another Tab5's files, the Wi-Fi not started yet. */
    secrets_fake.keys_readable = false;
    secrets_fake.wifi_known = false;
    meshcore_settings_update(settings);
    CHECK(meshcore_device_settings_snapshot(holder, &t) && strstr(t.card_status, "clés API illisibles") != NULL &&
          strstr(t.card_status, "Wi-Fi pas encore démarré") != NULL);
    /* No card: nothing to read again. */
    secrets_fake.card = false;
    meshcore_settings_update(settings);
    CHECK(meshcore_device_settings_snapshot(holder, &t) && strstr(t.card_status, "Pas de microSD") == t.card_status &&
          lv_obj_has_state(t.card_recover, LV_STATE_DISABLED));
    meshcore_device_set_card_secrets_hooks(NULL, NULL);
}

/* ---- Système: the GPS module ------------------------------------------------------------- */

static int64_t gps_time;
static void gps_time_hook(int64_t epoch) { gps_time = epoch; }

static void feed(const char *body)
{
    unsigned int sum = 0;
    for (const char *c = body; *c; ++c)
        sum ^= (unsigned char)*c;
    char line[160];
    snprintf(line, sizeof(line), "$%s*%02X\r\n", body, sum);
    meshcore_gps_feed((const uint8_t *)line, strlen(line), lv_tick_get());
}

static void test_gps(void)
{
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_POSITION));
    lv_obj_t *section = meshcore_settings_map(settings);
    meshcore_map_settings_snapshot_t ms;
    meshcore_map_position_t pos;
    meshcore_gps_reset();
    meshcore_gps_link_set_hint("Câblage : Tab5 RX = G7, TX = G6, 115 200 bauds.");
    meshcore_gps_link_set_time_hook(gps_time_hook);
    CHECK(meshcore_gps_link_start() && meshcore_gps_link_start());
    run(600);
    meshcore_settings_update(settings);
    /* No module: said, with the wiring. */
    CHECK(meshcore_map_settings_snapshot(section, &ms) && strstr(ms.gps_note, "aucun module GPS ne répond") != NULL);
    CHECK(strstr(ms.gps_note, "G7") != NULL);
    /* The module talks, no fix yet. */
    feed("GNGGA,214510.00,,,,,0,02,,,,,,,");
    run(600);
    meshcore_settings_update(settings);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && strstr(ms.gps_note, "cherche les satellites") != NULL);
    CHECK(strcmp(ms.gps_sats, "Satellites connectés : 0") == 0); /* always a count (0.8.1) */
    /* Approximate position from the Internet address (0.9.2): on by
     * default, said what it is for; off, said too. */
    CHECK(ms.ip != NULL && lv_obj_has_state(ms.ip, LV_STATE_CHECKED) && strstr(ms.ip_note, "adresse Internet") != NULL);
    CHECK(strstr(ms.ip_note, "Jamais envoyée sur le réseau maillé") != NULL);
    flip(ms.ip);
    meshcore_settings_update(settings);
    CHECK(!meshcore_map_config()->ip_position && meshcore_map_settings_snapshot(section, &ms) &&
          strncmp(ms.ip_note, "Coupée", 6) == 0);
    flip(ms.ip);
    CHECK(meshcore_map_config()->ip_position);
    meshcore_map_position(&pos);
    CHECK(!pos.gps_fix);
    meshcore_map_snapshot_t mapsnap;
    lv_obj_t *map = meshcore_navigation_get_map(nav);
    /* Searching: said so on the map, not "0 SAT." alone (0.9.2). */
    CHECK(meshcore_map_snapshot(map, &mapsnap) && strstr(mapsnap.status, "GPS EN RECHERCHE") != NULL);
    /* A fix: the map takes it, Options says how good; the clock gets UTC. */
    feed("GNRMC,214512.00,A,4429.9100,N,00009.9600,E,0.00,,081226,,,A,V");
    feed("GNGGA,214512.00,4429.9100,N,00009.9600,E,1,07,1.8,42.0,M,49.6,M,,");
    feed("GPGSV,3,1,12,10,63,137,17,07,61,098,15,05,59,290,20,08,54,157,30");
    run(600);
    meshcore_settings_update(settings);
    meshcore_map_position(&pos);
    CHECK(pos.gps_fix && fabs(pos.point.latitude - (44.0 + 29.91 / 60.0)) < 1e-6);
    CHECK(meshcore_map_settings_snapshot(section, &ms) &&
          strstr(ms.gps_note, "7 satellites utilisés sur 12 visibles, HDOP 1.8, heure GPS 21:45:12 UTC") != NULL);
    CHECK(strcmp(ms.gps_sats, "Satellites connectés : 7 (12 visibles)") == 0);
    CHECK(meshcore_map_snapshot(map, &mapsnap) && strstr(mapsnap.status, " 7 SAT.") != NULL); /* the map says it too */
    CHECK(gps_time == 1796766312LL);
    meshcore_gps_link_status_t st;
    meshcore_gps_link_status(&st);
    CHECK(st.state == MESHCORE_GPS_LINK_FIX && st.satellites == 7);
    /* The module goes quiet: the map is told after a few seconds. */
    run(MESHCORE_GPS_LINK_LOST_MS + 1000);
    meshcore_map_position(&pos);
    CHECK(!pos.gps_fix);
    meshcore_settings_update(settings);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && strstr(ms.gps_note, "ne dit plus rien") != NULL);
    CHECK(strncmp(ms.gps_sats, "Satellites connectés : 0", 25) == 0);
    meshcore_gps_link_stop();
    meshcore_gps_link_set_time_hook(NULL);
    meshcore_gps_link_set_hint(NULL);
    meshcore_gps_reset();
}

/* ---- Mise à jour --------------------------------------------------------------------------- */

static const char *release_answer = "[]";
static meshcore_http_outcome_t releases_get(void *context, const meshcore_http_request_t *rq,
                                            meshcore_http_response_t *rs, meshcore_http_cancel_t cancel, void *user)
{
    (void)context, (void)rq, (void)cancel, (void)user;
    rs->status = 200;
    size_t n = strlen(release_answer);
    memcpy(rs->body, release_answer, n);
    rs->size = n;
    return rs->outcome = MESHCORE_HTTP_DONE;
}

/* Waits for the check thread (a few ms), the section reading its result. */
static void wait_check(lv_obj_t *holder, meshcore_device_settings_snapshot_t *u)
{
    for (int i = 0; i < 200; ++i) {
        usleep(5000);
        run(150);
        CHECK(meshcore_device_settings_snapshot(holder, u));
        if (!lv_obj_has_state(u->check, LV_STATE_DISABLED))
            return;
    }
    CHECK(false);
}

static void test_update(void)
{
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_ABOUT));
    lv_obj_t *holder = part(MESHCORE_SETTINGS_UPDATE);
    lv_obj_update_layout(nav);
    meshcore_device_settings_snapshot_t u;
    CHECK(meshcore_device_settings_snapshot(holder, &u) && strcmp(u.update_status, "Dernière vérification : jamais.") == 0);
    CHECK(find_text(holder, "Version installée : CORE5 " MESHCORE_CORE5_VERSION) != NULL);
    /* RECHERCHER (0.8.1) and the automatic check (0.9.0), off here so the
     * manual checks below do not meet it. */
    CHECK(shown(u.check) && shown(u.beta) && shown(u.auto_check));
    {
        meshcore_prefs_t off = *meshcore_device_prefs();
        off.update_check = false;
        meshcore_device_set_prefs(&off);
    }
    /* No Internet: said at once, with the reason (no Wi-Fi here). */
    meshcore_map_set_network(false);
    click(u.check);
    CHECK(meshcore_device_settings_snapshot(holder, &u) &&
          strcmp(u.update_status, "Wi-Fi non connecté : vérification impossible pour l’instant.") == 0);
    /* Hors ligne on (quick setting): no request, and said so (0.8.3: it
     * read "Pas d'accès Internet" with the Wi-Fi working). */
    meshcore_map_set_network(true);
    meshcore_map_config_t offline = *meshcore_map_config();
    offline.offline_only = true;
    meshcore_map_set_config(&offline);
    click(u.check);
    CHECK(meshcore_device_settings_snapshot(holder, &u) &&
          strncmp(u.update_status, "Mode Hors ligne actif", strlen("Mode Hors ligne actif")) == 0 &&
          !lv_obj_has_state(u.check, LV_STATE_DISABLED));
    offline.offline_only = false;
    meshcore_map_set_config(&offline);
    /* Online: GitHub's answer read. Nothing published yet. */
    release_answer = "[]";
    click(u.check);
    CHECK(meshcore_device_settings_snapshot(holder, &u) &&
          strcmp(u.update_status, "Recherche d’une nouvelle version sur GitHub…") == 0 &&
          lv_obj_has_state(u.check, LV_STATE_DISABLED));
    wait_check(holder, &u);
    CHECK(strncmp(u.update_status, "Aucune version publiée sur GitHub (" MESHCORE_CORE5_REPOSITORY ")", 46) == 0);
    /* The same version published: up to date. */
    release_answer = "[{\"tag_name\":\"v" MESHCORE_CORE5_VERSION "\",\"draft\":false,\"prerelease\":true,"
                     "\"published_at\":\"2026-12-11T22:40:00Z\"}]";
    meshcore_prefs_t p = *meshcore_device_prefs();
    p.update_beta = true;
    meshcore_device_set_prefs(&p);
    click(u.check);
    wait_check(holder, &u);
    CHECK(strncmp(u.update_status, "CORE5 " MESHCORE_CORE5_VERSION " est à jour : c’est la dernière version publiée, "
                                   "le 11/12/2026.", 60) == 0);
    /* A newer one: its tag, how to install it. */
    release_answer = "[{\"tag_name\":\"v99.0.0\",\"draft\":false,\"prerelease\":false,"
                     "\"published_at\":\"2027-01-05T10:00:00Z\"}]";
    click(u.check);
    wait_check(holder, &u);
    CHECK(strstr(u.update_status, "Nouvelle version disponible : v99.0.0, le 05/01/2027.") == u.update_status);
    CHECK(strstr(u.update_status, "par USB") != NULL);
    meshcore_map_set_network(false);
    bool beta = meshcore_device_prefs()->update_beta;
    flip(u.beta);
    CHECK(meshcore_device_prefs()->update_beta == !beta);
    flip(u.beta);
    p = *meshcore_device_prefs();
    p.update_beta = false;
    meshcore_device_set_prefs(&p);

    /* Automatic (0.9.0): with Internet, past the first minute, it checks by
     * itself; a newer version gets a banner, once; a tap opens À propos. */
    lv_obj_t *notify = meshcore_navigation_get_notify(nav);
    meshcore_notify_hide(notify);
    meshcore_update_settings_auto_reset();
    flip(u.auto_check);
    CHECK(meshcore_device_prefs()->update_check);
    meshcore_map_set_network(true);
    meshcore_notify_snapshot_t ns;
    for (int i = 0; i < 200 && !(meshcore_notify_snapshot(notify, &ns) && ns.visible); ++i) {
        usleep(5000);
        run(150);
    }
    CHECK(meshcore_notify_snapshot(notify, &ns) && ns.visible && ns.update && !ns.contact);
    CHECK(strcmp(ns.title, "Nouvelle version disponible • CORE5 v99.0.0") == 0);
    wait_check(holder, &u);
    CHECK(strstr(u.update_status, "Nouvelle version disponible : v99.0.0") == u.update_status);
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_HOME));
    lv_obj_send_event(meshcore_navigation_get_notify(nav), LV_EVENT_CLICKED, NULL);
    CHECK(lv_tabview_get_tab_active(nav) == MESHCORE_TAB_SETTINGS &&
          meshcore_settings_opened(settings) == MESHCORE_OPTIONS_ABOUT);
    CHECK(meshcore_notify_snapshot(notify, &ns) && !ns.visible);
    /* Not again before a day; nothing in Ne pas déranger. */
    run(5000);
    CHECK(meshcore_notify_snapshot(notify, &ns) && !ns.visible);
    p = *meshcore_device_prefs();
    p.dnd = true;
    meshcore_device_set_prefs(&p);
    meshcore_notify_show_update(notify, "v99.0.1", false);
    CHECK(meshcore_notify_snapshot(notify, &ns) && !ns.visible);
    p.dnd = false;
    meshcore_device_set_prefs(&p);
    flip(u.auto_check);
    CHECK(!meshcore_device_prefs()->update_check);
    meshcore_map_set_network(false);
}

static void test_screen(int32_t width, int32_t height)
{
    lv_display_t *display = lv_display_create(width, height);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    bool compact = width < 640;
    unsigned int timers = timer_count();
    CHECK(meshcore_device_attach(display));
    CHECK(meshcore_device_attach(display)); /* again: nothing new */
    CHECK(timer_count() == timers + 1);
    nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    settings = meshcore_navigation_get_settings(nav);
    CHECK(nav && settings);
    CHECK(meshcore_sim_start(&sim, &model, MESHCORE_SIM_NORMAL, 3));
    CHECK(meshcore_navigation_bind_model(nav, &model));
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_SETTINGS));
    run(1400);
    lv_obj_update_layout(nav);

    test_display(compact);
    test_mesh();
    test_bluetooth();
    test_tools();
    test_gps();
    test_update();
    lv_obj_update_layout(nav);
    for (int f = -1; f < MESHCORE_OPTIONS_CATEGORIES; ++f) { /* every page fits, whatever was changed */
        CHECK(meshcore_settings_open(settings, f));
        lv_obj_update_layout(nav);
        check_tree(settings);
    }

    lv_obj_delete(nav);
    /* The display goes: the overlays and their timer with it. */
    lv_display_delete(display);
    meshcore_device_snapshot_t dev;
    CHECK(meshcore_device_snapshot(&dev) && dev.sleep == NULL && dev.lock == NULL && !dev.night && dev.veil == 0);
    CHECK(timer_count() == timers);
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_now);
    snprintf(card, sizeof(card), "/tmp/meshcore-device-XXXXXX");
    CHECK(mkdtemp(card) != NULL);
    meshcore_device_set_storage(card);
    static const meshcore_http_transport_t releases = {"test", false, releases_get, NULL, NULL};
    meshcore_update_settings_set_transport(&releases); /* Options > Mise à jour: RECHERCHER */
    test_screen(1280, 720);
    test_screen(320, 480);
    test_screen(1024, 576); /* smaller landscape screen (layout kept from 0.9.0) */
    test_keyboard_redraw();
    test_keyboard_ascii();
    meshcore_update_settings_shutdown();
    meshcore_device_set_storage(NULL);
    CHECK(meshcore_storage_remove_tree(card));
    CHECK(lv_mem_test() == LV_RESULT_OK);
    lv_deinit();
    puts("Options 1a: theme, night filter, backlight, keyboard letters, 12/24 h, time, sleep and lock, radio editor, "
         "auto-add, purge, Bluetooth, backup, restore, logs, reset and update passed");
    return EXIT_SUCCESS;
}
