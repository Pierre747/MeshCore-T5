/* Map screen: backdrop page, offline tiles drawn from a folder, graticule
 * fallback, notes, pan, zoom, recentre, compact layout and lifetime. */
#include "ui_test_helpers.h"
#include "ui/meshcore_map.h"
#include "app/meshcore_storage.h"
#include "ui/meshcore_map_nodes.h"
#include "ui/meshcore_field.h"
#include "ui/meshcore_map_settings.h"
#include "ui/meshcore_settings.h"
#include "ui/meshcore_navigation.h"
#include "ui/meshcore_workspace.h"
#include "app/meshcore_png.h"
#include "app/meshcore_tiles.h"
#include "tile_fixtures.h"
#include "ui/meshcore_tile_jpeg.h"
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/stat.h>

static uint32_t now;
static uint32_t clock_now(void) { return now; }
static uint16_t frame[1280 * 720];

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static void run(uint32_t elapsed)
{
    for (uint32_t done = 0; done < elapsed; done += 20) {
        now += 20;
        lv_timer_handler();
    }
}

static void tile(const char *root, unsigned int x, unsigned int y, uint16_t colour)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/core5", root);
    mkdir(path, 0700);
    snprintf(path, sizeof(path), "%s/core5/maps", root);
    mkdir(path, 0700);
    snprintf(path, sizeof(path), "%s/core5/maps/12", root);
    mkdir(path, 0700);
    snprintf(path, sizeof(path), "%s/core5/maps/12/%u", root, x);
    mkdir(path, 0700);
    snprintf(path, sizeof(path), "%s/core5/maps/12/%u/%u.bin", root, x, y);
    FILE *f = fopen(path, "wb");
    CHECK(f);
    static const uint8_t header[12] = {'C', '5', 'T', '1', 0x00, 0x01, 0x00, 0x01, 1, 0, 0, 0};
    CHECK(fwrite(header, 1, sizeof(header), f) == sizeof(header));
    static uint8_t row[MESHCORE_TILE_SIDE * 2];
    for (int i = 0; i < MESHCORE_TILE_SIDE; ++i) {
        row[2 * i] = (uint8_t)(colour & 0xFF);
        row[2 * i + 1] = (uint8_t)(colour >> 8);
    }
    for (int r = 0; r < MESHCORE_TILE_SIDE; ++r)
        CHECK(fwrite(row, 1, sizeof(row), f) == sizeof(row));
    fclose(f);
}

/* Draws until the worker has read every tile of the view (real time: it is
 * a thread), the timer has taken them, and the map is drawn again. */
static void settle(lv_display_t *display, lv_obj_t *map)
{
    meshcore_map_snapshot_t snap;
    for (int i = 0; i < 400; ++i) {
        lv_refr_now(display);
        run(40);
        CHECK(meshcore_map_snapshot(map, &snap));
        if (snap.tiles_pending == 0 && !meshcore_tiles_busy(snap.tiles))
            break;
        struct timespec ms = {0, 2000000};
        nanosleep(&ms, NULL);
    }
    lv_refr_now(display);
    run(40);
}

static void test_screen(int32_t width, int32_t height, const char *root)
{
    lv_display_t *display = lv_display_create(width, height);
    CHECK(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, frame, NULL, sizeof(frame), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush); /* keeps its refresh timer: lv_refr_now needs it */
    unsigned int timers = timer_count();
    meshcore_map_set_storage(NULL); /* first without tiles */
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav && meshcore_navigation_select(nav, MESHCORE_TAB_MAP));
    run(1400);
    lv_obj_t *page = lv_obj_get_child(lv_tabview_get_content(nav), MESHCORE_TAB_MAP);
    lv_obj_t *workspace = lv_obj_get_child(page, 0);
    lv_obj_t *map = lv_obj_get_child(meshcore_workspace_body(workspace), 0);
    meshcore_map_snapshot_t snap;
    CHECK(meshcore_map_snapshot(map, &snap) && !snap.storage && snap.zoom == 12);
    CHECK(fabs(snap.centre.latitude - 48.8566) < 1e-6 && fabs(snap.centre.longitude - 2.3522) < 1e-6);
    /* Backdrop: the map covers the page; the cards are hidden, the title
     * and the module state are drawn over it. */
    lv_obj_update_layout(nav);
    lv_area_t m, w;
    lv_obj_get_coords(map, &m);
    lv_obj_get_coords(workspace, &w);
    CHECK(m.x1 == w.x1 && m.y1 == w.y1 && m.x2 == w.x2 && m.y2 == w.y2); /* 0.6.9: down to the bottom edge */
    CHECK(lv_obj_get_index(meshcore_workspace_body(workspace)) == 0);
    CHECK(lv_obj_is_hidden(meshcore_workspace_card(workspace, 0))); /* the card slot */
    CHECK(find_text(workspace, "CARTE") && !lv_obj_is_hidden(find_text(workspace, "CARTE")));
    check_tree(map);
    settle(display, map);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.tiles_drawn == 0 && snap.tiles_missing > 0);
    CHECK(strcmp(snap.note, "Connexion indisponible • aucune carte locale") == 0); /* never empty without a word */
    CHECK(strcmp(snap.indicator, "HORS LIGNE") == 0 && strcmp(snap.basemap, "geoapify/dark-matter") == 0);
    /* GPS on by default: its satellites at the end, 0 without a module (0.8.1). */
    CHECK(width < 640 ? strcmp(snap.status, "HORS LIGNE • 48.8566 N  2.3522 E • 0 SAT.") == 0
                      : strcmp(snap.status, "HORS LIGNE  •  48.8566 N  2.3522 E  •  Z12  •  PARIS • POSITION PAR DÉFAUT"
                                            "  •  GPS 0 SAT.") == 0);
    lv_obj_delete(nav);
    CHECK(timer_count() == timers);

    /* With the tile folder: tiles drawn, attribution shown. */
    meshcore_map_set_storage(root);
    nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav && meshcore_navigation_select(nav, MESHCORE_TAB_MAP));
    run(1400);
    page = lv_obj_get_child(lv_tabview_get_content(nav), MESHCORE_TAB_MAP);
    workspace = lv_obj_get_child(page, 0);
    map = lv_obj_get_child(meshcore_workspace_body(workspace), 0);
    settle(display, map);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.storage && snap.tiles_drawn > 0 && snap.tiles_parent == 0);
    CHECK(strcmp(snap.basemap, "legacy") == 0); /* the only map on the card */
    CHECK(strcmp(snap.note, "(c) OpenStreetMap contributors") == 0);
    unsigned int drawn = snap.tiles_drawn;
    /* Pan east by a tile: the centre moves east; zoom; limits; recentre. */
    meshcore_map_pan(map, -256, 0);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.centre.longitude > 2.3522 + 0.08);
    meshcore_map_pan(map, 0, 1000000); /* far north: clamped to the square */
    CHECK(meshcore_map_snapshot(map, &snap) && snap.centre.latitude > 85.0);
    lv_obj_send_event(snap.recentre, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_snapshot(map, &snap) && fabs(snap.centre.latitude - 48.8566) < 1e-6 && snap.zoom == 12);
    lv_obj_send_event(snap.zoom_in, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.zoom == 13 && fabs(snap.centre.longitude - 2.3522) < 1e-6);
    settle(display, map);
    /* No zoom 13 on the card: zoom 12 enlarged, attribution still shown. */
    CHECK(meshcore_map_snapshot(map, &snap) && snap.tiles_drawn > 0 && snap.tiles_parent == snap.tiles_drawn);
    CHECK(strcmp(snap.note, "(c) OpenStreetMap contributors") == 0);
    lv_obj_send_event(snap.zoom_out, LV_EVENT_CLICKED, NULL);
    settle(display, map);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.zoom == 12 && snap.tiles_drawn == drawn);
    while (meshcore_map_zoom(map, -1)) {
    }
    CHECK(meshcore_map_snapshot(map, &snap) && snap.zoom == MESHCORE_GEO_MIN_ZOOM && lv_obj_has_state(snap.zoom_out, LV_STATE_DISABLED));
    CHECK(!meshcore_map_zoom(map, -1));
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){44.4985, 0.1660}, 99, "MARMANDE"));
    CHECK(meshcore_map_snapshot(map, &snap) && snap.zoom == MESHCORE_GEO_MAX_ZOOM && lv_obj_has_state(snap.zoom_in, LV_STATE_DISABLED));
    CHECK(!meshcore_map_set_view(map, (meshcore_geo_point_t){95, 0}, 12, NULL));
    settle(display, map); /* far from the tiles: graticule only, no crash */
    CHECK(meshcore_map_snapshot(map, &snap) && snap.tiles_drawn == 0);
    CHECK(strcmp(snap.note, "Carte CORE5 (BIN) : pas de tuile ici • quadrillage de repli") == 0);
    lv_obj_update_layout(nav);
    check_tree(map);
    if (getenv("MESHCORE_MAP_DUMP") != NULL && width == 1280) {
        CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){48.8566, 2.3522}, 12, "PARIS"));
        settle(display, map);
        FILE *f = fopen(getenv("MESHCORE_MAP_DUMP"), "wb");
        CHECK(f);
        fprintf(f, "P6\n%d %d\n255\n", 1280, 720);
        for (int i = 0; i < 1280 * 720; ++i) {
            uint16_t p = frame[i];
            uint8_t rgb[3] = {(uint8_t)((p >> 11) << 3), (uint8_t)(((p >> 5) & 63) << 2), (uint8_t)((p & 31) << 3)};
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }
    lv_obj_delete(nav);
    CHECK(timer_count() == timers);
    meshcore_map_set_storage(NULL);
    lv_display_delete(display);
}

/* ---- Online: a scripted provider behind the downloader ------------------------------ */

static int online_status = 200;
static unsigned int online_calls, locate_calls;
static meshcore_http_outcome_t online_get(void *context, const meshcore_http_request_t *rq, meshcore_http_response_t *rs,
                                          meshcore_http_cancel_t cancel, void *user)
{
    (void)context;
    (void)cancel;
    (void)user;
    if (strcmp(rq->host, "api.geoapify.com") == 0) { /* the approximate position (0.9.2) */
        __atomic_add_fetch(&locate_calls, 1U, __ATOMIC_SEQ_CST);
        CHECK(strncmp(rq->path, "/v1/ipinfo?apiKey=", 18) == 0);
        static const char answer[] = "{\"city\":{\"name\":\"Marmande\"},\"location\":{\"latitude\":44.5,\"longitude\":0.1667}}";
        rs->status = 200;
        memcpy(rs->body, answer, sizeof(answer) - 1);
        rs->size = sizeof(answer) - 1;
        return rs->outcome = MESHCORE_HTTP_DONE;
    }
    __atomic_add_fetch(&online_calls, 1U, __ATOMIC_SEQ_CST);
    CHECK(strcmp(rq->host, "maps.geoapify.com") == 0 && strstr(rq->path, "apiKey=") != NULL);
    rs->status = __atomic_load_n(&online_status, __ATOMIC_SEQ_CST);
    rs->max_age = -1;
    rs->size = 0;
    if (rs->status == 200) { /* a first-format tile is accepted like a PNG */
        CHECK(rs->capacity >= MESHCORE_TILE_BYTES);
        for (size_t i = 0; i < MESHCORE_TILE_BYTES; i += 2) {
            rs->body[i] = 0x55;
            rs->body[i + 1] = 0x22;
        }
        rs->size = MESHCORE_TILE_BYTES;
    }
    return rs->outcome = MESHCORE_HTTP_DONE;
}

/* Geoapify through the downloader: tiles fetched into the cache and drawn,
 * EN LIGNE; Internet lost: the cached tiles stay, HORS LIGNE; a refused key
 * shows in the note. */
static void test_online(const char *root)
{
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, frame, NULL, sizeof(frame), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush);
    meshcore_map_set_storage(root);
    meshcore_http_transport_t t = {"test", false, online_get, NULL, NULL};
    CHECK(meshcore_map_set_transport(&t) && !meshcore_map_set_transport(&t)); /* once */
    CHECK(!meshcore_map_network_real());
    CHECK(meshcore_keys_save(meshcore_map_keys(), MESHCORE_KEY_GEOAPIFY, "6dc7fb95a3b246cfa0f3bcef5ce9ed9a") == MESHCORE_KEY_SAVED);
    meshcore_map_keys_changed();
    meshcore_map_config_t c = *meshcore_map_config();
    snprintf(c.basemap, sizeof(c.basemap), "geoapify/dark-matter");
    CHECK(c.ip_position); /* on by default (0.9.2); off while the tiles are checked */
    c.ip_position = false;
    meshcore_map_set_config(&c);
    meshcore_map_set_network(true);
    CHECK(meshcore_map_online());
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav && meshcore_navigation_select(nav, MESHCORE_TAB_MAP));
    run(1400);
    lv_obj_t *page = lv_obj_get_child(lv_tabview_get_content(nav), MESHCORE_TAB_MAP);
    lv_obj_t *map = lv_obj_get_child(meshcore_workspace_body(lv_obj_get_child(page, 0)), 0);
    meshcore_map_snapshot_t snap;
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){44.4985, 0.1660}, 13, "MARMANDE"));
    for (int i = 0; i < 600; ++i) { /* fetched by worker threads: real time */
        settle(display, map);
        CHECK(meshcore_map_snapshot(map, &snap));
        if (snap.tiles_drawn > 0 && snap.tiles_parent == 0 && snap.tiles_cache + snap.tiles_memory == snap.tiles_drawn &&
            snap.tiles_missing == 0 && snap.tiles_pending == 0) /* none still being read either */
            break;
        struct timespec ms = {0, 5000000};
        nanosleep(&ms, NULL);
    }
    /* Downloaded: from RAM or the card cache, both written before the event. */
    if (!(snap.tiles_drawn >= 15 && snap.tiles_cache + snap.tiles_memory == snap.tiles_drawn))
        fprintf(stderr, "drawn %u cache %u memory %u parent %u missing %u pending %u\n", snap.tiles_drawn, snap.tiles_cache,
                snap.tiles_memory, snap.tiles_parent, snap.tiles_missing, snap.tiles_pending);
    CHECK(snap.tiles_drawn >= 15 && snap.tiles_cache + snap.tiles_memory == snap.tiles_drawn &&
          strcmp(snap.basemap, "geoapify/dark-matter") == 0);
    CHECK(strcmp(snap.indicator, "EN LIGNE") == 0);
    CHECK(strcmp(snap.note, "Powered by Geoapify • (c) OpenMapTiles • (c) OpenStreetMap contributors") == 0);
    CHECK(meshcore_keys_info(meshcore_map_keys(), MESHCORE_KEY_GEOAPIFY)->status == MESHCORE_KEY_VALID); /* a real answer */
    CHECK(!meshcore_keys_info(meshcore_map_keys(), MESHCORE_KEY_GEOAPIFY)->simulated);
    /* A permanent Geoapify zone around the centre, in the same two workers. */
    c = *meshcore_map_config();
    c.radius_km = 5;
    c.zoom_min = 11;
    c.zoom_max = 12;
    meshcore_map_set_config(&c);
    CHECK(meshcore_map_zone_refusal() == NULL && meshcore_map_zone_start());
    CHECK(meshcore_map_zone_refusal() != NULL); /* one at a time */
    meshcore_fetch_job_t js;
    bool done = false;
    for (int i = 0; i < 3000 && !done; ++i) {
        meshcore_map_zone_status(&js);
        done = js.active && js.state == MESHCORE_JOB_DONE;
        struct timespec ms = {0, 2000000};
        nanosleep(&ms, NULL);
    }
    CHECK(done && js.fetched + js.skipped == js.total && js.permanent);
    char layer[400];
    snprintf(layer, sizeof(layer), "%s/core5/maps/geoapify/dark-matter/layer.json", root);
    CHECK(access(layer, R_OK) == 0);
    for (int i = 0; i < 500; ++i) { /* gone once its worker has let go of it */
        meshcore_map_zone_status(&js);
        if (!js.active)
            break;
        struct timespec ms = {0, 2000000};
        nanosleep(&ms, NULL);
    }
    CHECK(!js.active);
    unsigned int calls = __atomic_load_n(&online_calls, __ATOMIC_SEQ_CST);
    /* Internet lost: the same view comes from the cache, nothing is asked. */
    meshcore_map_set_network(false);
    meshcore_map_pan(map, 1, 0);
    settle(display, map);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.tiles_drawn >= 15 && strcmp(snap.indicator, "CACHE") == 0);
    CHECK(__atomic_load_n(&online_calls, __ATOMIC_SEQ_CST) == calls);
    /* Back online, somewhere new, with a key the provider refuses. */
    __atomic_store_n(&online_status, 401, __ATOMIC_SEQ_CST);
    meshcore_map_set_network(true);
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){-33.86, 151.21}, 12, "SYDNEY"));
    for (int i = 0; i < 400; ++i) {
        settle(display, map);
        if (meshcore_keys_info(meshcore_map_keys(), MESHCORE_KEY_GEOAPIFY)->status == MESHCORE_KEY_INVALID)
            break;
        struct timespec ms = {0, 5000000};
        nanosleep(&ms, NULL);
    }
    settle(display, map);
    CHECK(meshcore_keys_info(meshcore_map_keys(), MESHCORE_KEY_GEOAPIFY)->status == MESHCORE_KEY_INVALID);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.tiles_drawn == 0);
    CHECK(strcmp(snap.note, "Geoapify Dark Matter : clé API invalide (Options > Carte)") == 0);
    CHECK(__atomic_load_n(&locate_calls, __ATOMIC_SEQ_CST) == 0); /* off: never asked */

    /* Approximate position from the Internet address (0.9.2): asked once,
     * shown as a zone with its town, never a GPS or fixed position. */
    c = *meshcore_map_config();
    c.ip_position = true;
    meshcore_map_set_config(&c);
    meshcore_map_position_t pos;
    for (int i = 0; i < 400; ++i) {
        run(40);
        meshcore_map_position(&pos);
        if (pos.source == MESHCORE_MAP_POSITION_APPROX)
            break;
        struct timespec ms = {0, 2000000};
        nanosleep(&ms, NULL);
    }
    CHECK(pos.source == MESHCORE_MAP_POSITION_APPROX && pos.point.latitude == 44.5 && strcmp(pos.place, "Marmande") == 0);
    run(1500); /* the map glides there */
    lv_refr_now(display);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.position == MESHCORE_MAP_POSITION_APPROX);
    CHECK(strstr(snap.status, "POSITION APPROX. (INTERNET)") != NULL);
    CHECK(fabs(snap.centre.latitude - 44.5) < 1e-3);
    run(2000);
    CHECK(__atomic_load_n(&locate_calls, __ATOMIC_SEQ_CST) == 1); /* once a session */
    /* A GPS fix wins; lost, the zone comes back. Off: no position. */
    meshcore_map_set_position((meshcore_geo_point_t){44.4985, 0.1660}, true);
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_GPS);
    meshcore_map_gps_lost();
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_APPROX);
    c.ip_position = false;
    meshcore_map_set_config(&c);
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_NONE);
    meshcore_map_forget_approx();
    lv_obj_delete(nav);
    meshcore_map_set_network(false);
    meshcore_keys_erase(meshcore_map_keys(), MESHCORE_KEY_GEOAPIFY);
    meshcore_map_keys_changed();
    meshcore_map_set_storage(NULL);
    meshcore_map_shutdown();
    lv_display_delete(display);
}

/* ---- Position, reticle, coordinates ------------------------------------------------------- */

static bool near(meshcore_geo_point_t a, meshcore_geo_point_t b, double eps)
{
    return fabs(a.latitude - b.latitude) < eps && fabs(a.longitude - b.longitude) < eps;
}

/* Typed and pasted coordinates, and the copy format read back. */
static void test_coordinates(void)
{
    meshcore_geo_point_t g;
    static const struct {
        const char *text;
        double lat, lon;
    } good[] = {
        {"44.49850 N, 0.16600 E", 44.4985, 0.166}, {"44.4985, 0.166", 44.4985, 0.166},
        {"44.4985 0.166", 44.4985, 0.166},         {"44,4985; 0,166", 44.4985, 0.166},
        {"44,4985 0,166", 44.4985, 0.166},         {"44.4985N 0.166E", 44.4985, 0.166},
        {"N 44.4985 E 0.166", 44.4985, 0.166},     {"0.166 E, 44.4985 N", 44.4985, 0.166},
        {"33.5 S 70.25 W", -33.5, -70.25},         {"33.5 s, 70.25 o", -33.5, -70.25},
        {"-33.5, -70.25", -33.5, -70.25},          {"44.4985° N, 0.166° E", 44.4985, 0.166},
        {"  44.4985 ,0.166  ", 44.4985, 0.166},    {"44,2", 44, 2},
    };
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); ++i) {
        if (!meshcore_geo_parse(good[i].text, &g) || !near(g, (meshcore_geo_point_t){good[i].lat, good[i].lon}, 1e-9))
            fprintf(stderr, "refused or misread: %s\n", good[i].text);
        CHECK(meshcore_geo_parse(good[i].text, &g) && near(g, (meshcore_geo_point_t){good[i].lat, good[i].lon}, 1e-9));
    }
    static const char *const bad[] = {"", "44.4985", "1, 2, 3", "91, 2", "86, 2", "48.8, 181", "inf, 2", "0x10, 2",
                                      "1e2, 2", "44.4985 N, 0.166 N", "44.4985 E 0.166 E", "-44 S, 2 E", "NORD 44, 2",
                                      "index.home.raft", "44.49.85, 1", "44.4985 N 0.166 E X", "é 44, 2"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        if (meshcore_geo_parse(bad[i], &g))
            fprintf(stderr, "accepted: %s\n", bad[i]);
        CHECK(!meshcore_geo_parse(bad[i], &g));
    }
    char text[MESHCORE_GEO_TEXT_SIZE];
    meshcore_geo_format_copy((meshcore_geo_point_t){-21.11453, 55.53252}, text);
    CHECK(strcmp(text, "21.11453 S, 55.53252 E") == 0);
    CHECK(meshcore_geo_parse(text, &g) && near(g, (meshcore_geo_point_t){-21.11453, 55.53252}, 1e-9));
}

/* No reticle before a position; pointed, fixed and GPS positions with their
 * priorities, the glide to each, the reticle locking; Options > Carte >
 * POSITION: GPS switch, fixed position typed or pasted as coordinates. */
static void test_position(void)
{
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, frame, NULL, sizeof(frame), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush);
    meshcore_map_set_storage(NULL);
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav && meshcore_navigation_select(nav, MESHCORE_TAB_MAP));
    run(1400);
    lv_obj_t *map = meshcore_navigation_get_map(nav);
    meshcore_map_snapshot_t snap;
    meshcore_map_position_t pos;
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_NONE && meshcore_map_snapshot(map, &snap) && snap.position == 0);
    CHECK(strstr(snap.status, "POSITION PAR DÉFAUT") != NULL);

    /* Pointed: the reticle locks, the map glides there. */
    meshcore_geo_point_t bordeaux = {44.8378, -0.5792}, marmande = {44.4985, 0.1660}, paris = {48.8566, 2.3522};
    CHECK(meshcore_map_point_at(bordeaux) && !meshcore_map_point_at((meshcore_geo_point_t){89.5, 0}));
    run(60);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.position == MESHCORE_MAP_POSITION_POINTED && snap.reticle_locking);
    run(1500);
    CHECK(meshcore_map_snapshot(map, &snap) && near(snap.centre, bordeaux, 1e-4) && !snap.reticle_locking);
    CHECK(strstr(snap.status, "POSITION POINTÉE") != NULL);
    lv_refr_now(display); /* drawn without trouble, pulse included */
    run(2600);
    lv_refr_now(display);

    /* Fixed (Options): newer than the pointed one, so it wins; glide and zoom. */
    meshcore_map_config_t c = *meshcore_map_config();
    c.fixed_set = true;
    c.fixed = marmande;
    meshcore_map_set_config(&c);
    run(700);
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_FIXED);
    CHECK(meshcore_map_snapshot(map, &snap) && near(snap.centre, marmande, 1e-4) && snap.zoom >= 14);
    /* GPS: wins while on; off gives the fixed one back; lost likewise. */
    meshcore_map_set_position(paris, true);
    run(700);
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_GPS && pos.gps_fix && near(pos.point, paris, 1e-9));
    CHECK(meshcore_map_snapshot(map, &snap) && near(snap.centre, paris, 1e-4)); /* the first fix */
    meshcore_map_set_position(bordeaux, true); /* later fixes move the reticle, not the view */
    run(700);
    CHECK(meshcore_map_snapshot(map, &snap) && near(snap.centre, paris, 1e-4) && near(snap.position_point, bordeaux, 1e-9));
    c = *meshcore_map_config();
    c.gps_enabled = false;
    meshcore_map_set_config(&c);
    run(700);
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_FIXED && meshcore_map_snapshot(map, &snap) && near(snap.centre, marmande, 1e-4));
    c.gps_enabled = true;
    meshcore_map_set_config(&c);
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_GPS);
    meshcore_map_gps_lost();
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_FIXED && !pos.gps_fix);
    /* A newer pointed position wins over the fixed one. */
    CHECK(meshcore_map_point_at(paris));
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_POINTED);

    /* Options > Carte > POSITION (on the Options page: leaving it closes the sheet). */
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_SETTINGS));
    run(200);
    lv_obj_t *section = meshcore_settings_map(meshcore_navigation_get_settings(nav));
    meshcore_map_settings_snapshot_t ms;
    CHECK(section && meshcore_map_settings_open(section) && meshcore_map_settings_snapshot(section, &ms));
    CHECK(ms.gps && lv_obj_has_state(ms.gps, LV_STATE_CHECKED) && strstr(ms.gps_note, "GPS actif") != NULL);
    CHECK(strcmp(ms.fixed_text, "44.49850 N, 0.16600 E") == 0);
    lv_obj_remove_state(ms.gps, LV_STATE_CHECKED);
    lv_obj_send_event(ms.gps, LV_EVENT_VALUE_CHANGED, NULL);
    CHECK(!meshcore_map_config()->gps_enabled && meshcore_map_settings_snapshot(section, &ms));
    CHECK(strstr(ms.gps_note, "GPS désactivé") != NULL);
    lv_obj_send_event(ms.fixed_edit, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open && ms.editing_position);
    CHECK(strcmp(ms.editor_title, "POSITION FIXE") == 0 && !meshcore_field_is_sensitive(ms.field));
    CHECK(strcmp(lv_textarea_get_text(ms.field), "44.49850 N, 0.16600 E") == 0); /* the current one to start from */
    lv_textarea_set_text(ms.field, "nimporte quoi 12");
    lv_obj_send_event(ms.editor_save, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open && strstr(ms.editor_status, "illisibles") != NULL);
    lv_textarea_set_text(ms.field, "44.83780 N, 0.57920 W"); /* as pasted from the map's card */
    lv_obj_send_event(ms.editor_save, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.editor_open);
    CHECK(meshcore_map_config()->fixed_set && near(meshcore_map_config()->fixed, bordeaux, 1e-9));
    meshcore_map_position(&pos);
    CHECK(pos.source == MESHCORE_MAP_POSITION_FIXED && near(pos.point, bordeaux, 1e-9));
    CHECK(strcmp(ms.fixed_text, "44.83780 N, 0.57920 W") == 0);
    /* The key editor is sensitive again afterwards. */
    lv_obj_send_event(ms.key_edit[MESHCORE_KEY_CARTO], LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open && !ms.editing_position);
    CHECK(meshcore_field_is_sensitive(ms.field) && ms.editor_reveal != NULL && strcmp(ms.editor_title, "CLÉ CARTO") == 0);
    meshcore_map_settings_dismiss(section);
    /* EFFACER: no fixed position; the GPS back on. */
    meshcore_map_settings_open(section);
    CHECK(meshcore_map_settings_snapshot(section, &ms));
    lv_obj_send_event(ms.fixed_clear, LV_EVENT_CLICKED, NULL);
    CHECK(!meshcore_map_config()->fixed_set);
    meshcore_map_settings_dismiss(section);
    c = *meshcore_map_config();
    c.gps_enabled = true;
    meshcore_map_set_config(&c);
    lv_obj_delete(nav);
    lv_display_delete(display);
}

/* A finger on the map's controls: their touch is theirs, never a tap on the
 * map too (0.6.1 on the Tab5: each recentre was followed, 0.4 s later, by a
 * recentre on the button, pushing the position to the left). */
static lv_point_t finger;
static bool finger_down;
static void finger_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point = finger;
    data->state = finger_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void tap(lv_obj_t *target)
{
    lv_area_t a;
    lv_obj_get_coords(target, &a);
    finger.x = (a.x1 + a.x2) / 2;
    finger.y = (a.y1 + a.y2) / 2;
    finger_down = true;
    run(80);
    finger_down = false;
    run(40);
}

static void test_touch_controls(void)
{
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, frame, NULL, sizeof(frame), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush);
    lv_indev_t *touch = lv_indev_create();
    CHECK(touch);
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, finger_read);
    lv_indev_set_display(touch, display);
    meshcore_map_set_storage(NULL);
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav && meshcore_navigation_select(nav, MESHCORE_TAB_MAP));
    run(1400);
    lv_obj_t *map = meshcore_navigation_get_map(nav);
    meshcore_geo_point_t marmande = {44.4985, 0.1660};
    meshcore_map_set_position(marmande, true);
    run(1500);
    meshcore_map_snapshot_t snap;
    CHECK(meshcore_map_snapshot(map, &snap) && near(snap.centre, marmande, 1e-6));
    unsigned int zoom = snap.zoom;
    lv_obj_update_layout(nav);
    tap(snap.recentre);
    run(1000); /* past the double-tap wait */
    CHECK(meshcore_map_snapshot(map, &snap) && near(snap.centre, marmande, 1e-6) && snap.zoom == zoom);
    tap(snap.zoom_in);
    run(1000);
    CHECK(meshcore_map_snapshot(map, &snap) && near(snap.centre, marmande, 1e-6) && snap.zoom == zoom + 1);
    tap(snap.zoom_out);
    run(1000);
    CHECK(meshcore_map_snapshot(map, &snap) && near(snap.centre, marmande, 1e-6) && snap.zoom == zoom);
    /* A tap on the map itself still recentres there. */
    lv_area_t a;
    lv_obj_get_coords(map, &a);
    finger.x = a.x1 + lv_area_get_width(&a) / 4;
    finger.y = a.y1 + lv_area_get_height(&a) / 2;
    finger_down = true;
    run(80);
    finger_down = false;
    run(1000);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.centre.longitude < marmande.longitude - 1e-3);
    meshcore_map_gps_lost();
    lv_obj_delete(nav);
    lv_indev_delete(touch);
    lv_display_delete(display);
}

/* 0.6.8: MeshCore nodes on the map. Texts first, then the map: markers of
 * located nodes only, a touch on one opens its card (and leaves the view),
 * the card follows the model and closes when the node goes. */
static meshcore_node_t node_at(const char *name, meshcore_node_type_t type, double lat, double lon, uint8_t key)
{
    meshcore_node_t n;
    memset(&n, 0, sizeof(n));
    n.key[0] = key;
    snprintf(n.name, sizeof(n.name), "%s", name);
    n.type = type;
    n.last_heard_ms = 1000;
    n.has_location = true;
    n.latitude_e6 = (int32_t)lround(lat * 1e6);
    n.longitude_e6 = (int32_t)lround(lon * 1e6);
    return n;
}

static void test_node_texts(void)
{
    char t[MESHCORE_MAP_NODES_TEXT];
    CHECK(strcmp(meshcore_map_node_kind(MESHCORE_NODE_REPEATER), "RÉPÉTEUR") == 0);
    CHECK(strcmp(meshcore_map_node_kind(MESHCORE_NODE_CHAT), "COMPAGNON") == 0);
    CHECK(strcmp(meshcore_map_node_kind(MESHCORE_NODE_ROOM), "ROOM") == 0);
    CHECK(strcmp(meshcore_map_node_kind((meshcore_node_type_t)99), "NŒUD") == 0);
    CHECK(meshcore_map_node_color(MESHCORE_NODE_CHAT) != meshcore_map_node_color(MESHCORE_NODE_REPEATER));
    /* Marmande - Meilhan-sur-Garonne: about 10 km. */
    double d = meshcore_map_distance_m((meshcore_geo_point_t){44.4985, 0.1660}, (meshcore_geo_point_t){44.5100, 0.0330});
    CHECK(d > 10000.0 && d < 11000.0);
    CHECK(meshcore_map_distance_m((meshcore_geo_point_t){44.0, 0.0}, (meshcore_geo_point_t){44.0, 0.0}) == 0.0);
    meshcore_map_distance_text(4.0, t, sizeof(t));
    CHECK(strcmp(t, "à 4 m") == 0);
    meshcore_map_distance_text(847.0, t, sizeof(t));
    CHECK(strcmp(t, "à 850 m") == 0);
    meshcore_map_distance_text(3249.0, t, sizeof(t));
    CHECK(strcmp(t, "à 3,2 km") == 0);
    meshcore_map_distance_text(128400.0, t, sizeof(t));
    CHECK(strcmp(t, "à 128 km") == 0);
    meshcore_node_t n = node_at("Relais", MESHCORE_NODE_REPEATER, 44.5100, 0.0330, 1);
    n.has_signal = true;
    n.snr_tenth_db = -45;
    n.has_battery = true;
    n.battery_percent = 80;
    n.pending = true;
    meshcore_geo_point_t self = {44.4985, 0.1660};
    meshcore_map_node_details(&n, true, 1000 + 12 * 60000, &self, t, sizeof(t));
    CHECK(strncmp(t, "Entendu il y a 12 min • à 10,", 31) == 0);
    CHECK(strstr(t, " km de toi • SNR −4,5 dB • batterie 80 % • pas dans tes contacts") != NULL);
    /* Unknown parts left out; nothing known: empty. */
    meshcore_node_t bare = node_at("x", MESHCORE_NODE_CHAT, 44.5, 0.1, 2);
    meshcore_map_node_details(&bare, false, 0, NULL, t, sizeof(t));
    CHECK(t[0] == '\0');
    meshcore_map_node_details(NULL, true, 0, NULL, t, sizeof(t));
    CHECK(t[0] == '\0');
}

static void test_nodes(void)
{
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, frame, NULL, sizeof(frame), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush);
    lv_indev_t *touch = lv_indev_create();
    CHECK(touch);
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, finger_read);
    lv_indev_set_display(touch, display);
    meshcore_map_set_storage(NULL);
    static meshcore_model_t model;
    meshcore_model_init(&model);
    CHECK(meshcore_model_set_time(&model, 1000 + 5 * 60000));
    meshcore_node_t a = node_at("Relais Meilhan", MESHCORE_NODE_REPEATER, 44.5000, 0.1500, 1);
    meshcore_node_t b = node_at("Tab Escassefort", MESHCORE_NODE_CHAT, 44.5400, 0.2400, 2);
    meshcore_node_t c = node_at("Sans position", MESHCORE_NODE_ROOM, 0, 0, 3);
    c.has_location = false;
    meshcore_node_t far = node_at("Relais Toulouse", MESHCORE_NODE_REPEATER, 43.6045, 1.4440, 4);
    CHECK(meshcore_model_heard_node(&model, &a) && meshcore_model_heard_node(&model, &b) &&
          meshcore_model_heard_node(&model, &c) && meshcore_model_heard_node(&model, &far));
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav && meshcore_navigation_bind_model(nav, &model) && meshcore_navigation_select(nav, MESHCORE_TAB_MAP));
    lv_obj_t *map = meshcore_navigation_get_map(nav);
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){44.5100, 0.1900}, 12, ""));
    run(600);
    lv_refr_now(display);
    meshcore_map_snapshot_t snap;
    /* Two in view: the one without a position and the far one are not drawn. */
    CHECK(meshcore_map_snapshot(map, &snap) && snap.node_markers == 2 && snap.node_labels == 2);
    CHECK(snap.node_selected == -1 && !snap.card_open);
    /* A touch on a marker: its card, the view unchanged. */
    unsigned int k = 0;
    while (k < snap.node_markers && strcmp(meshcore_model_node(&model, snap.spot_nodes[k])->name, "Relais Meilhan") != 0)
        ++k;
    CHECK(k < snap.node_markers);
    meshcore_geo_point_t centre = snap.centre;
    finger = snap.spots[k];
    finger.x += 6; /* a finger is never exactly on it */
    finger_down = true;
    run(80);
    finger_down = false;
    run(1000);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.card_open && snap.node_selected == (int)snap.spot_nodes[k]);
    CHECK(near(snap.centre, centre, 1e-9));
    CHECK(strcmp(snap.card_title, "RÉPÉTEUR • Relais Meilhan") == 0);
    CHECK(strcmp(snap.card_coordinates, "44.50000 N, 0.15000 E") == 0);
    CHECK(strncmp(snap.card_line, "Entendu il y a 5 min", 20) == 0);
    CHECK(lv_obj_is_hidden(snap.card_use)); /* no POSITIONNER ICI for a node */
    /* The model moves on: the card follows (age). */
    CHECK(meshcore_model_set_time(&model, 1000 + 65 * 60000));
    run(300);
    CHECK(meshcore_map_snapshot(map, &snap) && strncmp(snap.card_line, "Entendu il y a 1 h", 18) == 0);
    /* Closed: no node selected; a long press gives the point's card back. */
    tap(snap.card_close);
    run(300);
    CHECK(meshcore_map_snapshot(map, &snap) && !snap.card_open && snap.node_selected == -1);
    /* A touch away from any node still recentres there. */
    lv_area_t area;
    lv_obj_get_coords(map, &area);
    finger.x = area.x1 + 200;
    finger.y = area.y1 + lv_area_get_height(&area) - 120;
    finger_down = true;
    run(80);
    finger_down = false;
    run(1000);
    CHECK(meshcore_map_snapshot(map, &snap) && !snap.card_open && !near(snap.centre, centre, 1e-4));
    /* A node's card closes when the node leaves the model. */
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){44.5100, 0.1900}, 12, ""));
    run(300);
    lv_refr_now(display);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.node_markers == 2);
    finger = snap.spots[0];
    finger_down = true;
    run(80);
    finger_down = false;
    run(1000);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.card_open && snap.node_selected >= 0);
    meshcore_model_clear(&model);
    run(300);
    lv_refr_now(display);
    CHECK(meshcore_map_snapshot(map, &snap) && !snap.card_open && snap.node_markers == 0);
    meshcore_map_gps_lost();
    lv_obj_delete(nav);
    lv_indev_delete(touch);
    lv_display_delete(display);
}

/* 0.6.10: Options > Carte kept on the microSD (core5/config/map.txt) and read
 * again at start; with no basemap chosen, the provider whose key is entered. */
static void test_saved_settings(void)
{
    char card[] = "/tmp/meshcore-mapcfg-XXXXXX";
    CHECK(mkdtemp(card) != NULL);
    meshcore_map_config_t c;
    meshcore_map_config_defaults(&c);
    meshcore_map_set_storage(card); /* empty card: no file, defaults */
    meshcore_map_set_config(&c);
    CHECK(strcmp(meshcore_map_current_basemap()->id, "geoapify/dark-matter") == 0);
    /* A CARTO key alone: CARTO, not a Geoapify map without key. */
    meshcore_keys_t *keys = meshcore_map_keys();
    CHECK(meshcore_keys_save(keys, MESHCORE_KEY_CARTO, "abcdefghijklmnop1234") == MESHCORE_KEY_SAVED);
    meshcore_map_keys_changed();
    CHECK(strcmp(meshcore_map_current_basemap()->id, "carto/dark_all") == 0);
    CHECK(meshcore_keys_save(keys, MESHCORE_KEY_GEOAPIFY, "qrstuvwxyzabcdef5678") == MESHCORE_KEY_SAVED);
    meshcore_map_keys_changed();
    CHECK(strcmp(meshcore_map_current_basemap()->id, "geoapify/dark-matter") == 0);
    /* A choice is written, without any key. */
    snprintf(c.basemap, sizeof(c.basemap), "carto/dark_all");
    c.fixed_set = true;
    c.fixed.latitude = 44.5;
    c.fixed.longitude = 0.166;
    meshcore_map_set_config(&c);
    char path[200];
    static uint8_t text[2048];
    size_t size = 0;
    snprintf(path, sizeof(path), "%s/core5/config/map.txt", card);
    CHECK(meshcore_storage_read(path, text, sizeof(text) - 1, &size));
    text[size] = '\0';
    CHECK(strncmp((const char *)text, MESHCORE_MAP_CONFIG_MAGIC, strlen(MESHCORE_MAP_CONFIG_MAGIC)) == 0);
    CHECK(strstr((const char *)text, "basemap=carto/dark_all\n") != NULL);
    CHECK(strstr((const char *)text, "fixed=44.500000,0.166000\n") != NULL);
    CHECK(strstr((const char *)text, "abcdefghijklmnop1234") == NULL && strstr((const char *)text, "qrstuv") == NULL);
    /* A restart: what the file says comes back before the screens. */
    meshcore_map_config_t other;
    meshcore_map_config_defaults(&other);
    snprintf(other.basemap, sizeof(other.basemap), "geoapify/dark-matter-purple-roads");
    char file[1024];
    size_t n = meshcore_map_config_compose_file(&other, file, sizeof(file));
    CHECK(n > 0 && meshcore_storage_write_atomic(path, file, n));
    meshcore_map_set_storage(card);
    CHECK(strcmp(meshcore_map_config()->basemap, "geoapify/dark-matter-purple-roads") == 0);
    CHECK(!meshcore_map_config()->fixed_set);
    CHECK(strcmp(meshcore_map_current_basemap()->id, "geoapify/dark-matter-purple-roads") == 0);
    /* An unknown basemap in the file: the default, nothing else changed. */
    static const char odd[] = MESHCORE_MAP_CONFIG_MAGIC "\nbasemap=custom/nowhere\ncache_mib=1024\nbad line\n";
    CHECK(meshcore_storage_write_atomic(path, odd, strlen(odd)));
    meshcore_map_set_storage(card);
    CHECK(meshcore_map_config()->cache_mib == 1024);
    CHECK(strcmp(meshcore_map_current_basemap()->id, "geoapify/dark-matter") == 0);
    /* Not a map settings file: ignored. */
    meshcore_map_config_t parsed = *meshcore_map_config();
    CHECK(!meshcore_map_config_parse_file("basemap=carto/dark_all\n", &parsed) && parsed.cache_mib == 1024);
    /* Clean up for the other tests. */
    CHECK(meshcore_keys_erase(keys, MESHCORE_KEY_CARTO) && meshcore_keys_erase(keys, MESHCORE_KEY_GEOAPIFY));
    meshcore_map_set_storage(NULL);
    meshcore_map_config_defaults(&c);
    meshcore_map_set_config(&c);
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", card);
    CHECK(system(cmd) == 0);
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_now);
    char root[] = "/tmp/meshcore-map-XXXXXX";
    CHECK(mkdtemp(root) != NULL);
    /* Paris at zoom 12 is tile 2074/1409: a block of tiles around it, in
     * alternating dark tones. */
    for (unsigned int x = 2070; x <= 2078; ++x)
        for (unsigned int y = 1406; y <= 1412; ++y)
            tile(root, x, y, ((x + y) & 1) ? 0x10A6 : 0x2128);
    /* JPEG tiles through TJpgDec: colours kept, damaged files refused. */
    static uint16_t px[MESHCORE_TILE_PIXELS];
    CHECK(meshcore_tile_jpeg_decode(tile_jpeg, sizeof(tile_jpeg), px));
    unsigned int r = px[64 * 256 + 40] >> 11, g = (px[64 * 256 + 40] >> 5) & 63, b = px[64 * 256 + 40] & 31;
    CHECK(abs((int)r - 200 / 8) <= 1 && abs((int)g - 40 / 4) <= 2 && abs((int)b - 120 / 8) <= 1);
    g = (px[64 * 256 + 200] >> 5) & 63;
    CHECK(abs((int)g - 180 / 4) <= 2);
    CHECK(!meshcore_tile_jpeg_decode(tile_jpeg, 100, px) && !meshcore_tile_jpeg_decode(NULL, 0, px));
    static uint16_t through[MESHCORE_TILE_PIXELS];
    static uint8_t work[MESHCORE_PNG_WORK_SIZE(256, 256)];
    CHECK(meshcore_tiles_decode_any(tile_jpeg, sizeof(tile_jpeg), through, work, sizeof(work), meshcore_tile_jpeg_decode));
    CHECK(memcmp(px, through, sizeof(px)) == 0);
    test_screen(1280, 720, root);
    test_screen(320, 480, root);
    test_online(root);
    test_coordinates();
    test_position();
    test_touch_controls();
    test_node_texts();
    test_nodes();
    test_saved_settings();
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
    CHECK(system(cmd) == 0);
    CHECK(lv_mem_test() == LV_RESULT_OK);
    lv_deinit();
    puts("Map: backdrop, tiles, graticule, notes, pan, zoom, recentre, compact, lifetime, positions, reticle, coordinates, control touches and saved settings passed");
    return EXIT_SUCCESS;
}
