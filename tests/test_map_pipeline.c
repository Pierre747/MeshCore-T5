/* The whole map chain, end to end, without a microSD card (the panne seen
 * on the T480): a valid provider answer must end as pixels on the screen.
 *
 * A fake HTTPS transport plays CARTO (8-bit palette PNG, like its tiles,
 * and its "API KEY REQUIRED" tile without key) and Geoapify (RGB PNG). It
 * checks the URLs (host, style path, key parameter). The map runs in the
 * navigation with its real downloader threads, tile reader thread, RAM
 * cache and LVGL drawing into an RGB565 frame buffer, which is read back.
 *
 * Covered: request, content check, decoding, RAM keeping, display, several
 * tiles side by side, panning, zoom, provider change, no GPS (default
 * position), automatic redraw on arrival, notes (downloading, provider
 * error, decoding error, no Internet, absent key, quota), diagnostic lines
 * without any key. */
#define _POSIX_C_SOURCE 200809L
#include "ui_test_helpers.h"
#include "app/meshcore_keys.h"
#include "app/meshcore_png.h"
#include "app/meshcore_tiles.h"
#include "app/meshcore_trace.h"
#include "ui/meshcore_map.h"
#include "ui/meshcore_navigation.h"
#include <math.h>
#include <pthread.h>
#include <time.h>
#include <zlib.h>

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

static void pause_ms(long ms)
{
    struct timespec t = {0, ms * 1000000L};
    nanosleep(&t, NULL);
}

/* ---- Reference tiles (PNG made here) ----------------------------------------------- */

static size_t put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
    return 4;
}

static size_t chunk(uint8_t *out, const char *type, const uint8_t *data, size_t size)
{
    size_t n = put32(out, (uint32_t)size);
    memcpy(out + n, type, 4);
    if (size)
        memcpy(out + n + 4, data, size);
    n += 4 + size;
    n += put32(out + n, meshcore_png_crc32(0, out + 4, size + 4));
    return n;
}

/* 256 × 256, one colour; palette (CARTO-like) or RGB (Geoapify-like). */
static size_t make_png(uint8_t *out, uint32_t rgb, bool palette)
{
    static uint8_t raw[(256 * 3 + 1) * 256], packed[(256 * 3 + 1) * 256 + 1024];
    size_t bpp = palette ? 1 : 3, stride = 256 * bpp + 1;
    for (unsigned int y = 0; y < 256; ++y) {
        uint8_t *row = raw + y * stride;
        row[0] = 0;
        for (unsigned int x = 0; x < 256; ++x) {
            if (palette) {
                row[1 + x] = 1;
            } else {
                row[1 + 3 * x] = (uint8_t)(rgb >> 16);
                row[2 + 3 * x] = (uint8_t)(rgb >> 8);
                row[3 + 3 * x] = (uint8_t)rgb;
            }
        }
    }
    uLongf packed_size = sizeof(packed);
    CHECK(compress2(packed, &packed_size, raw, stride * 256, 6) == Z_OK);
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    memcpy(out, sig, 8);
    size_t n = 8;
    uint8_t ihdr[13];
    put32(ihdr, 256);
    put32(ihdr + 4, 256);
    ihdr[8] = 8;
    ihdr[9] = palette ? 3 : 2;
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    n += chunk(out + n, "IHDR", ihdr, 13);
    if (palette) {
        uint8_t plte[6] = {0, 0, 0, (uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb};
        n += chunk(out + n, "PLTE", plte, 6);
    }
    n += chunk(out + n, "IDAT", packed, packed_size);
    n += chunk(out + n, "IEND", NULL, 0);
    return n;
}

#define GEO_RGB 0x6030A8U   /* "Dark Matter violet" of the test */
#define CARTO_RGB 0x208870U /* "Dark Matter" of the test */
#define MARK_RGB 0xC0C0C0U  /* CARTO's tile without key */
static uint8_t geo_png[200000], carto_png[200000], mark_png[200000];
static size_t geo_size, carto_size, mark_size;

static uint16_t rgb565(uint32_t c) { return (uint16_t)(((c >> 19) & 31) << 11 | ((c >> 10) & 63) << 5 | ((c >> 3) & 31)); }

/* ---- Fake providers --------------------------------------------------------------- */

enum { SERVE_TILE, SERVE_503, SERVE_GARBAGE, SERVE_429 };
static int serve = SERVE_TILE;
static unsigned int calls, bad_urls;
static const char *const GEO_KEY = "6dc7fb95a3b246cfa0f3bcef5ce9ed9a";
static const char *const CARTO_KEY = "carto-key-the-good-one-0001";

static meshcore_http_outcome_t fake_get(void *context, const meshcore_http_request_t *rq, meshcore_http_response_t *rs,
                                        meshcore_http_cancel_t cancel, void *user)
{
    (void)context;
    (void)cancel;
    (void)user;
    if (strcmp(rq->host, "api.geoapify.com") == 0 && strncmp(rq->path, "/v1/ipinfo?apiKey=", 18) == 0) {
        rs->status = 404; /* the approximate position (0.9.2): not the tiles' business */
        rs->size = 0;
        return rs->outcome = MESHCORE_HTTP_DONE;
    }
    __atomic_add_fetch(&calls, 1U, __ATOMIC_SEQ_CST);
    if (getenv("MESHCORE_ACQ_DUMP") != NULL)
        pause_ms(90); /* captures: tiles arrive one by one, as over a real link */
    bool geo = strcmp(rq->host, "maps.geoapify.com") == 0, carto = strcmp(rq->host, "basemaps.cartocdn.com") == 0;
    /* URL construction: style in the path, key in the query, PNG 256. */
    bool url_ok = (geo && strncmp(rq->path, "/v1/tile/dark-matter-purple-roads/", 34) == 0 &&
                   strstr(rq->path, ".png?apiKey=") != NULL && strstr(rq->path, GEO_KEY) != NULL) ||
                  (geo && strncmp(rq->path, "/v1/tile/dark-matter/", 21) == 0) ||
                  (carto && strncmp(rq->path, "/rastertiles/dark_all/", 22) == 0 && strstr(rq->path, ".png") != NULL);
    if (!url_ok || rq->port != 443)
        __atomic_add_fetch(&bad_urls, 1U, __ATOMIC_SEQ_CST);
    rs->max_age = -1;
    rs->size = 0;
    int mode = __atomic_load_n(&serve, __ATOMIC_SEQ_CST);
    if (mode == SERVE_503 || mode == SERVE_429) {
        rs->status = mode == SERVE_503 ? 503 : 429;
        return rs->outcome = MESHCORE_HTTP_DONE;
    }
    rs->status = 200;
    snprintf(rs->content_type, sizeof(rs->content_type), "image/png");
    const uint8_t *body = geo ? geo_png : strstr(rq->path, CARTO_KEY) != NULL ? carto_png : mark_png;
    size_t size = geo ? geo_size : strstr(rq->path, CARTO_KEY) != NULL ? carto_size : mark_size;
    if (mode == SERVE_GARBAGE) {
        memset(rs->body, 0x41, 1000);
        rs->size = 1000;
        return rs->outcome = MESHCORE_HTTP_DONE;
    }
    CHECK(size <= rs->capacity);
    memcpy(rs->body, body, size);
    rs->size = size;
    return rs->outcome = MESHCORE_HTTP_DONE;
}

/* ---- Diagnostic lines ------------------------------------------------------------- */

static pthread_mutex_t lines_lock = PTHREAD_MUTEX_INITIALIZER;
static char lines[1 << 20];
static size_t lines_size;

static void sink(const char *line)
{
    pthread_mutex_lock(&lines_lock);
    size_t n = strlen(line);
    if (lines_size + n + 1 < sizeof(lines)) {
        memcpy(lines + lines_size, line, n);
        lines_size += n;
        lines[lines_size++] = '\n';
        lines[lines_size] = '\0';
    }
    pthread_mutex_unlock(&lines_lock);
}

static bool traced(const char *needle)
{
    pthread_mutex_lock(&lines_lock);
    bool found = strstr(lines, needle) != NULL;
    pthread_mutex_unlock(&lines_lock);
    return found;
}

/* ---- Screen ----------------------------------------------------------------------- */

static lv_display_t *display;
static lv_obj_t *map;

static meshcore_map_snapshot_t snapshot(void)
{
    meshcore_map_snapshot_t s;
    CHECK(meshcore_map_snapshot(map, &s));
    return s;
}

/* Draws (real time: downloads and decoding run in threads) until done()
 * holds; false after about 4 s. */
static bool until(bool (*done)(const meshcore_map_snapshot_t *))
{
    for (int i = 0; i < 400; ++i) {
        lv_refr_now(display);
        run(40);
        meshcore_map_snapshot_t s = snapshot();
        if (done(&s))
            return true;
        pause_ms(10);
    }
    return false;
}

/* Every tile drawn, and the acquisition sequence over (it covers the centre). */
static bool all_drawn(const meshcore_map_snapshot_t *s)
{
    return s->tiles_drawn >= 12 && s->tiles_parent == 0 && s->tiles_missing == 0 && s->tiles_pending == 0 &&
           s->acquisition == 0;
}

static int seen_phases;
static bool watch_phases(const meshcore_map_snapshot_t *s)
{
    seen_phases |= 1 << s->acquisition;
    return all_drawn(s);
}

/* Share of points of the centre of the map showing colour (graticule
 * lines and reticle aside). */
static double share_of(uint32_t rgb)
{
    lv_area_t a;
    lv_obj_get_coords(map, &a);
    int32_t cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
    uint16_t want = rgb565(rgb);
    unsigned int total = 0, hits = 0;
    for (int32_t y = cy - 120; y <= cy + 120; y += 7)
        for (int32_t x = cx - 300; x <= cx + 300; x += 9) {
            if (abs(x - cx) < 30 && abs(y - cy) < 30)
                continue; /* reticle */
            uint16_t p = frame[y * 1280 + x];
            ++total;
            if (abs((p >> 11) - (want >> 11)) <= 1 && abs(((p >> 5) & 63) - ((want >> 5) & 63)) <= 2 &&
                abs((p & 31) - (want & 31)) <= 1)
                ++hits;
        }
    return total ? (double)hits / total : 0.0;
}

static void select_basemap(const char *id)
{
    meshcore_map_config_t c = *meshcore_map_config();
    snprintf(c.basemap, sizeof(c.basemap), "%s", id);
    meshcore_map_set_config(&c);
}

static bool note_is(const char *text)
{
    for (int i = 0; i < 1500; ++i) { /* a provider pause runs in real time */
        lv_refr_now(display);
        run(40);
        if (strcmp(snapshot().note, text) == 0)
            return true;
        pause_ms(10);
    }
    fprintf(stderr, "note: « %s », expected « %s »\n", snapshot().note, text);
    return false;
}

int main(void)
{
    geo_size = make_png(geo_png, GEO_RGB, false);
    carto_size = make_png(carto_png, CARTO_RGB, true);
    mark_size = make_png(mark_png, MARK_RGB, true);
    lv_init();
    lv_tick_set_cb(clock_now);
    meshcore_trace_set_sink(sink);
    meshcore_trace_set(true);
    display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, frame, NULL, sizeof(frame), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush);

    /* As on the T480: no card, keys entered, Internet there. */
    meshcore_map_set_storage(NULL);
    static meshcore_keys_memory_t memory;
    static meshcore_keys_t keys;
    meshcore_key_backend_t ram = meshcore_keys_memory_backend(&memory);
    meshcore_keys_init(&keys, &ram, false);
    meshcore_map_set_keys(&keys);
    meshcore_http_transport_t t = {"fake", false, fake_get, NULL, NULL};
    CHECK(meshcore_map_set_transport(&t));
    CHECK(meshcore_keys_save(&keys, MESHCORE_KEY_GEOAPIFY, GEO_KEY) == MESHCORE_KEY_SAVED);
    CHECK(meshcore_keys_save(&keys, MESHCORE_KEY_CARTO, CARTO_KEY) == MESHCORE_KEY_SAVED);
    meshcore_map_keys_changed();
    select_basemap("geoapify/dark-matter-purple-roads");
    meshcore_map_set_network(true);

    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav && meshcore_navigation_select(nav, MESHCORE_TAB_MAP));
    map = meshcore_navigation_get_map(nav);
    CHECK(map != NULL);
    seen_phases = 0;
    const char *dump = getenv("MESHCORE_ACQ_DUMP"); /* frames of the sequence, for review */
    for (int i = 0; i < (dump ? 200 : 70); ++i) { /* the page appears; the sequence may already start */
        lv_refr_now(display);
        run(20);
        seen_phases |= 1 << snapshot().acquisition;
        if (dump != NULL && i % 8 == 0) {
            char path[512];
            snprintf(path, sizeof(path), "%s/acq_%03d.ppm", dump, i);
            FILE *f = fopen(path, "wb");
            CHECK(f);
            fprintf(f, "P6\n1280 720\n255\n");
            for (int p = 0; p < 1280 * 720; ++p) {
                uint16_t v = frame[p];
                uint8_t rgb[3] = {(uint8_t)((v >> 11) << 3), (uint8_t)(((v >> 5) & 63) << 2), (uint8_t)((v & 31) << 3)};
                fwrite(rgb, 1, 3, f);
            }
            fclose(f);
        }
        if (dump != NULL)
            pause_ms(15);
    }

    /* No GPS: the default position (Paris), zoom 12; tiles come by themselves. */
    meshcore_map_snapshot_t s = snapshot();
    CHECK(!s.storage && s.zoom == 12 && fabs(s.centre.latitude - 48.8566) < 1e-6);
    /* The tactical sequence: search while the tiles come, lock, then gone. */
    CHECK(until(watch_phases));
    CHECK((seen_phases & (1 << 1)) && (seen_phases & (1 << 2)) && !(seen_phases & (1 << 3)));
    s = snapshot();
    CHECK(s.tiles_memory == s.tiles_drawn && s.tiles_cache == 0); /* from RAM, no card */
    CHECK(strcmp(s.basemap, "geoapify/dark-matter-purple-roads") == 0 && strcmp(s.indicator, "EN LIGNE") == 0);
    lv_refr_now(display);
    CHECK(share_of(GEO_RGB) > 0.6); /* the pixels are there */
    CHECK(strcmp(s.note, "Powered by Geoapify • (c) OpenMapTiles • (c) OpenStreetMap contributors") == 0);
    meshcore_tiles_stats_t ts;
    meshcore_tiles_stats(s.tiles, &ts);
    CHECK(ts.from_memory >= 12 && ts.corrupt == 0);
    CHECK(__atomic_load_n(&bad_urls, __ATOMIC_SEQ_CST) == 0);
    unsigned int asked = __atomic_load_n(&calls, __ATOMIC_SEQ_CST);
    CHECK(asked >= 12);

    /* Same view again: from RAM, nothing asked. */
    run(400);
    CHECK(__atomic_load_n(&calls, __ATOMIC_SEQ_CST) == asked);
    /* A small pan (a few tiles): no sequence. */
    meshcore_map_pan(map, -200, 0);
    seen_phases = 0;
    CHECK(until(watch_phases) && seen_phases == 1);
    /* Panning east by four tiles: new tiles fetched and drawn. */
    meshcore_map_pan(map, -1024, 0);
    CHECK(until(all_drawn));
    CHECK(__atomic_load_n(&calls, __ATOMIC_SEQ_CST) > asked);
    lv_refr_now(display);
    CHECK(share_of(GEO_RGB) > 0.6);
    /* Zoom in: the lower zoom enlarged at once, then the real tiles. */
    CHECK(meshcore_map_zoom(map, 1));
    CHECK(until(all_drawn) && snapshot().zoom == 13);
    lv_refr_now(display);
    CHECK(share_of(GEO_RGB) > 0.6);

    /* Provider change: CARTO Dark Matter (palette PNG). */
    select_basemap("carto/dark_all");
    CHECK(until(all_drawn));
    s = snapshot();
    CHECK(strcmp(s.basemap, "carto/dark_all") == 0 && s.tiles_memory == s.tiles_drawn);
    lv_refr_now(display);
    CHECK(share_of(CARTO_RGB) > 0.6 && share_of(GEO_RGB) < 0.05); /* never mixed */
    CHECK(note_is("(c) OpenStreetMap contributors • (c) CARTO"));
    CHECK(__atomic_load_n(&bad_urls, __ATOMIC_SEQ_CST) == 0);

    /* Explanations instead of an empty map, each at a new place. */
    __atomic_store_n(&serve, SERVE_503, __ATOMIC_SEQ_CST);
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){43.6, 1.44}, 12, "TOULOUSE"));
    for (int i = 0; i < 300 && strstr(snapshot().note, "HTTP 503") == NULL; ++i) {
        lv_refr_now(display);
        run(40);
        pause_ms(10);
    }
    CHECK(strstr(snapshot().note, "CARTO en pause") != NULL && strstr(snapshot().note, "HTTP 503") != NULL);
    __atomic_store_n(&serve, SERVE_GARBAGE, __ATOMIC_SEQ_CST);
    /* The pause over, the tiles are asked again by themselves; they do not decode. */
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){45.75, 4.85}, 12, "LYON"));
    CHECK(note_is("CARTO Dark Matter : erreur de décodage des tuiles"));
    for (int i = 0; i < 300 && snapshot().acquisition != 3; ++i) { /* nothing came: ACQUISITION IMPOSSIBLE */
        lv_refr_now(display);
        run(40);
        pause_ms(5);
    }
    CHECK(snapshot().acquisition == 3);
    __atomic_store_n(&serve, SERVE_TILE, __ATOMIC_SEQ_CST);
    meshcore_map_set_network(false);
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){47.2, -1.55}, 12, "NANTES"));
    CHECK(note_is("Connexion indisponible • aucune carte locale"));
    meshcore_map_set_network(true);
    CHECK(until(all_drawn)); /* Internet back: the tiles come */
    CHECK(meshcore_keys_erase(&keys, MESHCORE_KEY_CARTO));
    meshcore_map_keys_changed();
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){50.63, 3.06}, 12, "LILLE"));
    CHECK(note_is("CARTO Dark Matter : clé API absente (Options > Carte)"));
    select_basemap("geoapify/dark-matter-purple-roads");
    __atomic_store_n(&serve, SERVE_429, __ATOMIC_SEQ_CST);
    CHECK(meshcore_map_set_view(map, (meshcore_geo_point_t){43.3, 5.37}, 12, "MARSEILLE"));
    for (int i = 0; i < 300 && strstr(snapshot().note, "en pause") == NULL; ++i) {
        lv_refr_now(display);
        run(40);
        pause_ms(10);
    }
    CHECK(strstr(snapshot().note, "Geoapify en pause") != NULL && strstr(snapshot().note, "HTTP 429") != NULL);
    __atomic_store_n(&serve, SERVE_TILE, __ATOMIC_SEQ_CST);

    /* Diagnostics: every step told, never a key. */
    CHECK(traced("fond : Geoapify Dark Matter violet") || traced("geoapify/dark-matter-purple-roads"));
    CHECK(traced("→ requête n°") && traced("← réponse n°") && traced("HTTP 200"));
    CHECK(traced("type « image/png »") && traced("PNG 256×256 RVB 8 bits") && traced("PNG 256×256 palette 8 bits"));
    CHECK(traced("décodée 256×256") && traced("gardée en mémoire") && traced("pas écrite sur la microSD (pas de microSD)"));
    CHECK(traced("prête pour le rendu (mémoire (téléchargée))") && traced("reçue : redessin demandé"));
    CHECK(traced("affichées (mémoire") && traced("centre 48.8566 2.3522, Z12"));
    CHECK(traced("HTTP 503") && traced("décodage impossible"));
    pthread_mutex_lock(&lines_lock);
    CHECK(strstr(lines, GEO_KEY) == NULL && strstr(lines, CARTO_KEY) == NULL && strstr(lines, "6dc7fb95") == NULL &&
          strstr(lines, "carto-key") == NULL && strstr(lines, "apiKey=") == NULL && strstr(lines, "key=") == NULL);
    pthread_mutex_unlock(&lines_lock);
    if (getenv("MESHCORE_TRACE_DUMP") != NULL)
        fputs(lines, stdout);

    lv_obj_delete(nav);
    meshcore_map_shutdown();
    meshcore_map_set_keys(NULL);
    meshcore_keys_deinit(&keys);
    meshcore_trace_set_sink(NULL);
    CHECK(lv_mem_test() == LV_RESULT_OK);
    lv_deinit();
    puts("Map pipeline without microSD: request, decoding, RAM, display, pan, zoom, provider change, notes and "
         "diagnostics passed");
    return EXIT_SUCCESS;
}
