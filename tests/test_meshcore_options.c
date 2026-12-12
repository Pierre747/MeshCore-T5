/* Options, application side: preferences (defaults, steps, text round
 * trip, hostile text), backups (round trip, nothing secret, bad files),
 * logbook (cleaning of secrets, ring, file), Bluetooth state machine
 * (simulated search, pairing, refusals, off and on, backend calls), and
 * the model's radio settings and contact purge with the simulator. */
#include "app/meshcore_seen.h"
#include "app/meshcore_backup.h"
#include "app/meshcore_bt.h"
#include "app/meshcore_logbook.h"
#include "app/meshcore_model.h"
#include "app/meshcore_prefs.h"
#include "app/meshcore_sim.h"
#include "app/meshcore_storage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(condition)                                                                                   \
    do {                                                                                                   \
        if (!(condition)) {                                                                                \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);                                \
            exit(EXIT_FAILURE);                                                                            \
        }                                                                                                  \
    } while (0)

static void test_prefs(void)
{
    meshcore_prefs_t p, q;
    meshcore_prefs_defaults(&p);
    CHECK(p.theme == MESHCORE_THEME_VIOLET && p.layout == MESHCORE_LAYOUT_AZERTY && p.language == MESHCORE_LANGUAGE_FR);
    CHECK(p.clock_24h && p.backlight == 80 && p.sleep_s == 0 && p.lock_s == 0 && !p.bluetooth && p.update_check);
    CHECK(strcmp(meshcore_prefs_timezone(p.timezone)->id, "Europe/Paris") == 0 && meshcore_prefs_timezone_count() >= 8);
    CHECK(meshcore_prefs_timezone(99) == NULL);
    /* Steps. */
    /* Automatic advert: off, 1, 3, 6, 12, 24 h. */
    CHECK(meshcore_prefs_advert_step(0, 1) == 60 && meshcore_prefs_advert_step(1440, 1) == 1440 &&
          meshcore_prefs_advert_step(60, -1) == 0 && meshcore_prefs_advert_step(200, 0) == 180);
    CHECK(meshcore_prefs_sleep_step(0, 1) == 30 && meshcore_prefs_sleep_step(600, 1) == 600 && meshcore_prefs_sleep_step(45, 0) == 30);
    CHECK(meshcore_prefs_lock_step(300, -1) == 60 && meshcore_prefs_lock_step(0, -1) == 0);
    /* Screensaver (0.8.2): on, then the screen off after 10 min. */
    CHECK(p.screensaver && p.screen_off_s == 600);
    CHECK(meshcore_prefs_screen_off_step(600, 1) == 1800 && meshcore_prefs_screen_off_step(3600, 1) == 3600 &&
          meshcore_prefs_screen_off_step(60, -1) == 0 && meshcore_prefs_screen_off_step(400, 0) == 300);
    char t[24];
    meshcore_prefs_duration_text(0, t, sizeof(t));
    CHECK(strcmp(t, "jamais") == 0);
    meshcore_prefs_duration_text(120, t, sizeof(t));
    CHECK(strcmp(t, "2 min") == 0);
    /* Round trip. */
    p.theme = MESHCORE_THEME_NIGHT;
    p.layout = MESHCORE_LAYOUT_QWERTZ;
    p.language = MESHCORE_LANGUAGE_EN;
    p.clock_24h = false;
    p.timezone = 7;
    p.backlight = 35;
    p.sleep_s = 120;
    p.lock_s = 300;
    p.bluetooth = true;
    p.volume = 30;
    p.dnd = true;
    p.advert_every_min = 360;
    p.advert_position = MESHCORE_ADVERT_POSITION_APPROX;
    p.new_contact_alert = false;
    p.screensaver = false;
    p.screen_off_s = 1800;
    p.ui_scale = 125;
    char text[1024];
    CHECK(meshcore_prefs_write(&p, text, sizeof(text)) > 0);
    meshcore_prefs_defaults(&q);
    CHECK(meshcore_prefs_read(&q, text) == 22);
    CHECK(memcmp(&p, &q, sizeof(p)) == 0);
    CHECK(meshcore_prefs_write(&p, text, 20) == 0 && text[0] == '\0'); /* does not fit */
    /* Hostile or odd text: ignored line by line, values clamped. */
    meshcore_prefs_defaults(&q);
    CHECK(meshcore_prefs_read(&q, "theme=pink\nbacklight=500\nbacklight=3\nsleep=45\nvolume=-1\nkeyboard=dvorak\n"
                                  "timezone=Mars/Olympus\nbluetooth=yes\n# comment\n=\nlanguage=en\r\nnope\n") == 3);
    CHECK(q.theme == MESHCORE_THEME_VIOLET && q.backlight == 10 && q.sleep_s == 30 && q.layout == MESHCORE_LAYOUT_AZERTY);
    CHECK(q.language == MESHCORE_LANGUAGE_EN && !q.bluetooth && q.volume == 60);
    meshcore_prefs_defaults(&q);
    CHECK(meshcore_prefs_read(&q, "screen_off=99999\nscreensaver=2\n") == 0 && q.screen_off_s == 600 && q.screensaver);
    CHECK(meshcore_prefs_read(&q, "screen_off=2000\nscreensaver=0\n") == 2 && q.screen_off_s == 1800 && !q.screensaver);
    /* Interface scale (0.9.0): 100 or 125 only. */
    meshcore_prefs_defaults(&q);
    CHECK(q.ui_scale == 100 && meshcore_prefs_read(&q, "ui_scale=150\n") == 0 && q.ui_scale == 100);
    CHECK(meshcore_prefs_read(&q, "ui_scale=125\n") == 1 && q.ui_scale == 125);
    char longline[400];
    memset(longline, 'a', sizeof(longline) - 1);
    longline[sizeof(longline) - 1] = '\0';
    CHECK(meshcore_prefs_read(&q, longline) == 0);
    CHECK(strcmp(meshcore_prefs_layout_name(MESHCORE_LAYOUT_QWERTY), "QWERTY") == 0);
    CHECK(strcmp(meshcore_prefs_theme_name(MESHCORE_THEME_NIGHT), "Vision nocturne") == 0);
}

/* Nodes already announced (0.8.2): kept on the card, read back, bounded. */
static void test_seen(const char *dir)
{
    char path[256];
    meshcore_seen_reset();
    meshcore_seen_set_storage(dir);
    CHECK(meshcore_seen_count() == 0);
    const uint8_t a[MESHCORE_MODEL_KEY_PREFIX] = {0xF5, 0x94, 0x60, 1, 2, 3}, b[MESHCORE_MODEL_KEY_PREFIX] = {9};
    CHECK(!meshcore_seen_check_and_add(a) && meshcore_seen_check_and_add(a) && !meshcore_seen_check_and_add(b));
    CHECK(meshcore_seen_check_and_add(NULL) && meshcore_seen_count() == 2);
    snprintf(path, sizeof(path), "%s/core5/config/seen_nodes.txt", dir);
    uint8_t text[64];
    size_t size = 0;
    CHECK(meshcore_storage_read(path, text, sizeof(text) - 1, &size));
    text[size] = '\0';
    CHECK(strcmp((const char *)text, "f59460010203\n090000000000\n") == 0);
    /* A restart: read back. Odd lines skipped. */
    meshcore_seen_reset();
    meshcore_seen_set_storage(dir);
    CHECK(meshcore_seen_count() == 2 && meshcore_seen_check_and_add(a) && meshcore_seen_check_and_add(b));
    const char *odd = "zz9460010203\nF59460010204\r\n123\n\n";
    CHECK(meshcore_storage_write_atomic(path, odd, strlen(odd)));
    meshcore_seen_reset();
    meshcore_seen_set_storage(dir);
    CHECK(meshcore_seen_count() == 1 && !meshcore_seen_check_and_add(a));
    /* Full: the oldest goes. */
    meshcore_seen_reset();
    meshcore_seen_set_storage(NULL); /* memory only */
    uint8_t k[MESHCORE_MODEL_KEY_PREFIX] = {0};
    for (unsigned int i = 0; i < MESHCORE_SEEN_MAX + 1U; ++i) {
        k[0] = (uint8_t)i;
        k[1] = (uint8_t)(i >> 8);
        CHECK(!meshcore_seen_check_and_add(k));
    }
    CHECK(meshcore_seen_count() == MESHCORE_SEEN_MAX);
    k[0] = 0;
    k[1] = 0;
    CHECK(!meshcore_seen_check_and_add(k)); /* the first one went */
    meshcore_seen_reset();
}

static void test_backup(const char *dir)
{
    meshcore_backup_t b, r;
    memset(&b, 0, sizeof(b));
    meshcore_prefs_defaults(&b.prefs);
    b.prefs.backlight = 55;
    meshcore_map_config_defaults(&b.map);
    b.map.fixed_set = true;
    b.map.fixed = (meshcore_geo_point_t){44.4985, 0.166};
    snprintf(b.map.basemap, sizeof(b.map.basemap), "carto/dark_all");
    b.map.gps_enabled = false;
    b.has_autoadd = true;
    b.autoadd = (meshcore_autoadd_t){true, MESHCORE_AUTOADD_REPEATER | MESHCORE_AUTOADD_SENSOR, 3};
    char text[MESHCORE_BACKUP_MAX];
    size_t n = meshcore_backup_compose(&b, text, sizeof(text));
    CHECK(n > 0 && strstr(text, "Aucune clé API") != NULL && strstr(text, "fixed=44.498500,0.166000") != NULL);
    CHECK(strstr(text, "key") == NULL || strstr(text, "key=") == NULL); /* no key field at all */
    memset(&r, 0, sizeof(r));
    meshcore_prefs_defaults(&r.prefs);
    meshcore_map_config_defaults(&r.map);
    unsigned int sections = 0;
    CHECK(meshcore_backup_parse(text, &r, &sections) && sections == 3);
    CHECK(r.prefs.backlight == 55 && strcmp(r.map.basemap, "carto/dark_all") == 0 && !r.map.gps_enabled);
    CHECK(r.map.fixed_set && r.map.fixed.latitude == 44.4985 && r.map.fixed.longitude == 0.166);
    CHECK(r.has_autoadd && r.autoadd.manual && r.autoadd.config == (MESHCORE_AUTOADD_REPEATER | MESHCORE_AUTOADD_SENSOR) &&
          r.autoadd.max_hops == 3);
    /* Not a backup; hostile values kept out. */
    CHECK(!meshcore_backup_parse("theme=night\n", &r, NULL));
    meshcore_backup_t h;
    memset(&h, 0, sizeof(h));
    meshcore_prefs_defaults(&h.prefs);
    meshcore_map_config_defaults(&h.map);
    CHECK(meshcore_backup_parse("# CORE5 sauvegarde v1\n[map]\nbasemap=../../etc\"x\nfixed=95,1\n"
                                "zoom_max=99\n[mesh]\nautoadd_config=255\nautoadd_max_hops=99\n",
                                &h, &sections));
    CHECK(strcmp(h.map.basemap, "") == 0 && !h.map.fixed_set && h.map.zoom_max <= 19 && !h.has_autoadd);
    /* Paths. */
    char path[300];
    CHECK(!meshcore_backup_latest_path(dir, path, sizeof(path)));
    CHECK(meshcore_backup_next_path(dir, path, sizeof(path)) && strstr(path, "core5-sauvegarde-001.txt") != NULL);
    CHECK(meshcore_storage_write_atomic(path, text, n));
    CHECK(meshcore_backup_next_path(dir, path, sizeof(path)) && strstr(path, "-002.txt") != NULL);
    CHECK(meshcore_backup_latest_path(dir, path, sizeof(path)) && strstr(path, "-001.txt") != NULL);
}

static uint32_t fake_uptime(void) { return 12345; }

static void test_logbook(const char *dir)
{
    meshcore_logbook_clear();
    meshcore_logbook_set_clock(fake_uptime);
    meshcore_logbook_add("carte", "GET /v1/tile/x.png?apiKey=6dc7fb95a3b246cf&z=3 password=hunter2 psk=AAAA key=ZZZZ");
    char line[MESHCORE_LOGBOOK_LINE_SIZE];
    CHECK(meshcore_logbook_count() == 1 && meshcore_logbook_line(0, line, sizeof(line)));
    CHECK(strstr(line, "6dc7fb95") == NULL && strstr(line, "hunter2") == NULL && strstr(line, "AAAA") == NULL &&
          strstr(line, "ZZZZ") == NULL);
    CHECK(strstr(line, "apiKey=…") != NULL && strstr(line, "[     12.345] carte:") == line);
    meshcore_logbook_add("x", "monkey=banana\tline\nbreak"); /* "key" inside a word is not a key; controls go */
    CHECK(meshcore_logbook_line(1, line, sizeof(line)) && strstr(line, "monkey=banana line break") != NULL);
    for (int i = 0; i < MESHCORE_LOGBOOK_LINES + 10; ++i) {
        char t[32];
        snprintf(t, sizeof(t), "ligne %d", i);
        meshcore_logbook_add("test", t);
    }
    CHECK(meshcore_logbook_count() == MESHCORE_LOGBOOK_LINES);
    CHECK(meshcore_logbook_line(0, line, sizeof(line)) && strstr(line, "ligne 10") != NULL); /* the oldest went */
    CHECK(!meshcore_logbook_line(MESHCORE_LOGBOOK_LINES, line, sizeof(line)));
    char path[300];
    snprintf(path, sizeof(path), "%s/journal.txt", dir);
    CHECK(meshcore_logbook_write(path, "CORE5 0.3.0\nWi-Fi : password=secret123"));
    static uint8_t file[MESHCORE_LOGBOOK_LINES * MESHCORE_LOGBOOK_LINE_SIZE + 8192];
    size_t size = 0;
    CHECK(meshcore_storage_read(path, file, sizeof(file) - 1, &size) && size > 0);
    file[size] = '\0';
    CHECK(strstr((char *)file, "CORE5 0.3.0") != NULL && strstr((char *)file, "secret123") == NULL);
    CHECK(strstr((char *)file, "ligne 265") != NULL);
    meshcore_logbook_clear();
    CHECK(meshcore_logbook_count() == 0);
    meshcore_logbook_set_clock(NULL);
}

static void test_bluetooth(void)
{
    meshcore_bt_t bt;
    meshcore_bt_init(&bt, true);
    uint32_t now = 1000;
    CHECK(!meshcore_bt_scan(&bt, now)); /* off */
    meshcore_bt_set_enabled(&bt, true, now);
    CHECK(bt.enabled && meshcore_bt_scan(&bt, now) && bt.scanning);
    for (int i = 0; i < 60; ++i)
        meshcore_bt_advance(&bt, now += 100);
    CHECK(!bt.scanning && bt.found_count == 4 && strstr(bt.message, "4 appareils") != NULL);
    /* The speaker is refused, a keyboard and a mouse pair. */
    size_t speaker = 3, keyboard = 0, mouse = 1;
    CHECK(bt.found[speaker].kind == MESHCORE_BT_OTHER && !meshcore_bt_pair(&bt, speaker, now));
    CHECK(bt.found[speaker].state == MESHCORE_BT_REFUSED);
    CHECK(meshcore_bt_pair(&bt, keyboard, now) && !meshcore_bt_pair(&bt, mouse, now)); /* one at a time */
    CHECK(bt.found[keyboard].state == MESHCORE_BT_PAIRING);
    for (int i = 0; i < 15; ++i)
        meshcore_bt_advance(&bt, now += 100);
    CHECK(bt.paired_count == 1 && bt.paired[0].state == MESHCORE_BT_CONNECTED);
    CHECK(meshcore_bt_pair(&bt, mouse, now));
    for (int i = 0; i < 15; ++i)
        meshcore_bt_advance(&bt, now += 100);
    CHECK(meshcore_bt_connected(&bt, MESHCORE_BT_KEYBOARD) == 1 && meshcore_bt_connected(&bt, MESHCORE_BT_MOUSE) == 1);
    CHECK(!meshcore_bt_pair(&bt, keyboard, now)); /* already paired */
    /* Off: disconnected, kept; on: they come back. */
    meshcore_bt_set_enabled(&bt, false, now);
    CHECK(bt.paired_count == 2 && meshcore_bt_connected(&bt, MESHCORE_BT_MOUSE) == 0 && bt.found_count == 0);
    CHECK(!meshcore_bt_advance(&bt, now += 5000));
    meshcore_bt_set_enabled(&bt, true, now);
    for (int i = 0; i < 10; ++i)
        meshcore_bt_advance(&bt, now += 100);
    CHECK(meshcore_bt_connected(&bt, MESHCORE_BT_MOUSE) == 1);
    CHECK(meshcore_bt_forget(&bt, 0) && bt.paired_count == 1 && !meshcore_bt_forget(&bt, 5));
    /* Backend calls: bad names and addresses refused; a failed pairing. */
    meshcore_bt_t hw;
    meshcore_bt_init(&hw, false);
    meshcore_bt_set_enabled(&hw, true, 0);
    meshcore_bt_scan(&hw, 0);
    CHECK(!meshcore_bt_found(&hw, "", "AA:BB:CC:DD:EE:FF", MESHCORE_BT_KEYBOARD, -40));
    CHECK(!meshcore_bt_found(&hw, "Kbd", "AA:BB:CC:DD:EE", MESHCORE_BT_KEYBOARD, -40));
    CHECK(!meshcore_bt_found(&hw, "K\x01", "AA:BB:CC:DD:EE:FF", MESHCORE_BT_KEYBOARD, -40));
    CHECK(meshcore_bt_found(&hw, "Kbd", "AA:BB:CC:DD:EE:FF", MESHCORE_BT_KEYBOARD, 30) && hw.found[0].rssi == 0);
    CHECK(meshcore_bt_pair(&hw, 0, 0) && meshcore_bt_pair_result(&hw, "AA:BB:CC:DD:EE:FF", false));
    CHECK(hw.paired_count == 0 && hw.found[0].state == MESHCORE_BT_REFUSED);
    CHECK(!meshcore_bt_pair_result(&hw, "AA:BB:CC:DD:EE:FF", true)); /* nothing pending */
    for (int i = 0; i < 60; ++i)
        meshcore_bt_advance(&hw, (uint32_t)i * 100U);
    CHECK(!hw.scanning && hw.found_count == 1); /* no simulated device on the hardware path */
}

static void test_model_radio_and_purge(void)
{
    static meshcore_model_t model;
    static meshcore_sim_t sim;
    CHECK(meshcore_sim_start(&sim, &model, MESHCORE_SIM_NORMAL, 3));
    for (int i = 0; i < 400; ++i)
        meshcore_sim_advance(&sim, 50);
    const meshcore_radio_config_t *before = meshcore_model_radio(&model);
    CHECK(before != NULL);
    meshcore_radio_config_t r = *before;
    r.spreading_factor = 11;
    r.bandwidth_hz = 250000;
    r.has_tx_power = true;
    r.tx_power_dbm = 14;
    meshcore_radio_config_t bad = r;
    bad.spreading_factor = 13;
    CHECK(!meshcore_model_request_radio(&model, &bad));
    CHECK(meshcore_model_request_radio(&model, &r) && !meshcore_model_request_radio(&model, &r)); /* one at a time */
    CHECK(meshcore_model_radio_state(&model) == MESHCORE_ACTION_QUEUED);
    for (int i = 0; i < 20; ++i)
        meshcore_sim_advance(&sim, 50);
    CHECK(meshcore_model_radio_state(&model) == MESHCORE_ACTION_IDLE);
    CHECK(meshcore_model_radio(&model)->spreading_factor == 11 && meshcore_model_radio(&model)->bandwidth_hz == 250000);
    /* Purge: contacts not heard for a long time, none with a conversation. */
    uint32_t now = model.now_ms;
    size_t all = meshcore_model_node_count(&model);
    size_t old = meshcore_model_purge_count(&model, 1, now);
    CHECK(all > 0 && old > 0 && old <= all);
    CHECK(meshcore_model_purge_count(&model, 0xFFFFFFFFU, now) == 0 && !meshcore_model_request_purge(&model, 0xFFFFFFFFU, now));
    bool had[64] = {false};
    size_t conversations = meshcore_model_conversation_count(&model);
    for (size_t i = 0; i < conversations && i < 64; ++i) {
        const meshcore_conversation_t *c = meshcore_model_conversation(&model, i);
        for (size_t n = 0; c->type != MESHCORE_CONVERSATION_CHANNEL && n < meshcore_model_node_count(&model); ++n)
            had[i] = had[i] || memcmp(meshcore_model_node(&model, n)->key, c->key, MESHCORE_MODEL_KEY_PREFIX) == 0;
    }
    CHECK(meshcore_model_request_purge(&model, 1, now) && meshcore_model_purge_state(&model) == MESHCORE_ACTION_QUEUED);
    for (int i = 0; i < 20; ++i)
        meshcore_sim_advance(&sim, 50);
    CHECK(meshcore_model_purge_state(&model) == MESHCORE_ACTION_IDLE);
    CHECK(meshcore_model_node_count(&model) <= all - old + 2); /* a few may have been heard again meanwhile */
    for (size_t i = 0; i < conversations && i < 64; ++i) {
        const meshcore_conversation_t *c = meshcore_model_conversation(&model, i);
        bool found = false;
        for (size_t n = 0; had[i] && n < meshcore_model_node_count(&model); ++n)
            found = found || memcmp(meshcore_model_node(&model, n)->key, c->key, MESHCORE_MODEL_KEY_PREFIX) == 0;
        CHECK(!had[i] || found); /* contacts of conversations kept */
    }
}

int main(void)
{
    char dir[] = "/tmp/meshcore-options-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    test_prefs();
    test_backup(dir);
    test_seen(dir);
    test_logbook(dir);
    test_bluetooth();
    test_model_radio_and_purge();
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    CHECK(system(cmd) == 0);
    puts("Options (app): preferences, backups, logbook, Bluetooth, radio settings and contact purge passed");
    return EXIT_SUCCESS;
}
