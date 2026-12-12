/* CORE5 on the M5Stack Tab5 (beta).
 *
 * The same screens as the simulator (src/ui, src/app) on the real panel and
 * touch, with real data only: the mesh comes from the Unit C6L on the Grove
 * port (MeshCore companion protocol, tab5_mesh); no Wi-Fi yet (the Tab5's
 * ESP32-C6 is not used). Also real: screen, touch, backlight, microSD
 * (Options, backups, logs, map tiles already on the card), and the GPS
 * module on the M5-Bus.
 *
 * Everything LVGL runs in this task (app_main), the C6L link included; the
 * GPS task only feeds the receiver, read by the screens through
 * meshcore_gps_link. */
#include "tab5_board.h"
#include "app/meshcore_attr.h"
#include "tab5_display.h"
#include "tab5_gps.h"
#include "tab5_mesh.h"
#include "tab5_power.h"
#include "tab5_wifi.h"
#include "tab5_secrets.h"
#include "app/meshcore_keys_file.h"
#include "tab5_romlog.h"
#include "tab5_camera.h"
#include "tab5_audio.h"
#include "app/meshcore_keys.h"
#include "app/meshcore_logbook.h"
#include "app/meshcore_model.h"
#include "app/meshcore_prefs.h"
#include "app/meshcore_storage.h"
#include "app/meshcore_version.h"
#include "ui/meshcore_device.h"
#include "ui/meshcore_gps_link.h"
#include "ui/meshcore_map.h"
#include "ui/meshcore_motion.h"
#include "ui/meshcore_navigation.h"
#include "app/meshcore_trace.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_heap_task_info.h"
#include "esp_pthread.h"
#include "esp_system.h"
#include <stdio.h>
#include "lvgl/lvgl.h"
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

static const char *TAG = "core5";
#define SD_MOUNT "/sdcard"
#define VALID_EPOCH 1735689600LL /* 2025-01-01: before it, the clock was never set */

static bool time_set; /* the system clock holds a real time */

static uint32_t uptime_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void log_line(lv_log_level_t level, const char *line)
{
    char clean[192];
    size_t n = strlen(line);
    if (n >= sizeof(clean))
        n = sizeof(clean) - 1;
    memcpy(clean, line, n);
    while (n > 0 && (clean[n - 1] == '\n' || clean[n - 1] == '\r'))
        --n;
    clean[n] = '\0';
    if (level >= LV_LOG_LEVEL_ERROR)
        ESP_LOGE("lvgl", "%s", clean);
    else
        ESP_LOGW("lvgl", "%s", clean);
    meshcore_logbook_add("lvgl", clean);
}

/* The status bar clock follows the system clock (set by the GPS or by hand). */
static meshcore_model_t *clock_model;
static void follow_clock(void)
{
    if (clock_model == NULL || !time_set)
        return;
    time_t now = time(NULL);
    struct tm local;
    if (localtime_r(&now, &local) == NULL)
        return;
    meshcore_device_status_t d = *meshcore_model_device(clock_model);
    d.has_clock = true;
    d.hour = (uint8_t)local.tm_hour;
    d.minute = (uint8_t)local.tm_min;
    meshcore_model_set_device(clock_model, &d);
}

/* Options > Horloge et heure: the zone always; a time set by hand when the
 * time is not automatic (then the GPS does not move it). */
/* ---- Secrets on the microSD (map keys here, Wi-Fi in tab5_wifi.c) ---------- */
#define KEYS_FILE SD_MOUNT "/core5/keys.bin"
static meshcore_keys_memory_t key_memory;
static meshcore_keys_file_t key_file;
static meshcore_keys_t map_keys;
static bool keys_on_card;

static void keys_file_read(void)
{
    const meshcore_wifi_cipher_t cipher = tab5_secrets_cipher("C5KY");
    switch (meshcore_keys_file_open(&key_file, KEYS_FILE, &cipher)) {
    case MESHCORE_KEYS_FILE_EMPTY:
        ESP_LOGI(TAG, "map keys: on the microSD (core5/keys.bin), none yet");
        break;
    case MESHCORE_KEYS_FILE_READ:
        ESP_LOGI(TAG, "map keys: %u read from the microSD", meshcore_keys_file_count(&key_file));
        if (tab5_secrets_legacy_opened())
            (void)meshcore_keys_file_resave(&key_file);
        break;
    case MESHCORE_KEYS_FILE_REFUSED:
        ESP_LOGW(TAG, "map keys: core5/keys.bin not readable with this Tab5's key (another Tab5, or damaged); "
                      "kept until a key is saved");
        break;
    }
}

static meshcore_key_backend_t map_keys_backend(bool card)
{
    keys_on_card = card && tab5_secrets_ready();
    if (!keys_on_card) {
        ESP_LOGW(TAG, "map keys: %s, kept in RAM until restart", card ? "no key for the microSD" : "no microSD");
        return meshcore_keys_memory_backend(&key_memory);
    }
    keys_file_read();
    return meshcore_keys_file_backend(&key_file);
}

/* Options > Outils > Données de la microSD. */
static bool card_secrets(meshcore_card_secrets_t *out)
{
    memset(out, 0, sizeof(*out));
    out->card = keys_on_card;
    out->keys = meshcore_keys_file_count(&key_file);
    out->keys_readable = key_file.state != MESHCORE_KEYS_FILE_REFUSED;
    bool wifi_readable = false;
    int networks = tab5_wifi_card_networks(&wifi_readable);
    out->wifi_known = networks >= 0;
    out->wifi_networks = networks > 0 ? (unsigned int)networks : 0;
    out->wifi_readable = wifi_readable;
    return keys_on_card;
}

static bool card_recover(meshcore_card_secrets_t *out)
{
    if (keys_on_card) {
        keys_file_read();
        meshcore_key_backend_t b = meshcore_keys_file_backend(&key_file);
        meshcore_keys_deinit(&map_keys);
        meshcore_keys_init(&map_keys, &b, false);
        meshcore_map_keys_changed();
    }
    bool wifi = tab5_wifi_card_reload();
    ESP_LOGI(TAG, "microSD secrets read again: %u map key(s), Wi-Fi %s", meshcore_keys_file_count(&key_file),
             wifi ? "read" : "not read");
    return card_secrets(out);
}

static void apply_time(bool automatic, const char *zone, int hour, int minute)
{
    if (zone != NULL && zone[0] != '\0') {
        setenv("TZ", zone, 1);
        tzset();
    }
    if (!automatic) {
        time_t now = time(NULL);
        struct tm local;
        localtime_r(&now, &local);
        if (!time_set) { /* a date as good as any: the GPS or the user gives a real one */
            local.tm_year = 2026 - 1900;
            local.tm_mon = 0;
            local.tm_mday = 1;
        }
        local.tm_hour = hour;
        local.tm_min = minute;
        local.tm_sec = 0;
        local.tm_isdst = -1;
        struct timeval tv = {.tv_sec = mktime(&local), .tv_usec = 0};
        settimeofday(&tv, NULL);
        time_set = true;
    }
    follow_clock();
}

/* UTC from the GPS module, at most once a minute. */
static void gps_time(int64_t epoch)
{
    if (epoch < VALID_EPOCH || !meshcore_device_prefs()->time_auto)
        return;
    struct timeval tv = {.tv_sec = (time_t)epoch, .tv_usec = 0};
    settimeofday(&tv, NULL);
    /* The radio gets real time only, never a time set by hand. The first GPS
     * time also sets the C6L's clock (it has no GPS and, without Wi-Fi, no
     * other source); later ones only keep the Tab5's reference (0.8.0). */
    if (!time_set) {
        tab5_mesh_sync_clock(epoch);
        ESP_LOGI(TAG, "time from the GPS module: Tab5 set, C6L asked");
    } else {
        tab5_mesh_set_time(epoch);
    }
    time_set = true;
    follow_clock();
}

/* UTC from the network (NTP, after each Wi-Fi connection): the Tab5's
 * clock and the C6L's, unless the user sets the time by hand. */
static void network_time(int64_t epoch)
{
    if (epoch < VALID_EPOCH || !meshcore_device_prefs()->time_auto) {
        ESP_LOGI(TAG, "network time not applied (time set by hand)");
        return;
    }
    struct timeval tv = {.tv_sec = (time_t)epoch, .tv_usec = 0};
    settimeofday(&tv, NULL);
    tab5_mesh_sync_clock(epoch);
    ESP_LOGI(TAG, "time from the network (NTP): Tab5 set, C6L asked");
    time_set = true;
    follow_clock();
}

static void clock_tick(lv_timer_t *t)
{
    (void)t;
    follow_clock();
}

static void backlight(unsigned int percent) { tab5_board_backlight(percent); }

static bool play_sound(meshcore_sound_t sound, unsigned int volume) { return tab5_audio_play(sound, volume); }

/* Free space on the microSD (FAT has no statvfs here). */
static uint64_t card_free(const char *path)
{
    (void)path;
    uint64_t total = 0, free_bytes = 0;
    return esp_vfs_fat_info(SD_MOUNT, &total, &free_bytes) == ESP_OK ? free_bytes : 0;
}

static void halt(const char *why)
{
    ESP_LOGE(TAG, "%s", why);
    for (;;)
        vTaskDelay(pdMS_TO_TICKS(1000));
}

/* Why the chip started: a crash or a brown-out shows here after the fact. */
static const char *reset_reason(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "software restart";
    case ESP_RST_PANIC: return "CRASH (panic) - the previous run ended on an error";
    case ESP_RST_INT_WDT: return "CRASH (interrupt watchdog)";
    case ESP_RST_TASK_WDT: return "CRASH (task watchdog)";
    case ESP_RST_WDT: return "CRASH (watchdog)";
    case ESP_RST_BROWNOUT: return "BROWN-OUT (supply voltage dropped)";
    case ESP_RST_DEEPSLEEP: return "wake from deep sleep";
    case ESP_RST_EXT: return "reset pin";
    case ESP_RST_USB: return "USB";
    case ESP_RST_JTAG: return "JTAG";
    default: return "other";
    }
}

/* CPU share of the busiest tasks since the last call (FreeRTOS run-time
 * stats): a task that hogs a core shows here. */
static void log_tasks(void)
{
#if CONFIG_FREERTOS_USE_TRACE_FACILITY && CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    enum { MAX_TASKS = 32 };
    static TaskStatus_t now[MAX_TASKS];
    static struct { TaskHandle_t handle; configRUN_TIME_COUNTER_TYPE runtime; } last[MAX_TASKS];
    static unsigned int last_count;
    static configRUN_TIME_COUNTER_TYPE last_total;
    configRUN_TIME_COUNTER_TYPE total = 0;
    UBaseType_t n = uxTaskGetSystemState(now, MAX_TASKS, &total);
    configRUN_TIME_COUNTER_TYPE span = total - last_total;
    char line[200];
    int used = 0;
    if (last_total != 0 && span != 0) {
        /* the five busiest, CPU % of one core (two cores: up to 200 %) */
        bool shown[MAX_TASKS] = {false};
        for (int k = 0; k < 5; ++k) {
            int best = -1;
            configRUN_TIME_COUNTER_TYPE best_delta = 0;
            for (UBaseType_t i = 0; i < n; ++i) {
                configRUN_TIME_COUNTER_TYPE before = 0;
                for (unsigned int j = 0; j < last_count; ++j)
                    if (last[j].handle == now[i].xHandle)
                        before = last[j].runtime;
                /* A task ended and a new one took its handle (pthread of
                 * the network: "pthread 42936 %" in 0.5.3): count from 0. */
                configRUN_TIME_COUNTER_TYPE delta =
                    now[i].ulRunTimeCounter >= before ? now[i].ulRunTimeCounter - before : now[i].ulRunTimeCounter;
                if (delta > span)
                    delta = span;
                if (!shown[i] && (best < 0 || delta > best_delta)) {
                    best = (int)i;
                    best_delta = delta;
                }
            }
            if (best < 0)
                break;
            shown[best] = true;
            used += snprintf(line + used, sizeof(line) - (size_t)used, "%s%s %u%%", k ? ", " : "",
                             now[best].pcTaskName, (unsigned)((uint64_t)best_delta * 100 / span));
            if (used >= (int)sizeof(line))
                break;
        }
        ESP_LOGI(TAG, "tasks: %s", line);
    }
    last_count = 0;
    for (UBaseType_t i = 0; i < n && i < MAX_TASKS; ++i) {
        last[i].handle = now[i].xHandle;
        last[i].runtime = now[i].ulRunTimeCounter;
        last_count = (unsigned int)i + 1;
    }
    last_total = total;
#endif
}

/* Who holds the internal RAM (0.9.2): the 0.9.1 log ended at 54 KB free
 * after browsing the map, the map's downloads stopped for want of DMA RAM,
 * and nothing said which task kept it. Told when the free internal RAM is
 * under 90 KB, at most every 30 s: the five tasks holding the most. */
#if CONFIG_HEAP_TASK_TRACKING
static void log_ram_holders(void)
{
    enum { MAX_TOTALS = 40, MAX_TASKS = 40 };
    static heap_task_totals_t totals[MAX_TOTALS] MESHCORE_PSRAM_BSS;
    static TaskStatus_t tasks[MAX_TASKS] MESHCORE_PSRAM_BSS;
    static int64_t told;
    size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    int64_t now = esp_timer_get_time();
    if (free_internal >= 90U * 1024U || (told != 0 && now - told < 30000000))
        return;
    told = now;
    size_t count = 0;
    heap_task_info_params_t p = {0};
    p.caps[0] = MALLOC_CAP_INTERNAL;
    p.mask[0] = MALLOC_CAP_INTERNAL;
    p.totals = totals;
    p.num_totals = &count;
    p.max_totals = MAX_TOTALS;
    heap_caps_get_per_task_info(&p);
    UBaseType_t alive = uxTaskGetSystemState(tasks, MAX_TASKS, NULL);
    char line[256];
    int used = snprintf(line, sizeof(line), "%u KB free, held by", (unsigned)(free_internal / 1024U));
    bool shown[MAX_TOTALS] = {false};
    for (int k = 0; k < 6; ++k) {
        int best = -1;
        for (size_t i = 0; i < count; ++i)
            if (!shown[i] && totals[i].size[0] > 0 && (best < 0 || totals[i].size[0] > totals[best].size[0]))
                best = (int)i;
        if (best < 0)
            break;
        shown[best] = true;
        const char *name = totals[best].task == NULL ? "(start-up)" : "(ended task)";
        for (UBaseType_t t = 0; t < alive; ++t)
            if (tasks[t].xHandle == totals[best].task)
                name = tasks[t].pcTaskName;
        used += snprintf(line + used, sizeof(line) - (size_t)used, "%s %s %u KB (%u blocks)", k ? "," : "", name,
                         (unsigned)(totals[best].size[0] / 1024U), (unsigned)totals[best].count[0]);
        if (used >= (int)sizeof(line))
            break;
    }
    ESP_LOGW(TAG, "internal RAM: %s", line);
}
#else
static void log_ram_holders(void) {}
#endif

/* Notices of the portable code (settings read or saved...) in the log. */
static void notice_to_log(const char *area, const char *message)
{
    ESP_LOGI("core5", "%s: %s", area, message);
}

void app_main(void)
{
    meshcore_notice_set_sink(notice_to_log);
    tab5_romlog_start(); /* ROM messages (display underruns) into the USB log too */
    /* 0.9.2: the screen before the background work. This task runs LVGL;
     * it was at priority 1 under the map's download and decoding threads
     * (pthreads at 5): while tiles came, the screen waited (0.9.1 log:
     * pthreads 42 % and 30 %, about 2 images a second). Now LVGL runs at 3
     * (as its drawing threads), and the threads this task starts (tiles,
     * downloads, checks) at 2, their stacks in PSRAM: 24 KB of internal RAM
     * each given back (they never touch the flash). */
    vTaskPrioritySet(NULL, 3);
    esp_pthread_cfg_t threads = esp_pthread_get_default_config();
    threads.prio = 2;
    threads.stack_alloc_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    threads.inherit_cfg = false;
    if (esp_pthread_set_cfg(&threads) != ESP_OK)
        ESP_LOGW(TAG, "background threads: default settings kept");
    ESP_LOGI(TAG, "CORE5 %s, bêta (MeshCore par le Unit C6L, Wi-Fi par l'ESP32-C6)", MESHCORE_CORE5_VERSION);
    ESP_LOGI(TAG, "start: %s", reset_reason());
    if (tab5_board_init() != ESP_OK)
        halt("board: I2C, I/O expanders or screen not found");
    esp_lcd_panel_handle_t panel = NULL;
    esp_lcd_touch_handle_t touch = NULL;
    if (tab5_board_display(&panel) != ESP_OK)
        halt("screen: the panel did not start");
    if (tab5_board_touch(&touch) != ESP_OK) {
        ESP_LOGW(TAG, "touch: not started, the screen will not answer fingers");
        touch = NULL;
    }
    /* The ESP32-C6 (Wi-Fi) powered from the start, as M5Stack's firmware
     * does: it has booted long before ESP-Hosted looks for it. */
    if (tab5_board_wifi_power(true) != ESP_OK)
        ESP_LOGW(TAG, "ESP32-C6 (Wi-Fi): could not be powered");
    bool card = tab5_board_sdcard(SD_MOUNT) == ESP_OK;

    lv_init();
    lv_tick_set_cb(uptime_ms);
    lv_log_register_print_cb(log_line);
    meshcore_logbook_set_clock(uptime_ms);
    lv_display_t *display = tab5_display_start(panel, touch);
    if (display == NULL)
        halt("LVGL: no memory for the display");

    /* microSD: Options (core5/config/prefs.txt), backups, logs, map tiles. */
    if (card)
        meshcore_storage_set_free_hook(card_free);
    meshcore_map_set_storage(card ? SD_MOUNT : NULL);
    meshcore_device_set_storage(card ? SD_MOUNT : NULL);
    meshcore_device_set_backlight_hook(backlight); /* before attach: no black veil */
    /* Speaker (0.9.0): notification chimes; without it, silent banners. */
    if (tab5_audio_init() == ESP_OK)
        meshcore_device_set_sound_hook(play_sound);
    meshcore_device_attach(display);

    /* Map API keys: on the microSD, sealed with this chip's key
     * (core5/keys.bin, tab5_secrets.c), so they survive restarts and updates;
     * RAM only without a card. No pretend answers to key checks. */
    meshcore_key_backend_t key_backend = map_keys_backend(card);
    meshcore_keys_init(&map_keys, &key_backend, false);
    meshcore_map_set_keys(&map_keys);
    meshcore_device_set_card_secrets_hooks(card_secrets, card_recover);

    /* The moving Vector field repaints the whole screen 25 times a second:
     * too much for software rendering at 1280 x 720. Still on the Tab5; the
     * touch rings remain. */
    meshcore_motion_set_animated(false);

    /* Real data only: no simulated mesh on the Tab5. The model is filled by
     * the Unit C6L on the Grove port (tab5_mesh, started below); without it
     * the screens stay empty ("AUCUN MODULE") and nothing goes on air. */
    static meshcore_model_t model MESHCORE_PSRAM_BSS; /* about 46 KB */
    meshcore_model_init(&model);
    /* Wi-Fi off until the C6 answers (crossed out, not an unknown state
     * that looked like full signal); the Wi-Fi manager then takes over.
     * Started before the screens are built (0.6.10): waking the C6 takes
     * about 2 s of waiting in its own task, building the screens about 4 s;
     * the Wi-Fi manager itself starts with the first LVGL loop. */
    meshcore_model_set_wifi(&model, MESHCORE_WIFI_OFF, false, 0);
    if (tab5_wifi_start(&model) != ESP_OK)
        ESP_LOGW(TAG, "Wi-Fi: not started");

    lv_obj_t *navigation = meshcore_navigation_create(lv_screen_active());
    if (navigation == NULL)
        halt("screens: not enough memory");
    if (!meshcore_navigation_bind_model(navigation, &model))
        halt("model: could not bind the screens");
    meshcore_navigation_set_deferred(navigation, 100); /* one refresh per burst of radio frames */
    /* Battery: charging enabled, level and cable in the status bar. */
    if (tab5_power_start(&model) != ESP_OK)
        ESP_LOGW(TAG, "battery: power monitor not started, level unknown");
    clock_model = &model;
    meshcore_device_set_time_hook(apply_time);
    lv_timer_create(clock_tick, 30000, NULL);

    /* GPS module on the M5-Bus (5 V on since tab5_board_init). */
    meshcore_gps_link_set_hint("Vérifie le module : interrupteurs 2 et 7 sur ON, Tab5 RX = G7, TX = G6, "
                               "115 200 bauds, 5 V du M5-Bus.");
    meshcore_gps_link_set_time_hook(gps_time);
    tab5_wifi_set_time_hook(network_time);
    /* Front camera for the QR code scanner: set up on its first use. */
    if (tab5_camera_attach() != ESP_OK)
        ESP_LOGW(TAG, "camera: scanner hooks not set");
    if (tab5_gps_start() != ESP_OK)
        ESP_LOGW(TAG, "GPS: serial port not started");
    meshcore_gps_link_start();

    /* Unit C6L (MeshCore companion) on the Grove port: start-up check, then
     * contacts, channels, messages and the actions of the screens. */
    if (tab5_mesh_start(&model) != ESP_OK)
        ESP_LOGW(TAG, "C6L: Grove serial port not started");

    lv_refr_now(display); /* a first frame before the light comes on */
    tab5_board_backlight(meshcore_device_prefs()->backlight);
    ESP_LOGI(TAG, "ready: %s, microSD %s", tab5_board_screen_name(), card ? "mounted" : "absent");
    ESP_LOGI(TAG, "memory left: internal %u KB (largest block %u KB), PSRAM %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

    /* Every 10 s in the serial log: refreshes per second, pixels drawn, how
     * busy LVGL is, and the touch counters (beta measurements). */
    uint32_t window_start = uptime_ms(), busy_ms = 0;
    tab5_display_stats_t before;
    tab5_display_stats(&before);
    for (;;) {
        uint32_t t0 = uptime_ms();
        uint32_t wait = lv_timer_handler();
        tab5_romlog_drain();
        uint32_t t1 = uptime_ms();
        busy_ms += t1 - t0;
        if (t1 - window_start >= 10000) {
            tab5_display_stats_t st;
            tab5_display_stats(&st);
            uint32_t span = t1 - window_start;
            uint32_t frames = st.frames - before.frames;
            ESP_LOGI(TAG,
                     "perf: %u.%u frames/s, %u kpx/s, LVGL busy %u %% (refresh %u ms/s: layout %u, drawing %u, "
                     "turning %u; %u ms per frame), touch: %u presses, %u read errors, %u stuck, lost transfers %u",
                     (unsigned)(frames * 1000 / span), (unsigned)(frames * 10000 / span % 10),
                     (unsigned)((st.pixels - before.pixels) / span), (unsigned)(busy_ms * 100 / span),
                     (unsigned)((st.refresh_us - before.refresh_us) / span),
                     (unsigned)((st.layout_us - before.layout_us) / span),
                     (unsigned)((st.render_us - before.render_us) / span),
                     (unsigned)((st.flush_us - before.flush_us) / span),
                     (unsigned)(frames ? (st.refresh_us - before.refresh_us) / 1000 / frames : 0),
                     (unsigned)st.presses, (unsigned)st.touch_errors, (unsigned)st.touch_stuck,
                     (unsigned)st.lost);
            static unsigned int underruns_before;
            unsigned int underruns = tab5_romlog_underruns(true);
            if (underruns != underruns_before)
                ESP_LOGW(TAG, "display underruns: %u in 10 s (%u since start)", underruns - underruns_before,
                         underruns);
            underruns_before = underruns;
            char power[96];
            tab5_power_describe(power, sizeof(power));
            static uint32_t mesh_before;
            uint32_t mesh_us = tab5_mesh_busy_us();
            ESP_LOGI(TAG, "battery: %s; time in the loop: C6L link %u ms/s, touch reads %u ms/s", power,
                     (unsigned)((mesh_us - mesh_before) / span), (unsigned)((st.touch_us - before.touch_us) / span));
            mesh_before = mesh_us;
            /* Internal RAM: the microSD, the C6 link and TLS draw on it
             * (0.6.8: exhausted during tile downloads). */
            ESP_LOGI(TAG, "memory: internal %u KB free (lowest %u KB, largest block %u KB), PSRAM %u KB",
                     (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
                     (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
            uint32_t polls = st.int_polls - before.int_polls;
            if (polls > 0)
                ESP_LOGI(TAG, "touch INT: low in %u %% of polls; polls with a finger: %u with INT low, %u with INT high",
                         (unsigned)((st.int_low - before.int_low) * 100U / polls),
                         (unsigned)(st.touch_int_low - before.touch_int_low),
                         (unsigned)(st.touch_int_high - before.touch_int_high));
            log_tasks();
            log_ram_holders();
            before = st;
            busy_ms = 0;
            window_start = t1;
        }
        if (wait == LV_NO_TIMER_READY || wait > 33)
            wait = 33;
        vTaskDelay(pdMS_TO_TICKS(wait > 0 ? wait : 1));
    }
}
