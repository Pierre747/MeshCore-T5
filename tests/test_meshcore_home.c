#include "ui/meshcore_home.h"
#include "ui/meshcore_radar.h"
#include "ui/meshcore_typography.h"
#include "ui/meshcore_workspace.h"
#include "ui_test_helpers.h"
static uint32_t now;
static uint32_t clock_now(void) { return now; }
static void advance(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; ++i) {
        ++now;
        lv_timer_handler();
    }
}
static void check_layout(int32_t width, int32_t height)
{
    lv_display_t *d = lv_display_create(width, height);
    CHECK(d);
    lv_display_delete_refr_timer(d);
    lv_obj_t *parent = lv_display_get_screen_active(d);
    unsigned int timers = timer_count();
    for (unsigned int i = 0; i < 50; ++i) {
        lv_obj_t *home = meshcore_home_create(parent);
        CHECK(home);
        CHECK(timer_count() == timers + 3); /* radar, ANNONCER, radar plot (0.9.0) */
        lv_obj_t *title = find_text(home, "ACCUEIL");
        CHECK(title);
        CHECK(lv_obj_get_style_text_font(title, 0) == meshcore_typography_hero(width < 640));
        CHECK(lv_color_eq(lv_obj_get_style_text_color(title, 0), lv_color_hex(0xF3EFFF)));
        CHECK(find_text(home, "AUCUN MODULE"));
        if(width < 640) { /* compact cards: the full names */
            CHECK(find_text(home, "OPERATING FREQUENCY") && find_text(home, "SPREADING FACTOR"));
            CHECK(find_text(home, "CODING RATE") && find_text(home, "BANDWIDTH"));
        } else { /* the 32 px strip: the short names beside the values */
            CHECK(find_text(home, "FRÉQUENCE") && find_text(home, "SF") && find_text(home, "CR") && find_text(home, "BW"));
            CHECK(!find_text(home, "OPERATING FREQUENCY"));
        }
        if (width < 640 || width >= 1200) {
            CHECK(find_text(home, "RÉSEAU") && find_text(home, "NŒUDS ENTENDUS · 1 H") && find_text(home, "DERNIER SIGNAL"));
            CHECK(find_text(home, "MESSAGES NON LUS") && find_text(home, "DERNIÈRE ANNONCE") && !find_text(home, "LoRa / MESH"));
        } else { /* interface scale (0.9.0): short names, and none over its value */
            static const char *const short_rows[] = {"NŒUDS · 1 H", "SIGNAL", "NON LUS", "ANNONCE"};
            lv_obj_update_layout(home);
            for (size_t r = 0; r < 4; ++r) {
                lv_obj_t *name = find_text(home, short_rows[r]);
                CHECK(name != NULL);
                lv_obj_t *row = lv_obj_get_parent(name);
                lv_area_t na, va;
                lv_obj_get_coords(lv_obj_get_child(row, 0), &na);
                lv_obj_get_coords(lv_obj_get_child(row, 1), &va);
                CHECK(na.x2 < va.x1);
            }
        }
        lv_obj_t *radar = meshcore_home_get_radar(home);
        CHECK(radar);
        meshcore_radar_snapshot_t r;
        CHECK(meshcore_radar_snapshot(radar, &r) && r.node_count == 5 && !r.running);
        meshcore_home_set_active(home, true);
        advance(1300); /* four cards: the last sweep ends at 1280 ms */
        lv_obj_update_layout(home);
        CHECK(lv_obj_get_width(home) == width && lv_obj_get_height(home) == height);
        CHECK(lv_obj_get_width(radar) > 100 && lv_obj_get_height(radar) > 80);
        check_tree(home);
        meshcore_home_set_active(home, false);
        lv_obj_delete(home);
        CHECK(timer_count() == timers);
        advance(200);
        CHECK(lv_mem_test() == LV_RESULT_OK && lv_obj_get_child_count(parent) == 0);
    }
    CHECK(meshcore_home_create(parent));
    lv_display_delete(d);
    advance(100);
}
static meshcore_node_t heard(uint8_t id, meshcore_node_type_t type, uint32_t when)
{
    meshcore_node_t n;
    memset(&n, 0, sizeof(n));
    n.key[0] = 0x20;
    n.key[1] = id;
    n.type = type;
    n.last_heard_ms = when;
    n.has_signal = true;
    n.rssi_dbm = -92;
    n.snr_tenth_db = 55;
    return n;
}
/* Network panel texts and their update in the live panel. */
static void check_network(void)
{
    char age[MESHCORE_HOME_TEXT_SIZE];
    static const struct { uint32_t ms; const char *text; } ages[] = {
        {0, "à l'instant"}, {59999, "à l'instant"}, {60000, "il y a 1 min"}, {59U * 60000U, "il y a 59 min"},
        {3600000U, "il y a 1 h"}, {23U * 3600000U, "il y a 23 h"}, {49U * 3600000U, "il y a 2 j"}};
    for (size_t i = 0; i < sizeof(ages) / sizeof(ages[0]); ++i) {
        meshcore_home_format_age(ages[i].ms, age);
        CHECK(strcmp(age, ages[i].text) == 0);
    }
    char t[4][MESHCORE_HOME_TEXT_SIZE];
    meshcore_home_network_texts(NULL, t);
    CHECK(strcmp(t[0], "—") == 0 && strcmp(t[3], "—") == 0);
    static meshcore_model_t m;
    meshcore_model_init(&m);
    meshcore_home_network_texts(&m, t); /* no time yet */
    CHECK(strcmp(t[0], "—") == 0 && strcmp(t[1], "—") == 0 && strcmp(t[2], "—") == 0);
    uint32_t now = 10U * 3600000U;
    CHECK(meshcore_model_set_time(&m, now));
    meshcore_home_network_texts(&m, t);
    CHECK(strcmp(t[0], "aucun") == 0 && strcmp(t[1], "—") == 0 && strcmp(t[2], "aucun") == 0 &&
          strcmp(t[3], "jamais") == 0);
    meshcore_node_t a = heard(1, MESHCORE_NODE_REPEATER, now - 120000U), b = heard(2, MESHCORE_NODE_CHAT, now - 600000U),
                    c = heard(3, MESHCORE_NODE_REPEATER, now - 2U * 3600000U);
    CHECK(meshcore_model_heard_node(&m, &c) && meshcore_model_heard_node(&m, &b) && meshcore_model_heard_node(&m, &a));
    meshcore_home_network_texts(&m, t);
    CHECK(strcmp(t[0], "2 dont 1 répéteur") == 0);
    CHECK(strcmp(t[1], "-92 dBm · 5.5 dB · 2 min") == 0);
    meshcore_node_t d = heard(4, MESHCORE_NODE_REPEATER, now - 30000U);
    d.rssi_dbm = -121;
    d.snr_tenth_db = -75;
    CHECK(meshcore_model_heard_node(&m, &d));
    uint8_t key[MESHCORE_MODEL_KEY_PREFIX] = {0x20, 1};
    size_t dm = 0;
    CHECK(meshcore_model_add_conversation(&m, MESHCORE_CONVERSATION_DIRECT, "Alpha", key, 0, &dm));
    CHECK(meshcore_model_receive_message(&m, dm, NULL, "un", 1, now));
    CHECK(meshcore_model_receive_message(&m, dm, NULL, "deux", 1, now));
    CHECK(meshcore_model_set_self_advert(&m, now - 7U * 60000U));
    meshcore_home_network_texts(&m, t);
    CHECK(strcmp(t[0], "3 dont 2 répéteurs") == 0);
    CHECK(strcmp(t[1], "-121 dBm · -7.5 dB · < 1 min") == 0);
    CHECK(strcmp(t[2], "2") == 0 && strcmp(t[3], "7 min") == 0);

    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    lv_obj_t *home = meshcore_home_create(lv_display_get_screen_active(display));
    CHECK(home && find_text(home, "SIMULATION") && lv_obj_is_hidden(find_text(home, "SIMULATION")));
    meshcore_home_update(home, &m);
    CHECK(find_text(home, "3 dont 2 répéteurs") && find_text(home, "7 min"));
    lv_obj_t *unread = find_text(home, "2");
    CHECK(unread && lv_color_eq(lv_obj_get_style_text_color(unread, 0), lv_color_hex(0xC99AFF)));
    CHECK(meshcore_model_set_simulated(&m, true) && meshcore_model_mark_read(&m));
    meshcore_home_update(home, &m);
    CHECK(!lv_obj_is_hidden(find_text(home, "SIMULATION")));
    lv_obj_update_layout(home);
    /* Each row keeps its name and value inside (the inactive page's empty
     * terminal line is zero-sized, so no whole-tree check here). */
    static const char *const rows[] = {"NŒUDS ENTENDUS · 1 H", "DERNIER SIGNAL", "MESSAGES NON LUS", "DERNIÈRE ANNONCE"};
    for (size_t i = 0; i < 4; ++i) {
        lv_obj_t *row = lv_obj_get_parent(find_text(home, rows[i]));
        check_inside(lv_obj_get_child(row, 0), row);
        check_inside(lv_obj_get_child(row, 1), row);
        lv_area_t name, value;
        lv_obj_get_coords(lv_obj_get_child(row, 0), &name);
        lv_obj_get_coords(lv_obj_get_child(row, 1), &value);
        CHECK(name.x2 < value.x1); /* no overlap */
    }
    /* SITREP: the radar heading, then contacts after an advert sent. */
    CHECK(find_text(home, "[ SITREP / LIVE VISUALIZATION ]") && !find_text(home, "[ VECTOR FIELD / LIVE VISUALIZATION ]"));
    lv_obj_t *radar = meshcore_home_get_radar(home);
    meshcore_radar_snapshot_t rs;
    CHECK(meshcore_radar_snapshot(radar, &rs) && rs.contact_count == 0);
    CHECK(meshcore_home_bind_model(home, &m));
    CHECK(meshcore_model_request_advert(&m, MESHCORE_ADVERT_ZERO_HOP) && meshcore_model_take_advert(&m, NULL));
    meshcore_home_update(home, &m);
    CHECK(meshcore_radar_snapshot(radar, &rs) && rs.contact_count == 0); /* still on air */
    CHECK(meshcore_model_advert_result(&m, true, now));
    meshcore_home_update(home, &m);
    CHECK(meshcore_radar_snapshot(radar, &rs) && rs.contact_count == 4); /* every node heard */
    /* Tags: type and track number, then the name in capitals or the key. */
    meshcore_node_t named = heard(5, MESHCORE_NODE_REPEATER, now);
    named.key[0] = 0x12;
    named.key[1] = 0x34;
    snprintf(named.name, sizeof(named.name), "Relais Crête");
    meshcore_radar_contact_t tag;
    meshcore_home_radar_contact(&named, &tag);
    CHECK(strncmp(tag.callsign, "RPT-", 4) == 0 && strlen(tag.callsign) == 8 && strcmp(tag.name, "RELAIS CRÊTE") == 0);
    char number[5];
    memcpy(number, tag.callsign + 4, 5);
    named.type = MESHCORE_NODE_CHAT;
    named.name[0] = '\0';
    meshcore_home_radar_contact(&named, &tag);
    CHECK(strncmp(tag.callsign, "CLT-", 4) == 0 && strncmp(tag.name, "1234", 4) == 0);
    named.type = MESHCORE_NODE_ROOM;
    snprintf(named.name, sizeof(named.name), "Équipe ñandú");
    meshcore_home_radar_contact(&named, &tag);
    CHECK(strncmp(tag.callsign, "ROOM-", 5) == 0 && strcmp(tag.callsign + 5, number) == 0); /* same key, same number */
    CHECK(strcmp(tag.name, "ÉQUIPE ÑANDÚ") == 0);
    /* A discovery completed refreshes them; another model clears them. */
    CHECK(meshcore_model_request_discovery(&m) && meshcore_model_take_discovery(&m, now));
    meshcore_home_update(home, &m);
    CHECK(meshcore_model_heard_node(&m, &named) && meshcore_model_end_discovery(&m, true, now));
    meshcore_home_update(home, &m);
    CHECK(meshcore_radar_snapshot(radar, &rs) && rs.contact_count == 5);
    CHECK(meshcore_home_bind_model(home, NULL) && meshcore_radar_snapshot(radar, &rs) && rs.contact_count == 0);
    meshcore_home_update(home, NULL);
    CHECK(lv_obj_is_hidden(find_text(home, "SIMULATION")) && !find_text(home, "7 min"));
    meshcore_home_update(NULL, &m); /* harmless */
    lv_obj_delete(home);
    lv_display_delete(display);
}

/* The radar at real positions (0.9.0). */
static void check_plot(void)
{
    static meshcore_model_t m;
    meshcore_model_init(&m);
    meshcore_radar_plot_t plots[MESHCORE_RADAR_MAX_PLOTS];
    size_t count = 99;
    char range[16], note[MESHCORE_RADAR_NOTE_SIZE];
    meshcore_home_plot(&m, NULL, plots, &count, range, note);
    CHECK(count == 0 && range[0] == '\0' && strcmp(note, "AUCUN NŒUD ENTENDU") == 0);
    /* North 3 km, east 1.2 km, one without position. */
    meshcore_node_t north = {.key = {1}, .name = "Relais toit", .type = MESHCORE_NODE_REPEATER, .last_heard_ms = 300,
                             .latitude_e6 = 44527000, .longitude_e6 = 165000, .has_location = true};
    meshcore_node_t east = {.key = {2}, .name = "Ana", .type = MESHCORE_NODE_CHAT, .last_heard_ms = 200,
                            .latitude_e6 = 44500000, .longitude_e6 = 180100, .has_location = true};
    meshcore_node_t blind = {.key = {3}, .name = "Bob", .type = MESHCORE_NODE_CHAT, .last_heard_ms = 100};
    CHECK(meshcore_model_heard_node(&m, &north) && meshcore_model_heard_node(&m, &east) &&
          meshcore_model_heard_node(&m, &blind));
    meshcore_map_position_t own = {.source = MESHCORE_MAP_POSITION_GPS, .point = {44.5, 0.165}};
    meshcore_home_plot(&m, &own, plots, &count, range, note);
    CHECK(count == 3 && strcmp(range, "5 KM") == 0 && note[0] == '\0'); /* 3 km x 1.1 fits 5 km */
    /* Most recent first; north is up (y < 0), east is right (x > 0). */
    CHECK(strcmp(plots[0].name, "RELAIS TOIT") == 0 && plots[0].located && LV_ABS(plots[0].x) <= 5 &&
          plots[0].y < -590 && plots[0].y > -610 && strcmp(plots[0].detail, "3,0 KM • 000°") == 0);
    CHECK(strcmp(plots[1].name, "ANA") == 0 && plots[1].located && plots[1].x > 230 && plots[1].x < 250 &&
          LV_ABS(plots[1].y) <= 5 && strcmp(plots[1].detail, "1,2 KM • 090°") == 0);
    CHECK(!plots[2].located && plots[2].x * plots[2].x + plots[2].y * plots[2].y > 990 * 990 &&
          strcmp(plots[2].detail, "POS. INCONNUE") == 0);
    for (size_t i = 0; i < count; ++i)
        CHECK(plots[i].x % 5 == 0 && plots[i].y % 5 == 0); /* GPS jitter: no redraw */
    /* A pointed spot on the map is not the Tab5's position. */
    own.source = MESHCORE_MAP_POSITION_POINTED;
    meshcore_home_plot(&m, &own, plots, &count, range, note);
    CHECK(count == 3 && range[0] == '\0' && !plots[0].located && strcmp(plots[0].detail, "POSITION ?") == 0 &&
          strcmp(note, "POSITION DE LA TAB5 INCONNUE (GPS OU FIXE)") == 0);
    /* Close: 500 m range, metres. */
    own.source = MESHCORE_MAP_POSITION_FIXED;
    own.point.latitude = 44.5240; /* 330 m south of the roof */
    meshcore_home_plot(&m, &own, plots, &count, range, note);
    CHECK(strcmp(plots[0].detail, "330 M • 000°") == 0);
    /* The radar takes it, and refuses nonsense. */
    lv_display_t *d = lv_display_create(1280, 720);
    lv_obj_t *radar = meshcore_radar_create(lv_display_get_screen_active(d));
    CHECK(radar && meshcore_radar_set_plot(radar, true, plots, count, range, note));
    meshcore_radar_plot_snapshot_t ps;
    meshcore_radar_plot_t back[MESHCORE_RADAR_MAX_PLOTS];
    CHECK(meshcore_radar_plot_snapshot(radar, &ps, back) && ps.on && ps.count == 3 && ps.located == 2 &&
          strcmp(ps.range, range) == 0 && memcmp(back, plots, 3 * sizeof(*plots)) == 0);
    meshcore_radar_plot_t far = plots[0];
    far.x = 1000;
    far.y = 1000;
    CHECK(!meshcore_radar_set_plot(radar, true, &far, 1, "", ""));
    CHECK(!meshcore_radar_set_plot(radar, true, plots, MESHCORE_RADAR_MAX_PLOTS + 1, "", ""));
    CHECK(meshcore_radar_set_plot(radar, false, NULL, 0, NULL, NULL) && meshcore_radar_plot_snapshot(radar, &ps, NULL) &&
          !ps.on && ps.count == 0);
    lv_obj_delete(radar);
    lv_display_delete(d);
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_now);
    CHECK(!meshcore_home_create(NULL));
    unsigned int timers = timer_count();
    check_layout(1280, 720);
    check_layout(320, 480);
    check_layout(1024, 576); /* smaller landscape screen (layout kept from 0.9.0) */
    check_network();
    check_plot();
    CHECK(timer_count() == timers);
    lv_deinit();
    puts("Vector dashboard: composition, typography, responsive bounds and lifetime passed");
    return EXIT_SUCCESS;
}
