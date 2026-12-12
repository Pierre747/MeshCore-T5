/* Status bar: text helpers, model binding, targeted redraws and lifetime. */
#include "ui_test_helpers.h"
#include "ui/meshcore_navigation.h"
#include "ui/meshcore_statusbar.h"
#include "ui/meshcore_device.h"
#include "ui/meshcore_map.h"
#include "ui/meshcore_sim_driver.h"
#include "ui/meshcore_workspace.h"
#include "app/meshcore_sim.h"
#include "lvgl/src/draw/lv_draw_private.h"
#include "lvgl/src/draw/lv_draw_label_private.h"

static uint32_t now;
static uint32_t clock_now(void) { return now; }
static meshcore_model_t model, other;
static lv_area_t band;
static unsigned int invalidations, outside, in_band;
static void count_invalidation(lv_event_t *e)
{
    const lv_area_t *a = lv_event_get_param(e);
    CHECK(a != NULL);
    ++invalidations;
    if (a->y1 < band.y1 || a->y2 > band.y2)
        ++outside;
    if (a->y1 <= band.y2)
        ++in_band;
}
static void ignore(const meshcore_model_t *m, void *user_data)
{
    (void)m;
    (void)user_data;
}
static meshcore_device_status_t device(uint8_t hour, uint8_t minute)
{
    meshcore_device_status_t d;
    memset(&d, 0, sizeof(d));
    d.has_clock = true;
    d.hour = hour;
    d.minute = minute;
    d.wifi = MESHCORE_WIFI_CONNECTED;
    d.has_wifi_rssi = true;
    d.wifi_rssi_dbm = -58;
    d.has_battery = true;
    d.battery_percent = 78;
    return d;
}

static void test_text(void)
{
    char clock[MESHCORE_STATUSBAR_CLOCK_SIZE], level[MESHCORE_STATUSBAR_BATTERY_SIZE];
    meshcore_device_status_t d = device(9, 5);
    meshcore_statusbar_clock_text(&d, clock);
    CHECK(strcmp(clock, "09:05") == 0);
    d.hour = 23;
    d.minute = 59;
    meshcore_statusbar_clock_text(&d, clock);
    CHECK(strcmp(clock, "23:59") == 0);
    d.has_clock = false;
    meshcore_statusbar_clock_text(&d, clock);
    CHECK(strcmp(clock, "--:--") == 0);
    meshcore_statusbar_clock_text(NULL, clock);
    CHECK(strcmp(clock, "--:--") == 0);

    meshcore_statusbar_battery_text(&d, level);
    CHECK(strcmp(level, "78 %") == 0);
    d.battery_percent = 100;
    meshcore_statusbar_battery_text(&d, level);
    CHECK(strcmp(level, "100 %") == 0);
    d.has_battery = false;
    meshcore_statusbar_battery_text(&d, level);
    CHECK(strcmp(level, "—") == 0);
    meshcore_statusbar_battery_text(NULL, level);
    CHECK(strcmp(level, "—") == 0);

    d = device(0, 0);
    CHECK(!meshcore_statusbar_battery_low(&d));
    d.battery_percent = 15;
    CHECK(meshcore_statusbar_battery_low(&d));
    d.charging = true;
    CHECK(!meshcore_statusbar_battery_low(&d) && !meshcore_statusbar_battery_low(NULL));

    d = device(0, 0);
    CHECK(!meshcore_statusbar_cable(&d) && !meshcore_statusbar_cable(NULL));
    d.external_power = true; /* plugged, full or not charging */
    CHECK(meshcore_statusbar_cable(&d));
    d.external_power = false;
    d.charging = true;
    CHECK(meshcore_statusbar_cable(&d));
    d = device(0, 0);
    static const struct { int8_t rssi; unsigned int bars; } cases[] = {
        {-30, 3}, {-60, 3}, {-61, 2}, {-70, 2}, {-71, 1}, {-100, 1}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        d.wifi_rssi_dbm = cases[i].rssi;
        CHECK(meshcore_statusbar_wifi_bars(&d) == cases[i].bars);
    }
    d.has_wifi_rssi = false;
    CHECK(meshcore_statusbar_wifi_bars(&d) == 0);
    d.wifi = MESHCORE_WIFI_DISCONNECTED;
    CHECK(meshcore_statusbar_wifi_bars(&d) == 0 && meshcore_statusbar_wifi_bars(NULL) == 0);
}

static void test_binding(int32_t width, int32_t height)
{
    lv_display_t *display = lv_display_create(width, height);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    unsigned int timers = timer_count();
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav);
    lv_obj_update_layout(nav);
    lv_obj_get_coords(nav, &band);
    band.y2 = band.y1 + (width < 640 ? 52 : 73) - 1;
    meshcore_model_init(&model);
    meshcore_model_init(&other);
    meshcore_device_status_t d = device(14, 32);
    CHECK(meshcore_model_set_device(&model, &d));

    CHECK(!meshcore_navigation_bind_model(NULL, &model));
    CHECK(meshcore_navigation_bind_model(nav, &model));
    CHECK(meshcore_navigation_bind_model(nav, &model)); /* same model: no-op */
    lv_display_add_event_cb(display, count_invalidation, LV_EVENT_INVALIDATE_AREA, NULL);

    /* A shown value changes: only the top band is redrawn. */
    invalidations = outside = 0;
    d.minute = 33;
    CHECK(meshcore_model_set_device(&model, &d));
    CHECK(invalidations > 0 && outside == 0);
    /* A node heard: the home radar plots it (0.9.0), the top band is not redrawn. */
    invalidations = in_band = 0;
    meshcore_node_t n;
    memset(&n, 0, sizeof(n));
    n.key[0] = 1;
    CHECK(meshcore_model_heard_node(&model, &n));
    CHECK(in_band == 0);
    /* Ne pas déranger and Hors ligne (0.9.1): within a second, their icons
     * beside the clock, the top band redrawn. */
    meshcore_prefs_t p = *meshcore_device_prefs();
    CHECK(!p.dnd && meshcore_navigation_status_modes(nav) == 0);
    p.dnd = true;
    meshcore_device_set_prefs(&p);
    invalidations = in_band = 0;
    now += MESHCORE_NAVIGATION_MESH_MS + 1;
    lv_timer_handler();
    CHECK(in_band > 0 && meshcore_navigation_status_modes(nav) == MESHCORE_STATUSBAR_DND);
    meshcore_map_config_t m = *meshcore_map_config();
    m.offline_only = true;
    meshcore_map_set_config(&m);
    now += MESHCORE_NAVIGATION_MESH_MS + 1;
    lv_timer_handler();
    CHECK(meshcore_navigation_status_modes(nav) == (MESHCORE_STATUSBAR_DND | MESHCORE_STATUSBAR_OFFLINE));
    p.dnd = false;
    meshcore_device_set_prefs(&p);
    m.offline_only = false;
    meshcore_map_set_config(&m);
    now += MESHCORE_NAVIGATION_MESH_MS + 1;
    lv_timer_handler();
    CHECK(meshcore_navigation_status_modes(nav) == 0 && meshcore_navigation_status_modes(NULL) == 0);
    /* Module link: the page indicator changes, never the top band. */
    lv_obj_t *home = meshcore_navigation_get_home(nav);
    CHECK(find_text(home, "AUCUN MODULE") != NULL);
    invalidations = in_band = 0;
    CHECK(meshcore_model_set_link(&model, MESHCORE_LINK_CONNECTED, 1));
    CHECK(invalidations > 0 && in_band == 0);
    CHECK(find_text(home, "MODULE CONNECTÉ") != NULL);
    /* Identity and network panel follow the model too. */
    CHECK(meshcore_model_set_self_name(&model, "T5 Démo") && find_text(home, "T5 Démo • MESHCORE"));
    CHECK(meshcore_model_set_time(&model, 120000) && find_text(home, "jamais"));
    /* Messages page: channels, unread DMs and room servers. */
    lv_obj_t *messages = lv_obj_get_child(lv_obj_get_child(lv_tabview_get_content(nav), MESHCORE_TAB_MESSAGES), 0);
    meshcore_node_t room;
    memset(&room, 0, sizeof(room));
    room.key[0] = 2;
    room.type = MESHCORE_NODE_ROOM;
    CHECK(meshcore_model_set_channel_count(&model, 2) && meshcore_model_heard_node(&model, &room));
    uint8_t sender[MESHCORE_MODEL_KEY_PREFIX] = {3}, server[MESHCORE_MODEL_KEY_PREFIX] = {2};
    size_t dm = 0, salon = 0;
    CHECK(meshcore_model_add_conversation(&model, MESHCORE_CONVERSATION_DIRECT, "Alpha", sender, 0, &dm));
    CHECK(meshcore_model_add_conversation(&model, MESHCORE_CONVERSATION_ROOM, "Salon", server, 0, &salon));
    CHECK(meshcore_model_receive_message(&model, dm, NULL, "Salut", 1, 120000));
    CHECK(meshcore_model_receive_message(&model, salon, "Bravo", "Ne compte pas en DM", 1, 120000));
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(find_text(messages, "CHANNELS")), 1)), "2") == 0);
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(find_text(messages, "DM")), 1)), "1") == 0);
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(find_text(messages, "ROOMS")), 1)), "1") == 0);
    meshcore_workspace_snapshot_t ws;
    CHECK(meshcore_workspace_snapshot(home, &ws) && ws.link == MESHCORE_LINK_CONNECTED && ws.announce < 1000);
    for (unsigned int page = 0; page < MESHCORE_TAB_COUNT; ++page) {
        lv_obj_t *workspace = lv_obj_get_child(lv_obj_get_child(lv_tabview_get_content(nav), (int32_t)page), 0);
        CHECK(meshcore_workspace_snapshot(workspace, &ws) && ws.link == MESHCORE_LINK_CONNECTED);
    }

    /* Rebinding moves the listener; the old model no longer redraws. */
    CHECK(meshcore_navigation_bind_model(nav, &other));
    CHECK(find_text(home, "AUCUN MODULE") != NULL); /* other model: no module */
    invalidations = outside = 0;
    d.minute = 34;
    CHECK(meshcore_model_set_device(&model, &d));
    CHECK(invalidations == 0);
    CHECK(meshcore_model_set_device(&other, &d) && invalidations > 0 && outside == 0);
    CHECK(meshcore_navigation_bind_model(nav, NULL));
    CHECK(find_text(home, "AUCUN MODULE") != NULL); /* unbound: no module known */
    invalidations = 0;
    d.minute = 35;
    CHECK(meshcore_model_set_device(&other, &d) && invalidations == 0);

    /* A full listener table is reported; the previous binding stays. */
    static int owners[MESHCORE_MODEL_MAX_LISTENERS];
    for (size_t i = 0; i < MESHCORE_MODEL_MAX_LISTENERS; ++i)
        CHECK(meshcore_model_subscribe(&other, ignore, &owners[i]));
    CHECK(meshcore_navigation_bind_model(nav, &model));
    CHECK(!meshcore_navigation_bind_model(nav, &other));
    invalidations = 0;
    d.minute = 40;
    CHECK(meshcore_model_set_device(&model, &d) && invalidations > 0);
    for (size_t i = 0; i < MESHCORE_MODEL_MAX_LISTENERS; ++i)
        CHECK(meshcore_model_unsubscribe(&other, ignore, &owners[i]));

    /* Deleting the navigation unsubscribes: later writes are harmless. */
    lv_display_remove_event_cb_with_user_data(display, count_invalidation, NULL);
    lv_obj_delete(nav);
    d.minute = 36;
    CHECK(meshcore_model_set_device(&model, &d));
    unsigned int free_slots = 0;
    for (uintptr_t i = 0; i < MESHCORE_MODEL_MAX_LISTENERS; ++i)
        free_slots += model.listeners[i].callback == NULL;
    CHECK(free_slots == MESHCORE_MODEL_MAX_LISTENERS);
    CHECK(timer_count() == timers);
    lv_display_delete(display);
}

static void test_driver(void)
{
    static meshcore_sim_driver_t driver;
    static meshcore_sim_t sim;
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    meshcore_model_init(&model);
    CHECK(meshcore_sim_start(&sim, &model, MESHCORE_SIM_NORMAL, 5));
    CHECK(meshcore_sim_set_wall_clock(&sim, 8 * 60 + 59));
    unsigned int timers = timer_count();
    CHECK(!meshcore_sim_driver_start(NULL, &sim) && !meshcore_sim_driver_start(&driver, NULL));
    CHECK(meshcore_sim_driver_start(&driver, &sim) && timer_count() == timers + 1);
    CHECK(!meshcore_sim_driver_start(&driver, &sim)); /* already running */
    for (unsigned int i = 0; i < 600; ++i) {
        now += 100;
        lv_timer_handler();
    }
    /* 60 s of LVGL time, applied in 250 ms periods. */
    CHECK(meshcore_sim_clock(&sim) >= 59750 && meshcore_sim_clock(&sim) <= 60000);
    CHECK(meshcore_model_device(&model)->hour == 9 && meshcore_model_device(&model)->minute == 0);
    meshcore_sim_driver_stop(&driver);
    meshcore_sim_driver_stop(&driver);
    CHECK(timer_count() == timers);
    uint32_t frozen = meshcore_sim_clock(&sim);
    now += 5000;
    lv_timer_handler();
    CHECK(meshcore_sim_clock(&sim) == frozen);
    lv_display_delete(display);
}

/* Every text the bar hands to LVGL is copied: its buffers live on the
 * stack, and the Tab5's draw threads render after the call returns. */
static void test_draw_copies_text(void)
{
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display != NULL);
    lv_display_delete_refr_timer(display);
    static uint8_t pixels[LV_CANVAS_BUF_SIZE(1280, 80, 16, LV_DRAW_BUF_STRIDE_ALIGN)];
    lv_obj_t *canvas = lv_canvas_create(lv_display_get_screen_active(display));
    CHECK(canvas != NULL);
    lv_canvas_set_buffer(canvas, pixels, 1280, 80, LV_COLOR_FORMAT_RGB565);
    meshcore_device_status_t d = device(23, 5);
    d.has_battery = true;
    d.battery_percent = 40;
    for (int compact = 0; compact < 2; ++compact) {
        lv_layer_t layer;
        lv_canvas_init_layer(canvas, &layer);
        lv_area_t a = {0, 0, compact ? 319 : 1279, 72};
        meshcore_statusbar_draw(&layer, &a, &d, compact != 0, 0);
        unsigned int labels = 0;
        for (lv_draw_task_t *t = layer.draw_task_head; t != NULL; t = t->next) {
            if (t->type != LV_DRAW_DSC_TYPE_LABEL)
                continue;
            const lv_draw_label_dsc_t *l = t->draw_dsc;
            CHECK(l->text_local == 1);
            ++labels;
        }
        CHECK(labels == (compact ? 1U : 2U)); /* clock, and the level when wide */
        lv_canvas_finish_layer(canvas, &layer);
    }
    lv_obj_delete(canvas);
    lv_display_delete(display);
}

/* Mode icons (0.9.1): right of the clock, apart, clear of the Wi-Fi fan
 * and the battery; drawn only when asked. */
static unsigned int tasks(lv_layer_t *layer)
{
    unsigned int n = 0;
    for (lv_draw_task_t *t = layer->draw_task_head; t != NULL; t = t->next)
        ++n;
    return n;
}
static void test_modes(void)
{
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display != NULL);
    lv_display_delete_refr_timer(display);
    static uint8_t pixels[LV_CANVAS_BUF_SIZE(1280, 80, 16, LV_DRAW_BUF_STRIDE_ALIGN)];
    lv_obj_t *canvas = lv_canvas_create(lv_display_get_screen_active(display));
    CHECK(canvas != NULL);
    lv_canvas_set_buffer(canvas, pixels, 1280, 80, LV_COLOR_FORMAT_RGB565);
    meshcore_device_status_t d = device(23, 59);
    for (int compact = 0; compact < 2; ++compact) {
        lv_area_t a = {0, 0, compact ? 319 : 1279, compact ? 51 : 72}, icons[2];
        int32_t centre = (a.x1 + a.x2) / 2, wifi_left = compact ? 255 : 1050;
        CHECK(meshcore_statusbar_mode_areas(&a, &d, compact != 0, 0, icons) == 0);
        CHECK(meshcore_statusbar_mode_areas(&a, &d, compact != 0, MESHCORE_STATUSBAR_OFFLINE, icons) == 1);
        CHECK(icons[0].x1 > centre && icons[0].x2 < wifi_left);
        CHECK(meshcore_statusbar_mode_areas(&a, &d, compact != 0, MESHCORE_STATUSBAR_DND | MESHCORE_STATUSBAR_OFFLINE,
                                            icons) == 2);
        CHECK(icons[0].x1 > centre && icons[0].x2 < icons[1].x1 && icons[1].x2 < wifi_left);
        CHECK(icons[0].y1 >= a.y1 && icons[0].y2 <= a.y2);
        CHECK(lv_area_get_width(&icons[0]) == (compact ? 18 : 28));
        /* Twelve-hour clock, the widest text: still clear. */
        meshcore_statusbar_set_24h(false);
        CHECK(meshcore_statusbar_mode_areas(&a, &d, compact != 0, 3U, icons) == 2 && icons[1].x2 < wifi_left);
        meshcore_statusbar_set_24h(true);
        lv_layer_t plain, marked;
        lv_canvas_init_layer(canvas, &plain);
        meshcore_statusbar_draw(&plain, &a, &d, compact != 0, 0);
        unsigned int without = tasks(&plain);
        lv_canvas_finish_layer(canvas, &plain);
        lv_canvas_init_layer(canvas, &marked);
        meshcore_statusbar_draw(&marked, &a, &d, compact != 0, MESHCORE_STATUSBAR_DND | MESHCORE_STATUSBAR_OFFLINE);
        CHECK(tasks(&marked) > without + 4);
        lv_canvas_finish_layer(canvas, &marked);
    }
    CHECK(meshcore_statusbar_mode_areas(NULL, &d, false, 3U, NULL) == 0);
    lv_obj_delete(canvas);
    lv_display_delete(display);
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_now);
    test_text();
    test_binding(1280, 720);
    test_binding(320, 480);
    test_driver();
    test_draw_copies_text();
    test_modes();
    CHECK(lv_mem_test() == LV_RESULT_OK);
    lv_deinit();
    puts("Status bar: text, binding, targeted redraws, lifetime and simulation driver passed");
    return EXIT_SUCCESS;
}
