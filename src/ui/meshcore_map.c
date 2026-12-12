#include "meshcore_map.h"
#include "meshcore_gps_link.h"
#include "app/meshcore_attr.h"
#include "app/meshcore_iplocate.h"
#include "meshcore_motion.h"
#include "app/meshcore_storage.h"
#include "app/meshcore_tile_fetch.h"
#include "app/meshcore_tile_cache.h"
#include "app/meshcore_tiles.h"
#include "app/meshcore_trace.h"
#include "meshcore_input.h"
#include "meshcore_clipboard.h"
#include "meshcore_map_acquire.h"
#include "meshcore_map_nodes.h"
#include "meshcore_map_reticle.h"
#include "meshcore_overlay.h"
#include "meshcore_tile_jpeg.h"
#include "meshcore_typography.h"
#include "meshcore_ui_common.h"
#include "meshcore_workspace.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* LVGL's image cache API (src/misc/cache/instance/lv_image_cache.h), not
 * exported by lvgl.h in this version. */
void lv_image_cache_drop(const void *src);

#define PAGE_COLOR 0x080810   /* page ground: the map fades into it */
#define TILE_SLOTS 32U        /* more than the 24 tiles of one 1280 × 720 view */
#define DOUBLE_TAP_MS 350U
#define DEFAULT_ZOOM 12U
#define POLL_MS 40U           /* finished tiles are picked up this often */
#define CARD_TICKS 25U        /* card presence looked at every 25 polls (1 s) */
#define RETRY_TICKS 375U      /* missing tiles asked again every 15 s online */
#define TAP_SLOP 12           /* pixels a finger may move and still tap */
#define GLIDE_MS 420U         /* recentring on a touched point or a position */
#define POSITION_ZOOM 14U     /* at least this close when going to a new position */
#define STATS_MS 10000U       /* drawing figures in the log this often (0.9.2) */
#define APPROX_ZOOM 11U       /* at least this close on an approximate position */
#define APPROX_RADIUS_M 5000.0 /* the zone drawn around it: a town */
#define APPROX_RETRY_MS 600000U /* a failed request: again 10 min later */

typedef struct {
    lv_obj_t *workspace, *map, *zoom_in, *zoom_out, *recentre, *status, *note;
    lv_timer_t *timer;
    meshcore_tiles_t *tiles;           /* NULL: no memory, graticule only */
    lv_image_dsc_t images[TILE_SLOTS]; /* one descriptor per tile drawn in a frame */
    double cx, cy;                     /* centre, world pixels at zoom */
    unsigned int zoom, home_zoom;
    meshcore_geo_point_t home;
    char label[48];
    unsigned int drawn, from_cache, from_memory, from_parent, missing, pending;
    unsigned int traced[6]; /* last frame told by the diagnostics */
    meshcore_acquire_t acquire; /* tactical loading sequence */
    uint32_t last_tap, ticks;
    int32_t wheel; /* wheel pixels short of a zoom step */
    bool compact;
    /* Reticle on the position (none until there is one). */
    meshcore_reticle_t reticle;
    uint32_t reticle_serial; /* position serial it locked on */
    int satellites_shown;    /* GPS satellites on the status line, -1: GPS off */
    unsigned int gps_shown;  /* GPS state and satellites in view on the status line (0.9.2) */
    lv_area_t reticle_area;  /* drawn there last frame */
    bool reticle_drawn;
    /* Touch: a tap waits DOUBLE_TAP_MS for a second one (zoom). */
    lv_point_t press, tap_point;
    int32_t moved;
    bool card_at_press, tap_pending;
    uint32_t tap_time;
    /* Recentring glide, world pixels at the current zoom. */
    double from_x, from_y, to_x, to_y;
    /* Coordinates card of a long press. */
    lv_obj_t *card, *card_title, *card_coords, *card_line, *card_copy, *card_use, *card_close;
    meshcore_geo_point_t card_point;
    /* MeshCore nodes with a position (meshcore_map_nodes.h). */
    meshcore_model_t *model;
    uint32_t model_revision;
    meshcore_map_node_spot_t spots[MESHCORE_MAP_NODES_MAX]; /* drawn last frame, for touches */
    unsigned int spot_count, labels;
    int selected; /* node of the open card, -1 none */
    /* 0.9.2: LVGL renders the screen in bands (36 lines on the Tab5) and
     * calls draw_map for each. What a view needs (where the markers go,
     * which names fit, measured texts) is worked out once per view; each
     * band only draws what crosses it (0.9.1 measured the names again in
     * each of the 20 bands: half the time of a frame). */
    struct {
        double cx, cy;
        unsigned int zoom;
        lv_area_t area;
        uint32_t nodes, minute;
        int selected;
        bool bare, valid;
    } view;
    bool spot_stale[MESHCORE_MAP_NODES_MAX];
    struct {
        lv_area_t box;
        char text[MESHCORE_MAP_NODES_LABEL_SIZE];
        bool stale;
    } names[MESHCORE_MAP_NODES_MAX];
    unsigned int name_count;
    uint32_t nodes_signature; /* what the drawn nodes look like (positions, names, kinds) */
    bool dragging;            /* a finger moves the map: markers only, names after */
    /* Tiles not yet at their best last frame (waited for, or a lower zoom
     * enlarged): a tile that arrives redraws only those places. */
    lv_area_t redo[TILE_SLOTS];
    unsigned int redo_count;
    uint64_t wanted_keys[TILE_SLOTS]; /* told to the downloader last */
    unsigned int wanted_count;
    char wanted_basemap[48];
    /* Drawing figures for the log (0.9.2). */
    uint32_t stats_since;
    unsigned int stat_calls, stat_tiles, stat_full, stat_partial;
} map_t;

/* Shared by the map and Options > Carte: the card, the settings, the
 * basemaps found and the one shown. */
static struct {
    char root[MESHCORE_STORAGE_PATH_SIZE]; /* card root, "" for none */
    meshcore_storage_t card;
    meshcore_map_config_t config;
    bool config_ready;
    char config_saved[MESHCORE_MAP_CONFIG_FILE_MAX + 1]; /* core5/config/map.txt as last read or written */
    meshcore_basemap_list_t basemaps;
    meshcore_basemap_t current;
    bool has_current;
    bool network;     /* Internet reachable */
    map_t *live;      /* the map on screen */
    meshcore_fetcher_t *fetcher; /* NULL: no network transport (tests) */
    bool transport_real;
    meshcore_quota_t quota;      /* Geoapify, 3000 credits a day */
    char pause[96];              /* provider paused, for the note */
    char problem[96];            /* last tile the provider did not give, cleared by a tile */
    bool decode_failed;          /* ... because it did not decode */
    meshcore_tile_memory_t memory; /* tiles downloaded in this session (RAM) */
    bool memory_ready;
    /* Position: GPS fix, pointed position (session), which came last. */
    meshcore_geo_point_t gps, pointed;
    bool gps_fix, pointed_set;
    uint32_t order, fixed_order, pointed_order, position_serial;
    meshcore_map_position_t last; /* what position_touch() saw last */
    /* Approximate position from the Internet address (0.9.2). */
    meshcore_http_transport_t transport; /* the downloader's, for one more request */
    meshcore_iplocate_t locate;
    bool locate_ready, locate_refused, approx_set;
    meshcore_geo_point_t approx;
    char approx_place[MESHCORE_IPLOCATE_CITY_SIZE];
    uint32_t locate_next; /* lv tick of the next try, 0: as soon as it may */
} shared MESHCORE_PSRAM_BSS; /* about 29 KB */

/* Downloaded tiles in RAM: what makes them appear, with or without a card.
 * Never destroyed (its lock outlives every user); emptied at shutdown. */
static meshcore_tile_memory_t *tile_memory(void)
{
    if (!shared.memory_ready)
        shared.memory_ready = meshcore_tile_memory_init(&shared.memory, 0);
    return shared.memory_ready ? &shared.memory : NULL;
}

static void push_keys(void);
static void resume_job(void);
static void update_online(void);

static void ensure_config(void)
{
    if (!shared.config_ready) {
        meshcore_map_config_defaults(&shared.config);
        shared.config_ready = true;
    }
}

/* ---- Settings kept on the microSD (core5/config/map.txt, 0.6.10) ----------
 * Until 0.6.9 Options > Carte lived in RAM only: every restart went back to
 * Geoapify Dark Matter, and a CARTO key looked lost ("clé API absente").
 * Read when the card is known (before the screens), written when changed.
 * No key in it: the keys stay sealed in core5/keys.bin. */
static bool config_path(char *out, size_t size, bool folder)
{
    if (!shared.root[0] || !shared.card.present)
        return false;
    int n = snprintf(out, size, folder ? "%s/core5/config" : "%s/core5/config/map.txt", shared.root);
    return n > 0 && (size_t)n < size;
}

static void load_config(void)
{
    char path[MESHCORE_STORAGE_PATH_SIZE + 32];
    static uint8_t text[MESHCORE_MAP_CONFIG_FILE_MAX + 1];
    size_t size = 0;
    if (!config_path(path, sizeof(path), false) || !meshcore_storage_read(path, text, sizeof(text) - 1, &size))
        return; /* no file yet: the settings stay as they are */
    text[size] = '\0';
    meshcore_map_config_t c;
    meshcore_map_config_defaults(&c);
    if (!meshcore_map_config_parse_file((const char *)text, &c)) {
        meshcore_notice("carte", "réglages : core5/config/map.txt illisible, ignoré");
        return;
    }
    shared.config = c;
    shared.config_ready = true;
    snprintf(shared.config_saved, sizeof(shared.config_saved), "%s", (const char *)text);
    meshcore_notice("carte", "réglages relus de la microSD : fond %s", c.basemap[0] ? c.basemap : "par défaut");
}

static void save_config(void)
{
    char path[MESHCORE_STORAGE_PATH_SIZE + 32], dir[MESHCORE_STORAGE_PATH_SIZE + 32];
    char text[MESHCORE_MAP_CONFIG_FILE_MAX];
    size_t n = meshcore_map_config_compose_file(&shared.config, text, sizeof(text));
    if (n == 0 || strcmp(text, shared.config_saved) == 0 || !config_path(path, sizeof(path), false) ||
        !config_path(dir, sizeof(dir), true))
        return; /* unchanged, or no card */
    if (meshcore_storage_make_dirs(dir) && meshcore_storage_write_atomic(path, text, n)) {
        snprintf(shared.config_saved, sizeof(shared.config_saved), "%s", text);
        meshcore_notice("carte", "réglages enregistrés sur la microSD : fond %s",
                       shared.config.basemap[0] ? shared.config.basemap : "par défaut");
    } else {
        meshcore_notice("carte", "réglages : écriture de core5/config/map.txt impossible");
    }
}

/* No basemap chosen yet: tiles on the card first, then the provider whose key
 * is entered (a CARTO key alone gives CARTO, not a Geoapify map without key). */
static const meshcore_basemap_t *default_basemap(void)
{
    const meshcore_basemap_t *d = meshcore_basemap_default(&shared.basemaps);
    if (d != NULL && d->local)
        return d;
    const meshcore_keys_t *k = meshcore_map_keys();
    if (!meshcore_keys_has(k, MESHCORE_KEY_GEOAPIFY) && meshcore_keys_has(k, MESHCORE_KEY_CARTO)) {
        const meshcore_basemap_t *c = meshcore_basemap_find(&shared.basemaps, "carto/dark_all");
        if (c != NULL && c->usable)
            return c;
    }
    return d;
}

/* Scans the card and picks the basemap of the settings (else the default). */
static void select_basemap(void)
{
    ensure_config();
    meshcore_basemap_scan(shared.root[0] && shared.card.present ? shared.root : NULL, &shared.basemaps);
    const meshcore_basemap_t *b = meshcore_basemap_find(&shared.basemaps, shared.config.basemap);
    if (b == NULL || !b->usable)
        b = default_basemap();
    shared.has_current = b != NULL;
    if (b != NULL)
        shared.current = *b;
}

void meshcore_map_set_storage(const char *root)
{
    if (root == NULL || !meshcore_storage_init(&shared.card, root))
        memset(&shared.card, 0, sizeof(shared.card));
    snprintf(shared.root, sizeof(shared.root), "%s", root != NULL && shared.card.root[0] ? root : "");
    ensure_config();
    load_config(); /* the basemap of last time, before the first tile is asked */
    select_basemap();
}

static map_t *state(lv_obj_t *map) { return map ? lv_obj_get_user_data(map) : NULL; }

/* ---- Drawing ------------------------------------------------------------------- */

static void line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t width, uint32_t color,
                 lv_opa_t opa)
{
    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.color = lv_color_hex(color);
    l.opa = opa;
    l.width = width;
    l.p1.x = x1;
    l.p1.y = y1;
    l.p2.x = x2;
    l.p2.y = y2;
    lv_draw_line(layer, &l);
}

static void tag(map_t *s, lv_layer_t *layer, int32_t x, int32_t y, const char *text)
{
    lv_draw_label_dsc_t l;
    lv_draw_label_dsc_init(&l);
    l.font = s->compact ? meshcore_typography_micro() : meshcore_typography_mono();
    l.color = lv_color_hex(0xA996D6);
    l.opa = 170;
    l.text = text;
    l.text_local = 1;
    lv_area_t area = {x, y, x + 120, y + 16};
    lv_draw_label(layer, &l, &area);
}

/* Graticule: lines of latitude and longitude about every 100 px or more,
 * every fifth one brighter, with their values; always drawn, over the
 * tiles too, as on a military map. */
static void graticule(map_t *s, lv_layer_t *layer, const lv_area_t *a, double left, double top)
{
    static const double steps[] = {10, 5, 2, 1, 0.5, 0.2, 0.1, 0.05, 0.02, 0.01, 0.005, 0.002, 0.001};
    double world = meshcore_geo_world_size(s->zoom), step = steps[0];
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i)
        if (steps[i] / 360.0 * world >= (s->compact ? 60.0 : 100.0))
            step = steps[i];
    int32_t w = lv_area_get_width(a), h = lv_area_get_height(a);
    int decimals = step >= 1 ? 0 : step >= 0.1 ? 1 : step >= 0.01 ? 2 : 3;
    int32_t inset = s->compact ? 40 : 112; /* clear of the faded edge */
    meshcore_geo_point_t nw = meshcore_geo_from_pixel(left, top, s->zoom);
    meshcore_geo_point_t se = meshcore_geo_from_pixel(left + w, top + h, s->zoom);
    char text[24];
    double lon0 = floor(nw.longitude / step) * step;
    for (int k = 0; k < 64; ++k) {
        double lon = lon0 + k * step, px, py;
        if (lon > se.longitude + step || lon > 180.0)
            break;
        if (!meshcore_geo_to_pixel((meshcore_geo_point_t){0, lon}, s->zoom, &px, &py))
            continue;
        int32_t x = a->x1 + (int32_t)lround(px - left);
        bool major = labs(lround(lon / step)) % 5 == 0;
        line(layer, x, a->y1, x, a->y2, 1, 0x9A6BE8, major ? 110 : 55);
        snprintf(text, sizeof(text), "%.*f°%c", decimals, fabs(lon), lon < 0 ? 'W' : 'E');
        if (x > a->x1 + inset && x < a->x2 - inset - 60)
            tag(s, layer, x + 4, a->y2 - inset, text);
    }
    double lat0 = floor(se.latitude / step) * step;
    for (int k = 0; k < 64; ++k) {
        double lat = lat0 + k * step, px, py;
        if (lat > nw.latitude + step || lat > 85.0)
            break;
        if (lat < -85.0 || !meshcore_geo_to_pixel((meshcore_geo_point_t){lat, 0}, s->zoom, &px, &py))
            continue;
        int32_t y = a->y1 + (int32_t)lround(py - top);
        bool major = labs(lround(lat / step)) % 5 == 0;
        line(layer, a->x1, y, a->x2, y, 1, 0x9A6BE8, major ? 110 : 55);
        snprintf(text, sizeof(text), "%.*f°%c", decimals, fabs(lat), lat < 0 ? 'S' : 'N');
        if (y > a->y1 + inset * 2 && y < a->y2 - inset - 20)
            tag(s, layer, a->x1 + inset, y - 16, text);
    }
}

/* Edges: four bands from the page colour to transparent, so the map
 * dissolves into the page. */
static void fade(map_t *s, lv_layer_t *layer, const lv_area_t *a)
{
    int32_t band = s->compact ? 36 : 96;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0].color = lv_color_hex(PAGE_COLOR);
    d.bg_grad.stops[1].color = lv_color_hex(PAGE_COLOR);
    d.bg_grad.stops[0].frac = 0;
    d.bg_grad.stops[1].frac = 255;
    const struct {
        lv_grad_dir_t dir;
        bool reverse;
        lv_area_t area;
    } bands[] = {
        {LV_GRAD_DIR_VER, false, {a->x1, a->y1, a->x2, a->y1 + band * 2}}, /* deeper at the top: titles */
        {LV_GRAD_DIR_VER, true, {a->x1, a->y2 - band, a->x2, a->y2}},
        {LV_GRAD_DIR_HOR, false, {a->x1, a->y1, a->x1 + band, a->y2}},
        {LV_GRAD_DIR_HOR, true, {a->x2 - band, a->y1, a->x2, a->y2}},
    };
    for (size_t i = 0; i < sizeof(bands) / sizeof(bands[0]); ++i) {
        d.bg_grad.dir = bands[i].dir;
        d.bg_grad.stops[0].opa = bands[i].reverse ? LV_OPA_TRANSP : LV_OPA_COVER;
        d.bg_grad.stops[1].opa = bands[i].reverse ? LV_OPA_COVER : LV_OPA_TRANSP;
        lv_draw_rect(layer, &d, &bands[i].area);
    }
}

/* Scale bar: a round length (1, 2 or 5 × 10^n m) of 60 to 150 px. */
static void scale_bar(map_t *s, lv_layer_t *layer, int32_t x, int32_t y)
{
    meshcore_geo_point_t c = meshcore_geo_from_pixel(s->cx, s->cy, s->zoom);
    double mpp = meshcore_geo_metres_per_pixel(c.latitude, s->zoom), metres = 1;
    double target = mpp * (s->compact ? 70 : 120);
    while (metres * 10 <= target)
        metres *= 10;
    if (metres * 5 <= target)
        metres *= 5;
    else if (metres * 2 <= target)
        metres *= 2;
    int32_t len = (int32_t)lround(metres / mpp);
    line(layer, x, y, x + len, y, 2, 0xD9C4FF, LV_OPA_COVER);
    line(layer, x, y - 5, x, y + 1, 2, 0xD9C4FF, LV_OPA_COVER);
    line(layer, x + len, y - 5, x + len, y + 1, 2, 0xD9C4FF, LV_OPA_COVER);
    char text[24];
    if (metres >= 1000)
        snprintf(text, sizeof(text), "%g km", metres / 1000);
    else
        snprintf(text, sizeof(text), "%g m", metres);
    lv_draw_label_dsc_t l;
    lv_draw_label_dsc_init(&l);
    l.font = s->compact ? meshcore_typography_micro() : meshcore_typography_mono();
    l.color = lv_color_hex(0xD9C4FF);
    l.text = text;
    l.text_local = 1;
    lv_area_t area = {x, y - 22, x + 160, y - 6};
    lv_draw_label(layer, &l, &area);
}

/* ---- Position --------------------------------------------------------------------- */

static void current_position(meshcore_map_position_t *p)
{
    ensure_config();
    memset(p, 0, sizeof(*p));
    p->gps_fix = shared.gps_fix;
    if (shared.config.gps_enabled && shared.gps_fix) {
        p->source = MESHCORE_MAP_POSITION_GPS;
        p->point = shared.gps;
    } else if (shared.config.fixed_set && (!shared.pointed_set || shared.fixed_order >= shared.pointed_order)) {
        p->source = MESHCORE_MAP_POSITION_FIXED;
        p->point = shared.config.fixed;
    } else if (shared.pointed_set) {
        p->source = MESHCORE_MAP_POSITION_POINTED;
        p->point = shared.pointed;
    } else if (shared.approx_set && shared.config.ip_position) {
        p->source = MESHCORE_MAP_POSITION_APPROX;
        p->point = shared.approx;
        snprintf(p->place, sizeof(p->place), "%s", shared.approx_place);
    }
    p->serial = shared.position_serial;
}

/* A new serial when what the reticle shows changed. True then. */
static bool position_touch(void)
{
    meshcore_map_position_t p;
    current_position(&p);
    if (p.source == shared.last.source && p.point.latitude == shared.last.point.latitude &&
        p.point.longitude == shared.last.point.longitude)
        return false;
    shared.last = p;
    ++shared.position_serial;
    return true;
}

void meshcore_map_position(meshcore_map_position_t *out)
{
    if (out == NULL)
        return;
    position_touch();
    current_position(out);
}

/* World pixel of a screen point of the map. */
static void screen_to_world(map_t *s, lv_point_t p, double *fx, double *fy)
{
    lv_area_t a;
    lv_obj_get_coords(s->map, &a);
    *fx = s->cx + (p.x - (a.x1 + lv_area_get_width(&a) / 2));
    *fy = s->cy + (p.y - (a.y1 + lv_area_get_height(&a) / 2));
}

static meshcore_geo_point_t screen_to_geo(map_t *s, lv_point_t p)
{
    double fx, fy;
    screen_to_world(s, p, &fx, &fy);
    double world = meshcore_geo_world_size(s->zoom);
    fx = fmod(fx, world);
    if (fx < 0)
        fx += world;
    return meshcore_geo_from_pixel(fx, fy, s->zoom);
}

/* Screen point of a position, on the copy of the world nearest the centre;
 * false when far off the view. */
static bool geo_to_screen(map_t *s, const lv_area_t *a, meshcore_geo_point_t g, int32_t *x, int32_t *y)
{
    double px, py;
    if (!meshcore_geo_to_pixel(g, s->zoom, &px, &py))
        return false;
    double world = meshcore_geo_world_size(s->zoom), dx = fmod(px - s->cx, world);
    if (dx > world / 2)
        dx -= world;
    if (dx < -world / 2)
        dx += world;
    double sx = a->x1 + lv_area_get_width(a) / 2 + dx, sy = a->y1 + lv_area_get_height(a) / 2 + (py - s->cy);
    if (sx < a->x1 - 400 || sx > a->x2 + 400 || sy < a->y1 - 400 || sy > a->y2 + 400)
        return false;
    *x = (int32_t)lround(sx);
    *y = (int32_t)lround(sy);
    return true;
}

static void refresh(map_t *s);

static void glide_exec(void *var, int32_t v)
{
    map_t *s = var;
    double f = (double)v / 1024.0;
    s->cx = s->from_x + (s->to_x - s->from_x) * f;
    s->cy = s->from_y + (s->to_y - s->from_y) * f;
    refresh(s);
}

static void glide_done(lv_anim_t *a)
{
    map_t *s = lv_anim_get_user_data(a);
    double world = meshcore_geo_world_size(s->zoom);
    s->cx = fmod(s->cx, world); /* back on the main copy of the world */
    if (s->cx < 0)
        s->cx += world;
    refresh(s);
}

static void glide_stop(map_t *s) { lv_anim_delete(s, glide_exec); }

/* Recentres on g, gliding; zoom 0 keeps the zoom (else at least that). */
static void glide_to(map_t *s, meshcore_geo_point_t g, unsigned int zoom)
{
    if (s == NULL || !meshcore_geo_valid(g))
        return;
    glide_stop(s);
    if (zoom > s->zoom && zoom <= MESHCORE_GEO_MAX_ZOOM) {
        double k = ldexp(1.0, (int)zoom - (int)s->zoom);
        s->cx *= k;
        s->cy *= k;
        s->zoom = zoom;
    }
    double tx, ty, world = meshcore_geo_world_size(s->zoom);
    meshcore_geo_to_pixel(g, s->zoom, &tx, &ty);
    if (tx - s->cx > world / 2)
        tx -= world;
    else if (tx - s->cx < -world / 2)
        tx += world;
    s->from_x = s->cx;
    s->from_y = s->cy;
    s->to_x = tx;
    s->to_y = ty;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s);
    lv_anim_set_user_data(&a, s);
    lv_anim_set_exec_cb(&a, glide_exec);
    lv_anim_set_values(&a, 0, 1024);
    lv_anim_set_duration(&a, GLIDE_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, glide_done);
    /* Without animations (the Tab5), or no memory: jump. */
    if (!meshcore_motion_animated() || lv_anim_start(&a) == NULL) {
        s->cx = tx;
        s->cy = ty;
        glide_done(&a);
    }
}

bool meshcore_map_point_at(meshcore_geo_point_t g)
{
    if (!meshcore_geo_valid(g) || fabs(g.latitude) > MESHCORE_GEO_MAX_LATITUDE)
        return false;
    shared.pointed = g;
    shared.pointed_set = true;
    shared.pointed_order = ++shared.order;
    position_touch();
    meshcore_trace("position", "position pointée sur la carte");
    if (shared.live != NULL)
        glide_to(shared.live, g, 0);
    return true;
}

void meshcore_map_gps_lost(void)
{
    if (!shared.gps_fix)
        return;
    shared.gps_fix = false;
    position_touch();
    meshcore_trace("position", "GPS : position perdue");
}

/* An approximate position (0.9.2): no reticle, which would claim a precise
 * point, but a soft zone the size of a town, its centre, and what it is. */
static void approx_zone(map_t *s, lv_layer_t *layer, int32_t x, int32_t y, const meshcore_map_position_t *pos)
{
    double mpp = meshcore_geo_metres_per_pixel(pos->point.latitude, s->zoom);
    int32_t r = mpp > 0 ? (int32_t)lround(APPROX_RADIUS_M / mpp) : 40;
    int32_t smallest = s->compact ? 24 : 40, largest = s->compact ? 120 : 260;
    r = r < smallest ? smallest : r > largest ? largest : r;
    lv_area_t disc = {x - r, y - r, x + r, y + r};
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(0xAE72FD);
    d.bg_opa = 38;
    d.border_color = lv_color_hex(0xC99AFF);
    d.border_width = 2;
    d.border_opa = 170;
    lv_draw_rect(layer, &d, &disc);
    lv_area_t dot = {x - 5, y - 5, x + 5, y + 5};
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(0xE9DAFF);
    d.border_color = lv_color_hex(0x080711);
    d.border_width = 2;
    lv_draw_rect(layer, &d, &dot);
    char text[96];
    snprintf(text, sizeof(text), "%s%s%s", "ZONE APPROXIMATIVE", pos->place[0] ? " • " : "", pos->place);
    for (char *c = text; *c != '\0'; ++c) /* the town in capitals too (ASCII letters) */
        if (*c >= 'a' && *c <= 'z')
            *c = (char)(*c - 'a' + 'A');
    lv_draw_label_dsc_t l;
    lv_draw_label_dsc_init(&l);
    l.font = s->compact ? meshcore_typography_micro() : meshcore_typography_mono();
    l.color = lv_color_hex(0xE9DAFF);
    l.align = LV_TEXT_ALIGN_CENTER;
    l.text = text;
    l.text_local = 1;
    int32_t half = s->compact ? 110 : 200;
    lv_area_t where = {x - half, y + r + 6, x + half, y + r + 6 + l.font->line_height};
    lv_draw_label(layer, &l, &where);
}

/* Reticle and the square of a long press, over the tiles. */
static void position_marks(map_t *s, lv_layer_t *layer, const lv_area_t *a)
{
    int32_t x, y;
    uint32_t now = lv_tick_get();
    if (s->card != NULL && !lv_obj_is_hidden(s->card) && s->selected < 0 && geo_to_screen(s, a, s->card_point, &x, &y))
        meshcore_reticle_draw_square(layer, x, y, s->compact, now);
    meshcore_map_position_t pos;
    current_position(&pos);
    s->reticle_drawn = false;
    if (pos.source == MESHCORE_MAP_POSITION_NONE || !s->reticle.locked_once || !geo_to_screen(s, a, pos.point, &x, &y))
        return;
    if (pos.source == MESHCORE_MAP_POSITION_APPROX) {
        approx_zone(s, layer, x, y, &pos);
        return;
    }
    char coords[MESHCORE_GEO_TEXT_SIZE];
    meshcore_geo_format(pos.point, coords);
    meshcore_reticle_kind_t kind = pos.source == MESHCORE_MAP_POSITION_GPS     ? MESHCORE_RETICLE_GPS
                                   : pos.source == MESHCORE_MAP_POSITION_FIXED ? MESHCORE_RETICLE_FIXED
                                                                               : MESHCORE_RETICLE_POINTED;
    lv_area_t room = *a; /* the plate keeps clear of the zoom column and the edges */
    room.x1 += s->compact ? 8 : 24;
    room.x2 -= s->compact ? 56 : 120;
    meshcore_reticle_draw(&s->reticle, layer, x, y, s->compact, kind, coords, &room, now);
    meshcore_reticle_area(x, y, s->compact, &s->reticle_area);
    s->reticle_drawn = true;
}

/* Nodes with an advertised position, over the tiles and under the reticle:
 * markers first, then names where they fit (no names below zoom 9 when
 * many nodes crowd the view). */
/* Whether box crosses the band LVGL renders now. */
static bool in_band(const lv_layer_t *layer, const lv_area_t *box)
{
    const lv_area_t *c = &layer->_clip_area;
    return box->x1 <= c->x2 && c->x1 <= box->x2 && box->y1 <= c->y2 && c->y1 <= box->y2;
}

/* Where the markers and names of this view go, worked out once per view
 * (s->view), not in every band. */
static void place_nodes(map_t *s, const lv_area_t *a)
{
    uint32_t now = 0;
    bool have_now = s->model != NULL && meshcore_model_now(s->model, &now);
    uint32_t minute = have_now ? now / 60000U : 0;
    if (s->view.valid && s->view.cx == s->cx && s->view.cy == s->cy && s->view.zoom == s->zoom &&
        s->view.area.x1 == a->x1 && s->view.area.y1 == a->y1 && s->view.area.x2 == a->x2 &&
        s->view.area.y2 == a->y2 && s->view.nodes == s->nodes_signature && s->view.minute == minute &&
        s->view.selected == s->selected && s->view.bare == s->dragging)
        return;
    s->view.valid = true;
    s->view.cx = s->cx;
    s->view.cy = s->cy;
    s->view.zoom = s->zoom;
    s->view.area = *a;
    s->view.nodes = s->nodes_signature;
    s->view.minute = minute;
    s->view.selected = s->selected;
    s->view.bare = s->dragging;
    s->spot_count = 0;
    s->name_count = 0;
    s->labels = 0;
    if (s->model == NULL)
        return;
    size_t count = meshcore_model_node_count(s->model);
    lv_area_t near = *a;
    int32_t margin = meshcore_map_node_radius(s->compact) + 8;
    near.x1 -= margin;
    near.y1 -= margin;
    near.x2 += margin;
    near.y2 += margin;
    for (size_t i = 0; i < count && s->spot_count < MESHCORE_MAP_NODES_MAX; ++i) {
        const meshcore_node_t *n = meshcore_model_node(s->model, i);
        if (n == NULL || !n->has_location)
            continue;
        meshcore_geo_point_t g = {n->latitude_e6 / 1e6, n->longitude_e6 / 1e6};
        int32_t x, y;
        if (!geo_to_screen(s, a, g, &x, &y) || x < near.x1 || x > near.x2 || y < near.y1 || y > near.y2)
            continue;
        s->spot_stale[s->spot_count] = have_now && (int32_t)(now - n->last_heard_ms) > 0 &&
                                       now - n->last_heard_ms > MESHCORE_MAP_NODES_STALE_MS;
        s->spots[s->spot_count++] = (meshcore_map_node_spot_t){x, y, (uint16_t)i};
    }
    if (s->dragging || (s->zoom < 9 && s->spot_count > 12))
        return; /* moving: names once the finger is off; crowded: none */
    lv_area_t placed[MESHCORE_MAP_NODES_MAX];
    unsigned int placed_count = 0;
    lv_area_t clip = *a;
    clip.x2 -= s->compact ? 48 : 110; /* clear of the zoom column */
    for (unsigned int k = 0; k < s->spot_count; ++k) {
        const meshcore_node_t *n = meshcore_model_node(s->model, s->spots[k].index);
        if (n == NULL)
            continue;
        if (meshcore_map_node_label_place(s->spots[k].x, s->spots[k].y, n->name, s->compact, placed, &placed_count,
                                          MESHCORE_MAP_NODES_MAX, &clip, s->names[s->name_count].text,
                                          &s->names[s->name_count].box)) {
            s->names[s->name_count].stale = s->spot_stale[k];
            ++s->name_count;
        }
    }
    s->labels = s->name_count;
}

/* Nodes with an advertised position, over the tiles and under the reticle:
 * markers first, then names where they fit (no names below zoom 9 when
 * many nodes crowd the view, none while the map is dragged). */
static void node_marks(map_t *s, lv_layer_t *layer, const lv_area_t *a)
{
    place_nodes(s, a);
    int32_t r = meshcore_map_node_radius(s->compact) + 4;
    for (unsigned int k = 0; k < s->spot_count; ++k) {
        lv_area_t box = {s->spots[k].x - r, s->spots[k].y - r, s->spots[k].x + r, s->spots[k].y + r};
        if (!in_band(layer, &box))
            continue;
        const meshcore_node_t *n = meshcore_model_node(s->model, s->spots[k].index);
        if (n != NULL)
            meshcore_map_node_marker(layer, s->spots[k].x, s->spots[k].y, n->type, s->compact, n->pending,
                                     s->spot_stale[k], s->selected == (int)s->spots[k].index);
    }
    for (unsigned int k = 0; k < s->name_count; ++k)
        if (in_band(layer, &s->names[k].box))
            meshcore_map_node_label_draw(layer, &s->names[k].box, s->names[k].text, s->compact, s->names[k].stale);
}

static void draw_map(lv_event_t *e)
{
    map_t *s = lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (s == NULL || layer == NULL)
        return;
    lv_area_t a;
    lv_obj_get_coords(s->map, &a);
    int32_t w = lv_area_get_width(&a), h = lv_area_get_height(&a);
    double left = s->cx - w / 2.0, top = s->cy - h / 2.0;
    double world = meshcore_geo_world_size(s->zoom);
    lv_draw_rect_dsc_t ground;
    lv_draw_rect_dsc_init(&ground);
    ground.bg_color = lv_color_hex(0x06060B);
    /* The ground only where no tile covers it (0.9.2: it was filled under
     * the whole map, then covered by the tiles: a third of a frame). */
    bool beyond = false; /* rows beyond the poles are on screen */

    /* Tiles of the view, centre first (asked first, read first); none is
     * read here: the worker does, and the timer redraws when it is done. */
    s->drawn = s->from_cache = s->from_memory = s->from_parent = s->missing = s->pending = 0;
    long tx0 = (long)floor(left / MESHCORE_TILE_SIDE), ty0 = (long)floor(top / MESHCORE_TILE_SIDE);
    long tx1 = (long)floor((left + w - 1) / MESHCORE_TILE_SIDE), ty1 = (long)floor((top + h - 1) / MESHCORE_TILE_SIDE);
    long n = (long)(world / MESHCORE_TILE_SIDE);
    struct {
        long tx, ty;
        double d;
    } order[TILE_SLOTS];
    unsigned int wanted = 0;
    for (long ty = ty0; ty <= ty1; ++ty)
        for (long tx = tx0; tx <= tx1 && wanted < TILE_SLOTS; ++tx) {
            if (ty < 0 || ty >= n) {
                beyond = true;
                continue; /* beyond the poles: ground only */
            }
            double dx = (tx + 0.5) * MESHCORE_TILE_SIDE - s->cx, dy = (ty + 0.5) * MESHCORE_TILE_SIDE - s->cy;
            unsigned int k = wanted++;
            while (k > 0 && order[k - 1].d > dx * dx + dy * dy) { /* insertion by distance */
                order[k] = order[k - 1];
                --k;
            }
            order[k].tx = tx;
            order[k].ty = ty;
            order[k].d = dx * dx + dy * dy;
        }
    ++s->stat_calls;
    s->redo_count = 0;
    if ((tx1 - tx0 + 1) * (ty1 - ty0 + 1) > (long)TILE_SLOTS)
        beyond = true; /* more places than slots (never at 1280 x 720): the ground under all */
    if (beyond || wanted == 0)
        lv_draw_rect(layer, &ground, &a);
    if (s->tiles != NULL)
        meshcore_tiles_begin_frame(s->tiles);
    for (unsigned int i = 0; i < wanted; ++i) {
        long tx = order[i].tx, ty = order[i].ty, wx = ((tx % n) + n) % n; /* wraps around the antimeridian */
        int32_t x = a.x1 + (int32_t)lround(tx * (double)MESHCORE_TILE_SIDE - left);
        int32_t y = a.y1 + (int32_t)lround(ty * (double)MESHCORE_TILE_SIDE - top);
        lv_area_t where = {x, y, x + MESHCORE_TILE_SIDE - 1, y + MESHCORE_TILE_SIDE - 1};
        meshcore_tile_info_t info = {MESHCORE_TILE_STATE_NONE, MESHCORE_TILE_SOURCE_NONE, MESHCORE_TILE_SOURCE_NONE, 0};
        const uint16_t *pixels =
            s->tiles != NULL ? meshcore_tiles_get(s->tiles, s->zoom, (uint32_t)wx, (uint32_t)ty, &info) : NULL;
        if (pixels == NULL || info.source == MESHCORE_TILE_SOURCE_PARENT)
            s->redo[s->redo_count++] = where; /* not at its best yet: redrawn when it comes */
        if (pixels == NULL) {
            if (info.state == MESHCORE_TILE_STATE_PENDING)
                ++s->pending;
            else
                ++s->missing;
            if (!beyond && in_band(layer, &where))
                lv_draw_rect(layer, &ground, &where);
            continue;
        }
        lv_image_dsc_t *img = &s->images[s->drawn++];
        memset(img, 0, sizeof(*img));
        img->header.magic = LV_IMAGE_HEADER_MAGIC;
        img->header.cf = LV_COLOR_FORMAT_RGB565;
        img->header.w = MESHCORE_TILE_SIDE;
        img->header.h = MESHCORE_TILE_SIDE;
        img->header.stride = MESHCORE_TILE_SIDE * 2;
        img->data_size = MESHCORE_TILE_BYTES;
        img->data = (const uint8_t *)pixels;
        if (info.source == MESHCORE_TILE_SOURCE_CACHE ||
            (info.source == MESHCORE_TILE_SOURCE_PARENT && info.parent_source == MESHCORE_TILE_SOURCE_CACHE))
            ++s->from_cache;
        if (info.source == MESHCORE_TILE_SOURCE_MEMORY ||
            (info.source == MESHCORE_TILE_SOURCE_PARENT && info.parent_source == MESHCORE_TILE_SOURCE_MEMORY))
            ++s->from_memory;
        if (info.source == MESHCORE_TILE_SOURCE_PARENT)
            ++s->from_parent;
        if (!in_band(layer, &where))
            continue; /* another band's: counted, not drawn here */
        ++s->stat_tiles;
        lv_draw_image_dsc_t d;
        lv_draw_image_dsc_init(&d);
        d.src = img;
        lv_draw_image(layer, &d, &where);
    }
    if (s->tiles != NULL)
        meshcore_tiles_end_frame(s->tiles);
    /* Diagnostics: one line when what the frame shows changes. */
    unsigned int now[6] = {s->zoom, wanted, s->drawn, s->from_memory + s->from_cache, s->pending, s->missing};
    if (meshcore_trace_enabled() && memcmp(now, s->traced, sizeof(now)) != 0) {
        memcpy(s->traced, now, sizeof(now));
        meshcore_geo_point_t c = meshcore_geo_from_pixel(s->cx, s->cy, s->zoom);
        meshcore_trace("rendu",
                       "%s, centre %.4f %.4f, Z%u : %u tuiles demandées (x %ld..%ld, y %ld..%ld), %u affichées "
                       "(mémoire %u, microSD %u, agrandies %u), %u en attente, %u en quadrillage",
                       shared.has_current ? shared.current.id : "aucun fond", c.latitude, c.longitude, s->zoom, wanted,
                       ((tx0 % n) + n) % n, ((tx1 % n) + n) % n, ty0 < 0 ? 0 : ty0, ty1 >= n ? n - 1 : ty1, s->drawn,
                       s->from_memory, s->from_cache, s->from_parent, s->pending, s->missing);
    }
    /* The downloader keeps only the tiles still on screen; told when they
     * change, not in every band. */
    if (shared.fetcher != NULL && shared.has_current) {
        uint64_t keys[TILE_SLOTS];
        for (unsigned int i = 0; i < wanted; ++i)
            keys[i] = meshcore_fetch_pack(s->zoom, (uint32_t)(((order[i].tx % n) + n) % n), (uint32_t)order[i].ty);
        if (wanted != s->wanted_count || memcmp(keys, s->wanted_keys, wanted * sizeof(keys[0])) != 0 ||
            strcmp(s->wanted_basemap, shared.current.id) != 0) {
            meshcore_fetcher_want(shared.fetcher, shared.current.id, keys, wanted);
            memcpy(s->wanted_keys, keys, wanted * sizeof(keys[0]));
            s->wanted_count = wanted;
            snprintf(s->wanted_basemap, sizeof(s->wanted_basemap), "%s", shared.current.id);
        }
    }
    graticule(s, layer, &a, left, top);
    if (meshcore_motion_animated()) /* four gradient bands on every redraw: not on the Tab5 */
        fade(s, layer, &a);
    node_marks(s, layer, &a);
    position_marks(s, layer, &a);
    scale_bar(s, layer, a.x1 + (s->compact ? 14 : 52), a.y2 - (s->compact ? 42 : 50));
    /* Tiles still arriving: the acquisition sequence over everything. */
    ensure_config();
    bool reachable = shared.has_current && shared.current.online && shared.fetcher != NULL && shared.network &&
                     !shared.config.offline_only;
    /* Only when tiles can come: offline without a card, nothing will (no
     * sequence after every move, the note says why). */
    bool card_in = shared.root[0] != '\0' && shared.card.present;
    bool loading = (reachable || card_in) &&
                   (s->pending > 0 || (reachable && s->missing > 0 && meshcore_fetcher_busy(shared.fetcher)));
    meshcore_geo_point_t c = meshcore_geo_from_pixel(s->cx, s->cy, s->zoom);
    char sector[48];
    snprintf(sector, sizeof(sector), "Z%u • %.4f %c %.4f %c", s->zoom, fabs(c.latitude), c.latitude < 0 ? 'S' : 'N',
             fabs(c.longitude), c.longitude < 0 ? 'W' : 'E');
    meshcore_acquire_input_t in = {wanted, s->drawn, loading, shared.has_current ? shared.current.name : "—",
                                   reachable                                         ? "HTTPS • EN LIGNE"
                                   : shared.root[0] != '\0' && shared.card.present ? "MICROSD"
                                                                                     : "MÉMOIRE",
                                   sector};
    if (meshcore_motion_animated()) { /* the acquisition sequence: none without animations */
        meshcore_acquire_update(&s->acquire, &in, lv_tick_get());
        meshcore_acquire_draw(&s->acquire, layer, &a, s->compact, lv_tick_get());
    }
}

/* ---- Texts and view ------------------------------------------------------------- */

/* Where the tiles come from, in one word. */
static const char *indicator(const map_t *s)
{
    ensure_config();
    if (shared.config.offline_only)
        return "HORS LIGNE STRICT";
    if (shared.network && shared.current.online && shared.fetcher != NULL)
        return "EN LIGNE";
    return s != NULL && s->from_cache + s->from_memory > 0 ? "CACHE" : "HORS LIGNE";
}

/* Satellites used by the GPS fix (GGA), 0 without a fix or module; -1 when
 * the GPS is off in Options. */
static int gps_satellites(void)
{
    ensure_config();
    if (!shared.config.gps_enabled)
        return -1;
    meshcore_gps_link_status_t g;
    meshcore_gps_link_status(&g);
    return g.state == MESHCORE_GPS_LINK_FIX ? (int)g.satellites : 0;
}

/* The status line and the zoom buttons; the map itself is not redrawn. */
static void refresh_texts(map_t *s)
{
    meshcore_geo_point_t c = meshcore_geo_from_pixel(s->cx, s->cy, s->zoom);
    char where[MESHCORE_GEO_TEXT_SIZE], text[192];
    meshcore_geo_format(c, where);
    meshcore_map_position_t pos;
    current_position(&pos);
    const char *label = pos.source == MESHCORE_MAP_POSITION_GPS       ? "POSITION GPS"
                        : pos.source == MESHCORE_MAP_POSITION_FIXED   ? "POSITION FIXE"
                        : pos.source == MESHCORE_MAP_POSITION_POINTED ? "POSITION POINTÉE"
                        : pos.source == MESHCORE_MAP_POSITION_APPROX  ? "POSITION APPROX. (INTERNET)"
                                                                      : s->label;
    /* Satellites the GPS module uses for its fix (0 without), while the GPS
     * is on (0.8.1); searching, the ones it sees (0.9.2: "0 SAT." alone read
     * as a GPS lost). */
    char sats[48] = "";
    meshcore_gps_link_status_t g;
    meshcore_gps_link_status(&g);
    if (s->satellites_shown >= 0 && g.state == MESHCORE_GPS_LINK_SEARCHING && g.in_view > 0)
        snprintf(sats, sizeof(sats), "  •  GPS EN RECHERCHE (%u VISIBLES)", (unsigned int)g.in_view);
    else if (s->satellites_shown >= 0 && g.state == MESHCORE_GPS_LINK_SEARCHING)
        snprintf(sats, sizeof(sats), "  •  GPS EN RECHERCHE");
    else if (s->satellites_shown >= 0)
        snprintf(sats, sizeof(sats), "  •  GPS %d SAT.", s->satellites_shown);
    if (label[0] != '\0' && !s->compact) /* compact: the coordinates only */
        snprintf(text, sizeof(text), "%s  •  %s  •  Z%u  •  %s%s", indicator(s), where, s->zoom, label, sats);
    else if (s->compact && s->satellites_shown >= 0 && g.state == MESHCORE_GPS_LINK_SEARCHING)
        snprintf(text, sizeof(text), "%s • %s • GPS EN RECHERCHE", indicator(s), where);
    else if (s->compact && s->satellites_shown >= 0) /* 320 px: the satellites instead of the zoom */
        snprintf(text, sizeof(text), "%s • %s • %d SAT.", indicator(s), where, s->satellites_shown);
    else
        snprintf(text, sizeof(text), "%s  •  %s  •  Z%u%s", indicator(s), where, s->zoom, sats);
    if (strcmp(lv_label_get_text(s->status), text) != 0)
        lv_label_set_text(s->status, text);
    lv_obj_set_state(s->zoom_in, LV_STATE_DISABLED, s->zoom >= MESHCORE_GEO_MAX_ZOOM);
    lv_obj_set_state(s->zoom_out, LV_STATE_DISABLED, s->zoom <= MESHCORE_GEO_MIN_ZOOM);
}

/* The view changed (moved, zoomed, another position): texts and map. */
static void refresh(map_t *s)
{
    refresh_texts(s);
    lv_obj_invalidate(s->map);
    ++s->stat_full;
}

/* "©" is not in the interface fonts yet: "(c)" stands in. */
static void plain_copyright(const char *in, char *out, size_t size)
{
    size_t n = 0;
    while (*in != '\0' && n + 4 < size) {
        if ((unsigned char)in[0] == 0xC2 && (unsigned char)in[1] == 0xA9) {
            memcpy(out + n, "(c)", 3);
            n += 3;
            in += 2;
        } else {
            out[n++] = *in++;
        }
    }
    out[n] = '\0';
}

/* The attribution of the basemap while its tiles are shown (its terms
 * require it), otherwise why there is nothing yet: never an empty map
 * without a word. */
static void note_for(const map_t *s, char *out, size_t size)
{
    ensure_config();
    meshcore_key_id_t key = shared.current.provider == MESHCORE_PROVIDER_CARTO ? MESHCORE_KEY_CARTO : MESHCORE_KEY_GEOAPIFY;
    const meshcore_key_info_t *ki = meshcore_keys_info(meshcore_map_keys(), key);
    bool online_map = shared.has_current && shared.current.online;
    bool reachable = online_map && shared.fetcher != NULL && shared.network && !shared.config.offline_only;
    bool card = shared.root[0] != '\0' && shared.card.present;
    if (!shared.has_current)
        snprintf(out, size, "Aucun fond de carte");
    else if (s->drawn > 0)
        plain_copyright(shared.current.attribution, out, size);
    else if (shared.pause[0] != '\0' && online_map)
        snprintf(out, size, "%s", shared.pause); /* quota reached, provider unavailable for a while */
    else if (online_map && shared.fetcher != NULL && ki != NULL &&
             (ki->status == MESHCORE_KEY_ABSENT || ki->status == MESHCORE_KEY_INVALID ||
              ki->status == MESHCORE_KEY_RESTRICTED || ki->status == MESHCORE_KEY_QUOTA))
        snprintf(out, size, "%s : %s (Options > Carte)", shared.current.name,
                 ki->status == MESHCORE_KEY_ABSENT    ? "clé API absente"
                 : ki->status == MESHCORE_KEY_QUOTA   ? "quota atteint"
                 : ki->status == MESHCORE_KEY_RESTRICTED ? "clé restreinte à des sites web"
                                                       : "clé API invalide");
    else if (online_map && shared.config.offline_only)
        snprintf(out, size, "Hors ligne strict • %s", card ? "rien sur la microSD ici" : "aucune carte locale");
    else if (s->pending > 0 && !reachable)
        snprintf(out, size, "Chargement de la carte…");
    else if (reachable && (s->pending > 0 || meshcore_fetcher_busy(shared.fetcher)))
        snprintf(out, size, "%s • téléchargement des tuiles…", shared.current.name);
    else if (reachable && shared.problem[0] != '\0')
        snprintf(out, size, "%s : %s", shared.current.name,
                 shared.decode_failed ? "erreur de décodage des tuiles" : shared.problem);
    else if (online_map && !reachable)
        snprintf(out, size, "Connexion indisponible • %s", card ? "rien sur la microSD ici" : "aucune carte locale");
    else if (!card && !online_map)
        snprintf(out, size, "microSD absente • aucune carte locale");
    else
        snprintf(out, size, "%s : pas de tuile ici • quadrillage de repli", shared.current.name);
}

static void update_note(void *user_data)
{
    map_t *s = user_data;
    char note[192];
    note_for(s, note, sizeof(note));
    if (strcmp(lv_label_get_text(s->note), note) != 0)
        lv_label_set_text(s->note, note);
    refresh_texts(s); /* the indicator follows the tiles drawn; the map is already drawn */
}

/* After a frame: the texts follow, but not from inside the rendering. */
static void draw_done(lv_event_t *e)
{
    map_t *s = lv_event_get_user_data(e);
    char note[192];
    note_for(s, note, sizeof(note));
    if (strcmp(lv_label_get_text(s->note), note) != 0 || strstr(lv_label_get_text(s->status), indicator(s)) == NULL) {
        lv_async_call_cancel(update_note, s);
        lv_async_call(update_note, s);
    }
}

/* Basemap of the settings onto the tile store. */
static void apply_basemap(map_t *s)
{
    meshcore_acquire_force(&s->acquire); /* another basemap: acquired again */
    if (shared.has_current)
        meshcore_trace("carte", "fond : %s (%s, style %s), %s, cache microSD %s, carte permanente %s",
                       shared.current.name, shared.current.id, shared.current.style[0] ? shared.current.style : "—",
                       shared.current.online ? "en ligne" : "local", shared.current.cache[0] ? "oui" : "non (pas de carte)",
                       shared.current.local ? "oui" : "non");
    else
        meshcore_trace("carte", "aucun fond de carte");
    if (s->tiles != NULL)
        meshcore_tiles_set_basemap(s->tiles, shared.has_current ? &shared.current : NULL);
    lv_obj_invalidate(s->map);
}

/* Tile reader thread: a tile is neither on the card nor in the cache. */
static void tile_missing(void *user, const meshcore_basemap_t *base, unsigned int z, uint32_t x, uint32_t y)
{
    (void)user;
    meshcore_fetcher_request(shared.fetcher, base, z, x, y); /* NULL-safe, thread-safe */
}

/* Finished tiles in, card watched. */
static void apply_tap(map_t *s, lv_point_t p);

/* Drawing figures of the last STATS_MS, in the log while the map works. */
static void map_stats(map_t *s, uint32_t now)
{
    if (s->stats_since == 0)
        s->stats_since = now;
    if (lv_tick_diff(now, s->stats_since) < STATS_MS)
        return;
    if (s->stat_calls > 0)
        meshcore_notice("carte", "dessin en %u s : %u passages, %u tuiles copiées, %u redessins complets et %u partiels "
                                 "après une tuile, %u nœuds, %u noms",
                        STATS_MS / 1000U, s->stat_calls, s->stat_tiles, s->stat_full, s->stat_partial, s->spot_count,
                        s->name_count);
    s->stats_since = now;
    s->stat_calls = s->stat_tiles = s->stat_full = s->stat_partial = 0;
}

/* The approximate position (0.9.2): asked once a session when the map has
 * no better one, Internet is there and a Geoapify key is saved; a failure
 * is tried again 10 min later, a refused key not before the key changes. */
static void locate_tick(map_t *s, uint32_t now)
{
    if (!shared.locate_ready)
        return;
    meshcore_iplocate_result_t r = meshcore_iplocate_poll(&shared.locate);
    if (r.state == MESHCORE_IPLOCATE_FOUND) {
        shared.approx = r.point;
        snprintf(shared.approx_place, sizeof(shared.approx_place), "%s", r.city);
        shared.approx_set = true;
        bool alone = !shared.gps_fix && !shared.config.fixed_set && !shared.pointed_set;
        if (position_touch() && alone && shared.config.ip_position && s != NULL)
            glide_to(s, r.point, APPROX_ZOOM); /* nothing better: go there */
        meshcore_notice("position", "position approximative reçue par Internet%s (carte seulement)",
                        r.city[0] ? ", avec la ville" : "");
    } else if (r.state == MESHCORE_IPLOCATE_FAILED || r.state == MESHCORE_IPLOCATE_REFUSED) {
        shared.locate_next = now + APPROX_RETRY_MS;
        if (shared.locate_next == 0)
            shared.locate_next = 1;
        shared.locate_refused = r.state == MESHCORE_IPLOCATE_REFUSED;
        meshcore_notice("position", "position approximative : %s",
                        shared.locate_refused ? "clé Geoapify refusée" : "pas de réponse, nouvel essai dans 10 min");
    }
    if (r.state == MESHCORE_IPLOCATE_RUNNING || shared.approx_set || shared.locate_refused ||
        !shared.config.ip_position || shared.gps_fix || shared.config.fixed_set || !meshcore_map_online() ||
        (shared.locate_next != 0 && (int32_t)(now - shared.locate_next) < 0))
        return;
    char key[MESHCORE_KEY_MAX + 1];
    if (!meshcore_keys_copy(meshcore_map_keys(), MESHCORE_KEY_GEOAPIFY, key, sizeof(key)) || key[0] == '\0')
        return;
    if (meshcore_iplocate_start(&shared.locate, key)) {
        shared.locate_next = now + APPROX_RETRY_MS; /* not again before its answer and the pause */
        if (shared.locate_next == 0)
            shared.locate_next = 1;
        meshcore_notice("position", "position approximative demandée à Geoapify (adresse Internet)");
    }
    meshcore_keys_wipe(key, sizeof(key));
}

void meshcore_map_forget_approx(void)
{
    shared.approx_set = false;
    shared.approx_place[0] = '\0';
    shared.locate_refused = false;
    shared.locate_next = 0;
    position_touch();
}

static void poll_timer(lv_timer_t *timer)
{
    map_t *s = lv_timer_get_user_data(timer);
    uint32_t now = lv_tick_get();
    if (s->tap_pending && lv_tick_diff(now, s->tap_time) > DOUBLE_TAP_MS) {
        s->tap_pending = false;
        apply_tap(s, s->tap_point);
    }
    /* The reticle locks on a new position once the map is on screen. */
    meshcore_map_position_t pos;
    meshcore_map_position(&pos);
    if (pos.serial != s->reticle_serial && lv_obj_is_visible(s->map)) {
        s->reticle_serial = pos.serial;
        if (pos.source != MESHCORE_MAP_POSITION_NONE)
            meshcore_reticle_lock(&s->reticle, now);
        else
            s->reticle.locked_once = false;
        refresh(s); /* the status says which position */
    } else if (s->reticle_drawn && meshcore_reticle_animating(&s->reticle, now)) {
        lv_obj_invalidate_area(s->map, &s->reticle_area); /* only around it */
    }
    int sats = gps_satellites();
    meshcore_gps_link_status_t g;
    meshcore_gps_link_status(&g);
    unsigned int gps_now = (unsigned int)g.state * 1000U + (g.in_view < 999U ? g.in_view : 999U);
    if (sats != s->satellites_shown || gps_now != s->gps_shown) { /* the counts change on their own */
        s->satellites_shown = sats;
        s->gps_shown = gps_now;
        refresh_texts(s);
    }
    locate_tick(s, now);
    if (++s->ticks % CARD_TICKS == 0 && shared.root[0] != '\0' && meshcore_storage_poll(&shared.card)) {
        select_basemap(); /* card removed or inserted: everything read again */
        if (s->tiles != NULL)
            meshcore_tiles_forget(s->tiles);
        apply_basemap(s);
    }
    meshcore_fetch_event_t e;
    bool notes = false;
    while (shared.fetcher != NULL && meshcore_fetcher_poll(shared.fetcher, &e)) {
        if (e.type == MESHCORE_FETCH_EVENT_TILE && s->tiles != NULL && strcmp(e.basemap, shared.current.id) == 0) {
            meshcore_tiles_invalidate(s->tiles, e.z, e.x, e.y); /* now in RAM (and the cache): read it */
            meshcore_trace("rendu", "%s %u/%lu/%lu reçue : redessin demandé", e.basemap, e.z, (unsigned long)e.x,
                           (unsigned long)e.y);
            if (shared.problem[0] != '\0') {
                shared.problem[0] = '\0';
                shared.decode_failed = false;
                notes = true;
            }
        } else if (e.type == MESHCORE_FETCH_EVENT_NO_TILE && strcmp(e.basemap, shared.current.id) == 0) {
            meshcore_trace("rendu", "%s %u/%lu/%lu : pas de tuile (%s)", e.basemap, e.z, (unsigned long)e.x,
                           (unsigned long)e.y, e.detail);
            snprintf(shared.problem, sizeof(shared.problem), "%s", e.detail);
            shared.decode_failed = strcmp(e.detail, "Tuile illisible") == 0;
            notes = true;
        } else if (e.type == MESHCORE_FETCH_EVENT_KEY) {
            meshcore_keys_answer(meshcore_map_keys(), e.key, e.answer, false); /* a real answer */
            notes = true;
        } else if (e.type == MESHCORE_FETCH_EVENT_PAUSE || e.type == MESHCORE_FETCH_EVENT_QUOTA_LOCAL) {
            if (e.type == MESHCORE_FETCH_EVENT_PAUSE) {
                snprintf(shared.pause, sizeof(shared.pause), "%s en pause %u s : %s", meshcore_keys_name(e.key),
                         e.seconds, e.detail);
                snprintf(shared.problem, sizeof(shared.problem), "%s", e.detail); /* told after the pause too */
                shared.decode_failed = false;
            } else {
                snprintf(shared.pause, sizeof(shared.pause), "Geoapify : quota du jour atteint, reprise demain");
            }
            meshcore_trace("réseau", "%s", shared.pause);
            notes = true;
        }
    }
    if (shared.fetcher != NULL && shared.pause[0] != '\0' && shared.has_current &&
        meshcore_fetcher_paused(shared.fetcher, shared.current.provider) == 0 &&
        strncmp(shared.pause, "Geoapify : quota", 16) != 0) {
        shared.pause[0] = '\0';
        notes = true;
        if (s->tiles != NULL)
            meshcore_tiles_forget_missing(s->tiles); /* the pause is over: asked again now */
        meshcore_trace("réseau", "fin de la pause du fournisseur : tuiles manquantes redemandées");
    }
    if (s->tiles != NULL && shared.fetcher != NULL && shared.network && s->ticks % RETRY_TICKS == 0)
        meshcore_tiles_forget_missing(s->tiles); /* failed downloads get another go */
    if (notes)
        update_note(s);
    if (meshcore_motion_animated() && meshcore_acquire_active(&s->acquire))
        lv_obj_invalidate(s->map); /* the sequence moves (25 images a second) */
    if (s->tiles != NULL && meshcore_tiles_poll(s->tiles)) {
        /* Slots refilled hold new pixels at the same addresses. Only the
         * places still waiting are drawn again (0.9.2: the whole map was,
         * for each tile, several times a second while downloading). */
        lv_image_cache_drop(NULL);
        if (s->redo_count == 0) {
            lv_obj_invalidate(s->map);
            ++s->stat_full;
        } else {
            for (unsigned int i = 0; i < s->redo_count; ++i)
                lv_obj_invalidate_area(s->map, &s->redo[i]);
            ++s->stat_partial;
        }
    }
    map_stats(s, now);
}

static void zoom_at(map_t *s, int delta, double fx, double fy)
{
    glide_stop(s);
    int z = (int)s->zoom + delta;
    if (z < MESHCORE_GEO_MIN_ZOOM)
        z = MESHCORE_GEO_MIN_ZOOM;
    if (z > MESHCORE_GEO_MAX_ZOOM)
        z = MESHCORE_GEO_MAX_ZOOM;
    if ((unsigned int)z == s->zoom)
        return;
    /* The focal point (world pixels) stays under the finger. */
    double k = ldexp(1.0, z - (int)s->zoom);
    s->cx = fx * k + (s->cx - fx);
    s->cy = fy * k + (s->cy - fy);
    s->zoom = (unsigned int)z;
    refresh(s);
}

void meshcore_map_pan(lv_obj_t *map, int32_t dx, int32_t dy)
{
    map_t *s = state(map);
    if (s == NULL || (dx == 0 && dy == 0))
        return;
    double world = meshcore_geo_world_size(s->zoom);
    s->cx = fmod(s->cx - dx, world);
    if (s->cx < 0)
        s->cx += world;
    s->cy -= dy;
    if (s->cy < 0)
        s->cy = 0;
    if (s->cy > world)
        s->cy = world;
    refresh(s);
}

bool meshcore_map_zoom(lv_obj_t *map, int delta)
{
    map_t *s = state(map);
    if (s == NULL)
        return false;
    unsigned int before = s->zoom;
    zoom_at(s, delta, s->cx, s->cy);
    return s->zoom != before;
}

bool meshcore_map_set_view(lv_obj_t *map, meshcore_geo_point_t centre, unsigned int zoom, const char *label)
{
    map_t *s = state(map);
    if (s == NULL || !meshcore_geo_valid(centre))
        return false;
    if (zoom < MESHCORE_GEO_MIN_ZOOM)
        zoom = MESHCORE_GEO_MIN_ZOOM;
    if (zoom > MESHCORE_GEO_MAX_ZOOM)
        zoom = MESHCORE_GEO_MAX_ZOOM;
    s->zoom = zoom;
    meshcore_geo_to_pixel(centre, zoom, &s->cx, &s->cy);
    s->home = centre;
    s->home_zoom = zoom;
    snprintf(s->label, sizeof(s->label), "%s", label ? label : "");
    refresh(s);
    return true;
}

/* ---- Input ------------------------------------------------------------------------ */

static void card_close(map_t *s);
static void card_open(map_t *s, lv_point_t p);

static bool card_open_now(const map_t *s) { return s->card != NULL && !lv_obj_is_hidden(s->card); }

static void card_open_node(map_t *s, size_t index);

/* The node marker nearest p within a finger's reach, or -1. */
static int node_at(const map_t *s, lv_point_t p)
{
    int32_t reach = s->compact ? 22 : 32;
    int best = -1;
    int64_t best_d = (int64_t)reach * reach;
    for (unsigned int k = 0; k < s->spot_count; ++k) {
        int64_t dx = s->spots[k].x - p.x, dy = s->spots[k].y - p.y, d = dx * dx + dy * dy;
        if (d <= best_d) {
            best_d = d;
            best = s->spots[k].index;
        }
    }
    return best;
}

/* A single tap (no second one came): a node's card when it lands on one;
 * else recentre there, and without a GPS fix the point also becomes the
 * pointed position, and the reticle locks on it. */
static void apply_tap(map_t *s, lv_point_t p)
{
    int node = node_at(s, p); /* a touched node: its card, the view stays */
    if (node >= 0) {
        card_open_node(s, (size_t)node);
        return;
    }
    meshcore_geo_point_t g = screen_to_geo(s, p);
    meshcore_map_position_t pos;
    meshcore_map_position(&pos);
    if (pos.source == MESHCORE_MAP_POSITION_GPS)
        glide_to(s, g, 0);
    else
        meshcore_map_point_at(g); /* glides too */
}

static void map_event(lv_event_t *e)
{
    map_t *s = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && s->dragging) {
        s->dragging = false; /* the finger is off: the names come back */
        lv_obj_invalidate(s->map);
        ++s->stat_full;
    }
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL)
        return;
    /* Touches of the controls (recentre, zoom, the card's buttons) bubble up
     * here: they are theirs, not a tap or a drag on the map (0.6.1: each
     * recentre was followed, 0.4 s later, by a recentre on the button). */
    if (lv_event_get_target(e) != s->map)
        return;
    if (code == LV_EVENT_PRESSED) {
        lv_indev_get_point(indev, &s->press);
        s->moved = 0;
        s->card_at_press = card_open_now(s);
    } else if (code == LV_EVENT_PRESSING) {
        lv_point_t v;
        lv_indev_get_vect(indev, &v);
        s->moved += LV_ABS(v.x) + LV_ABS(v.y);
        if (s->moved > TAP_SLOP)
            s->dragging = true; /* names hidden until the finger is off (0.9.2) */
        if (v.x != 0 || v.y != 0) {
            glide_stop(s);
            meshcore_map_pan(s->map, v.x, v.y);
        }
    } else if (code == LV_EVENT_LONG_PRESSED) {
        /* A finger held still: the coordinates of the place, to copy. */
        if (s->moved <= TAP_SLOP) {
            s->tap_pending = false;
            s->last_tap = 0;
            card_open(s, s->press);
        }
    } else if (code == LV_EVENT_SHORT_CLICKED) {
        if (s->moved > TAP_SLOP) { /* a drag, not a tap */
            s->last_tap = 0;
            return;
        }
        if (s->card_at_press) { /* a touch beside the card closes it, nothing else */
            card_close(s);
            s->last_tap = 0;
            return;
        }
        uint32_t now = lv_tick_get();
        lv_point_t p;
        lv_indev_get_point(indev, &p);
        if (s->last_tap != 0 && lv_tick_diff(now, s->last_tap) <= DOUBLE_TAP_MS) {
            double fx, fy;
            screen_to_world(s, p, &fx, &fy);
            zoom_at(s, 1, fx, fy);
            s->last_tap = 0;
            s->tap_pending = false;
        } else {
            s->last_tap = now;
            s->tap_pending = true;
            s->tap_point = p;
            s->tap_time = now;
        }
    }
}

/* Wheel or touchpad over the map: one zoom step per notch, around the
 * pointer (the fraction of a touchpad swipe waits for the next one). */
static void map_wheel(lv_obj_t *map, int32_t dy, lv_point_t p)
{
    map_t *s = state(map);
    if (s == NULL)
        return;
    s->wheel += dy;
    int delta = (int)(s->wheel / MESHCORE_INPUT_WHEEL_STEP);
    if (delta == 0)
        return;
    s->wheel -= delta * MESHCORE_INPUT_WHEEL_STEP;
    lv_area_t a;
    lv_obj_get_coords(s->map, &a);
    double fx = s->cx + (p.x - (a.x1 + lv_area_get_width(&a) / 2.0));
    double fy = s->cy + (p.y - (a.y1 + lv_area_get_height(&a) / 2.0));
    zoom_at(s, delta, fx, fy);
}

static void zoom_in_clicked(lv_event_t *e) { meshcore_map_zoom(((map_t *)lv_event_get_user_data(e))->map, 1); }
static void zoom_out_clicked(lv_event_t *e) { meshcore_map_zoom(((map_t *)lv_event_get_user_data(e))->map, -1); }

static void recentre_clicked(lv_event_t *e)
{
    map_t *s = lv_event_get_user_data(e);
    meshcore_map_position_t pos;
    meshcore_map_position(&pos);
    if (pos.source != MESHCORE_MAP_POSITION_NONE) { /* back to my position */
        glide_to(s, pos.point, POSITION_ZOOM);
        return;
    }
    glide_stop(s);
    s->zoom = s->home_zoom;
    meshcore_geo_to_pixel(s->home, s->zoom, &s->cx, &s->cy);
    refresh(s);
}

static void map_deleted(lv_event_t *e)
{
    lv_obj_t *map = lv_event_get_current_target(e);
    if (lv_event_get_target(e) != map)
        return;
    map_t *s = lv_obj_get_user_data(map);
    lv_obj_set_user_data(map, NULL);
    if (s != NULL) {
        glide_stop(s);
        if (s->card != NULL && meshcore_overlay_is_open(s->card))
            meshcore_overlay_hidden(s->card); /* the card goes with the map */
        lv_async_call_cancel(update_note, s);
        if (s->timer != NULL)
            lv_timer_delete(s->timer);
        meshcore_tiles_destroy(s->tiles); /* joins the worker */
        lv_image_cache_drop(NULL);        /* no cached copy of freed pixels */
        if (shared.live == s)
            shared.live = NULL;
        lv_free(s);
    }
}

/* ---- Coordinates card (long press) ---------------------------------------------------- */

static void card_set(lv_obj_t *label, const char *text)
{
    if (label != NULL && strcmp(lv_label_get_text(label), text) != 0)
        lv_label_set_text(label, text);
}

static void card_button_text(lv_obj_t *button, const char *text)
{
    card_set(button != NULL ? lv_obj_get_child(button, 0) : NULL, text);
}

static void card_close(map_t *s)
{
    if (s->card == NULL || lv_obj_is_hidden(s->card))
        return;
    lv_obj_set_hidden(s->card, true);
    meshcore_overlay_hidden(s->card);
    s->selected = -1;
    lv_obj_invalidate(s->map); /* the square (or the node's halo) goes */
}

static void card_close_overlay(void *user) { card_close(user); }
static const meshcore_overlay_ops_t card_ops = {card_close_overlay, NULL};

static void card_close_clicked(lv_event_t *e) { card_close(lv_event_get_user_data(e)); }

/* "44.49850 N, 0.16600 E" to the clipboard: Options > Système > GPS reads
 * it back as a fixed position. */
static void card_copy_clicked(lv_event_t *e)
{
    map_t *s = lv_event_get_user_data(e);
    char text[MESHCORE_GEO_TEXT_SIZE];
    meshcore_geo_format_copy(s->card_point, text);
    card_button_text(s->card_copy, meshcore_clipboard_set(text) ? "COPIÉ" : "COPIE IMPOSSIBLE");
}

static void card_use_clicked(lv_event_t *e)
{
    map_t *s = lv_event_get_user_data(e);
    meshcore_geo_point_t g = s->card_point;
    card_close(s);
    meshcore_map_point_at(g);
}

static lv_obj_t *card_button(map_t *s, lv_obj_t *parent, const char *text, bool primary, lv_event_cb_t cb)
{
    bool c = s->compact;
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_t *l = b != NULL ? lv_label_create(b) : NULL;
    if (l == NULL || lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, s) == NULL)
        return NULL;
    meshcore_ui_surface(b);
    lv_obj_set_clickable(b, true);
    lv_obj_set_size(b, LV_SIZE_CONTENT, c ? 28 : 40);
    lv_obj_set_style_pad_hor(b, c ? 8 : 14, 0);
    lv_obj_set_style_radius(b, 9, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(primary ? 0xC99AFF : 0x7B5BB0), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? 0x3B2368 : 0x1B1230), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x55349A), LV_STATE_PRESSED);
    lv_obj_set_style_opa(b, 100, LV_STATE_DISABLED);
    lv_label_set_text(l, text);
    bool symbol = (unsigned char)text[0] >= 0xEF; /* LVGL symbols: only in the controls font */
    lv_obj_set_style_text_font(l, c && !symbol ? meshcore_typography_micro() : meshcore_typography_controls(), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xF0E8FF), 0);
    lv_obj_set_style_text_letter_space(l, 1, 0);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *card_row(lv_obj_t *parent, bool compact)
{
    lv_obj_t *r = lv_obj_create(parent);
    if (r == NULL)
        return NULL;
    meshcore_ui_surface(r);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, compact ? 4 : 10, 0);
    return r;
}

static bool card_build(map_t *s)
{
    bool c = s->compact;
    lv_obj_t *card = lv_obj_create(s->map);
    if (card == NULL)
        return false;
    s->card = card;
    meshcore_ui_surface(card);
    lv_obj_set_clickable(card, true); /* touches on it stay on it */
    lv_obj_set_size(card, c ? lv_pct(94) : 560, LV_SIZE_CONTENT);
    lv_obj_align(card, LV_ALIGN_BOTTOM_MID, 0, c ? -44 : -62);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(card, c ? 8 : 16, 0);
    lv_obj_set_style_pad_row(card, c ? 3 : 6, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x7B4FD0), 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0E0918), 0);
    lv_obj_set_style_bg_opa(card, 240, 0);
    meshcore_ui_shadow(card, 30, 0);
    lv_obj_set_style_shadow_color(card, lv_color_hex(0x9A5DFF), 0);
    lv_obj_set_style_shadow_opa(card, 60, 0);
    const lv_font_t *small = c ? meshcore_typography_micro() : meshcore_typography_mono();
    lv_obj_t *head = card_row(card, c);
    lv_obj_t *title = head != NULL ? lv_label_create(head) : NULL;
    if (title == NULL)
        return false;
    s->card_title = title;
    lv_label_set_text(title, "COORDONNÉES DU POINT • WGS84");
    lv_obj_set_style_text_font(title, small, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xC4A1FF), 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_flex_grow(title, 1);
    s->card_close = card_button(s, head, LV_SYMBOL_CLOSE, false, card_close_clicked);
    s->card_coords = s->card_close != NULL ? lv_label_create(card) : NULL;
    s->card_line = s->card_coords != NULL ? lv_label_create(card) : NULL;
    lv_obj_t *buttons = s->card_line != NULL ? card_row(card, c) : NULL;
    s->card_copy = buttons != NULL ? card_button(s, buttons, "COPIER", false, card_copy_clicked) : NULL;
    s->card_use = s->card_copy != NULL ? card_button(s, buttons, "POSITIONNER ICI", true, card_use_clicked) : NULL;
    if (s->card_use == NULL)
        return false;
    lv_obj_set_style_text_font(s->card_coords, c ? meshcore_typography_mono() : meshcore_typography_terminal(), 0);
    lv_obj_set_style_text_color(s->card_coords, lv_color_hex(0xF0E8FF), 0);
    lv_obj_set_style_text_letter_space(s->card_coords, 1, 0);
    lv_obj_set_style_text_font(s->card_line, small, 0);
    lv_obj_set_style_text_color(s->card_line, lv_color_hex(0xCBB8EA), 0);
    lv_label_set_long_mode(s->card_line, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s->card_line, lv_pct(100));
    lv_label_set_text(s->card_line, "COPIER, puis colle-les dans Options > Système > GPS pour fixer ta position ici.");
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_hidden(card, true);
    return true;
}

static void card_open(map_t *s, lv_point_t p)
{
    if (s->card == NULL && !card_build(s)) {
        LV_LOG_WARN("Map: no memory for the coordinates card");
        if (s->card != NULL)
            lv_obj_delete(s->card);
        s->card = NULL;
        return;
    }
    s->card_point = screen_to_geo(s, p);
    s->selected = -1;
    lv_obj_align(s->card, LV_ALIGN_BOTTOM_MID, 0, s->compact ? -44 : -62);
    card_set(s->card_title, "COORDONNÉES DU POINT • WGS84");
    card_set(s->card_line, "COPIER, puis colle-les dans Options > Système > GPS pour fixer ta position ici.");
    char text[MESHCORE_GEO_TEXT_SIZE];
    meshcore_geo_format_copy(s->card_point, text);
    card_set(s->card_coords, text);
    card_button_text(s->card_copy, "COPIER");
    meshcore_map_position_t pos;
    meshcore_map_position(&pos);
    lv_obj_set_hidden(s->card_use, pos.source == MESHCORE_MAP_POSITION_GPS); /* the GPS would win anyway */
    lv_obj_set_hidden(s->card, false);
    lv_obj_move_foreground(s->card);
    meshcore_overlay_shown(s->card, &card_ops, s);
    lv_obj_invalidate(s->map);
}

/* The card of a node: kind and name, its advertised coordinates (COPIER),
 * when it was heard, how far, its signal; no POSITIONNER ICI. */
static void node_card_texts(map_t *s)
{
    const meshcore_node_t *n =
        s->model != NULL && s->selected >= 0 ? meshcore_model_node(s->model, (size_t)s->selected) : NULL;
    if (n == NULL || !n->has_location)
        return;
    char title[MESHCORE_MODEL_NAME_SIZE + 24];
    snprintf(title, sizeof(title), "%s • %s", meshcore_map_node_kind(n->type), n->name[0] ? n->name : "sans nom");
    card_set(s->card_title, title);
    s->card_point = (meshcore_geo_point_t){n->latitude_e6 / 1e6, n->longitude_e6 / 1e6};
    char coords[MESHCORE_GEO_TEXT_SIZE];
    meshcore_geo_format_copy(s->card_point, coords);
    card_set(s->card_coords, coords);
    uint32_t now = 0;
    bool have_now = meshcore_model_now(s->model, &now);
    meshcore_map_position_t pos;
    current_position(&pos);
    char line[MESHCORE_MAP_NODES_TEXT];
    meshcore_map_node_details(n, have_now, now, pos.source != MESHCORE_MAP_POSITION_NONE ? &pos.point : NULL, line,
                              sizeof(line));
    card_set(s->card_line, line[0] ? line : "Position annoncée par le nœud.");
}

static void card_open_node(map_t *s, size_t index)
{
    if (s->card == NULL && !card_build(s)) {
        LV_LOG_WARN("Map: no memory for the node card");
        if (s->card != NULL)
            lv_obj_delete(s->card);
        s->card = NULL;
        return;
    }
    s->selected = (int)index;
    node_card_texts(s);
    /* Never over the node: at the top when the node is in the lower half. */
    lv_area_t a;
    lv_obj_get_coords(s->map, &a);
    int32_t x = 0, y = 0;
    bool low = geo_to_screen(s, &a, s->card_point, &x, &y) && y > (a.y1 + a.y2) / 2;
    if (low)
        lv_obj_align(s->card, LV_ALIGN_TOP_MID, 0, s->compact ? 8 : 150);
    else
        lv_obj_align(s->card, LV_ALIGN_BOTTOM_MID, 0, s->compact ? -44 : -62);
    card_button_text(s->card_copy, "COPIER");
    lv_obj_set_hidden(s->card_use, true);
    lv_obj_set_hidden(s->card, false);
    lv_obj_move_foreground(s->card);
    meshcore_overlay_shown(s->card, &card_ops, s);
    lv_obj_invalidate(s->map);
}

static uint32_t nodes_signature(const map_t *s);

void meshcore_map_bind_model(lv_obj_t *map, meshcore_model_t *model)
{
    map_t *s = state(map);
    if (s == NULL)
        return;
    s->model = model;
    s->model_revision = model != NULL ? meshcore_model_revision(model) : 0;
    s->nodes_signature = nodes_signature(s);
    s->selected = -1;
    if (card_open_now(s))
        card_close(s);
    lv_obj_invalidate(s->map);
}

/* What the nodes on the map look like: positions, names, kinds, contact
 * or not, faded or not. The model changes for many other reasons (battery,
 * signal, messages): those leave the map as it is (0.9.2). */
static uint32_t nodes_signature(const map_t *s)
{
    uint32_t h = 2166136261U, now = 0;
    if (s->model == NULL)
        return h;
    bool have_now = meshcore_model_now(s->model, &now);
    size_t count = meshcore_model_node_count(s->model);
    for (size_t i = 0; i < count; ++i) {
        const meshcore_node_t *n = meshcore_model_node(s->model, i);
        if (n == NULL || !n->has_location)
            continue;
        bool stale = have_now && (int32_t)(now - n->last_heard_ms) > 0 &&
                     now - n->last_heard_ms > MESHCORE_MAP_NODES_STALE_MS;
        int32_t v[5] = {n->latitude_e6, n->longitude_e6, (int32_t)n->type, n->pending ? 1 : 0, stale ? 1 : 0};
        const uint8_t *b = (const uint8_t *)v;
        for (size_t k = 0; k < sizeof(v); ++k)
            h = (h ^ b[k]) * 16777619U;
        for (const char *c = n->name; *c != '\0'; ++c)
            h = (h ^ (uint8_t)*c) * 16777619U;
        h = (h ^ (uint32_t)i) * 16777619U;
    }
    return h;
}

void meshcore_map_update(lv_obj_t *map)
{
    map_t *s = state(map);
    if (s == NULL || s->model == NULL || meshcore_model_revision(s->model) == s->model_revision)
        return;
    s->model_revision = meshcore_model_revision(s->model);
    uint32_t signature = nodes_signature(s);
    bool same = signature == s->nodes_signature;
    s->nodes_signature = signature;
    if (s->selected >= 0 && card_open_now(s)) {
        const meshcore_node_t *n = meshcore_model_node(s->model, (size_t)s->selected);
        if (n == NULL || !n->has_location)
            card_close(s); /* the node went (purged, model cleared) */
        else
            node_card_texts(s);
    }
    if (!same && lv_obj_is_visible(s->map)) {
        lv_obj_invalidate(s->map);
        ++s->stat_full;
    }
}

/* ---- Construction ------------------------------------------------------------------ */

static lv_obj_t *control(map_t *s, const char *symbol, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_obj_create(s->map);
    lv_obj_t *l = b ? lv_label_create(b) : NULL;
    if (l == NULL || lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, s) == NULL)
        return NULL;
    meshcore_ui_surface(b);
    lv_obj_set_clickable(b, true);
    lv_obj_set_size(b, s->compact ? 34 : 48, s->compact ? 34 : 48);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x7B5BB0), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x120C1E), 0);
    lv_obj_set_style_bg_opa(b, 225, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x3B2368), LV_STATE_PRESSED);
    lv_obj_set_style_opa(b, 110, LV_STATE_DISABLED);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, meshcore_typography_controls(), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xE2CCFF), 0);
    lv_obj_center(l);
    return b;
}

lv_obj_t *meshcore_map_create(lv_obj_t *workspace)
{
    lv_obj_t *body = meshcore_workspace_body(workspace);
    map_t *s = body ? lv_zalloc(sizeof(*s)) : NULL;
    if (s == NULL)
        return NULL;
    s->workspace = workspace;
    s->compact = meshcore_ui_compact(workspace);
    s->selected = -1;
    s->satellites_shown = gps_satellites();
    s->map = lv_obj_create(body);
    if (s->map == NULL) {
        lv_free(s);
        return NULL;
    }
    lv_obj_set_user_data(s->map, s);
    if (lv_obj_add_event_cb(s->map, map_deleted, LV_EVENT_DELETE, NULL) == NULL) {
        lv_obj_set_user_data(s->map, NULL);
        lv_free(s);
        lv_obj_delete(s->map);
        return NULL;
    }
    meshcore_ui_surface(s->map);
    lv_obj_set_size(s->map, lv_pct(100), lv_pct(100));
    lv_obj_set_clickable(s->map, true);
    /* A drag moves the map, never the tabs. */
    lv_obj_set_scroll_chain_hor(s->map, false);
    lv_obj_set_scroll_chain_ver(s->map, false);
    if (!shared.has_current)
        select_basemap(); /* no card given: the built-in basemaps */
    s->tiles = meshcore_tiles_create(TILE_SLOTS, true);
    if (s->tiles == NULL)
        LV_LOG_WARN("Map tiles: no memory for the cache, graticule only");
    meshcore_tiles_set_decoder(s->tiles, meshcore_tile_jpeg_decode);
    meshcore_tiles_set_miss_hook(s->tiles, tile_missing, NULL);
    meshcore_tiles_set_memory(s->tiles, tile_memory());
    s->timer = lv_timer_create(poll_timer, POLL_MS, s);
    if (s->timer == NULL)
        goto fail;
    s->zoom_in = control(s, LV_SYMBOL_PLUS, zoom_in_clicked);
    s->zoom_out = s->zoom_in ? control(s, LV_SYMBOL_MINUS, zoom_out_clicked) : NULL;
    s->recentre = s->zoom_out ? control(s, LV_SYMBOL_GPS, recentre_clicked) : NULL;
    const lv_font_t *small = s->compact ? meshcore_typography_micro() : meshcore_typography_mono();
    s->status = s->recentre ? lv_label_create(s->map) : NULL;
    s->note = s->status ? lv_label_create(s->map) : NULL;
    if (s->note == NULL || lv_obj_add_event_cb(s->map, draw_map, LV_EVENT_DRAW_MAIN, s) == NULL ||
        lv_obj_add_event_cb(s->map, draw_done, LV_EVENT_DRAW_POST_END, s) == NULL ||
        lv_obj_add_event_cb(s->map, map_event, LV_EVENT_ALL, s) == NULL)
        goto fail;
    meshcore_input_set_wheel_object(s->map, map_wheel);
    /* Controls on the right, half-way down the free area under the cards'
     * line; status and attribution on the bottom edge. */
    int32_t gap = s->compact ? 6 : 10, side = s->compact ? 34 : 48;
    lv_obj_align(s->zoom_in, LV_ALIGN_RIGHT_MID, s->compact ? -12 : -52, -(side + gap));
    lv_obj_align(s->zoom_out, LV_ALIGN_RIGHT_MID, s->compact ? -12 : -52, 0);
    lv_obj_align(s->recentre, LV_ALIGN_RIGHT_MID, s->compact ? -12 : -52, side + gap);
    lv_obj_set_style_text_font(s->status, small, 0);
    lv_obj_set_style_text_color(s->status, lv_color_hex(0xCBB8EA), 0);
    lv_obj_set_style_text_letter_space(s->status, 1, 0);
    lv_obj_align(s->status, LV_ALIGN_BOTTOM_LEFT, s->compact ? 14 : 52, s->compact ? -8 : -14);
    lv_obj_set_style_text_font(s->note, small, 0);
    lv_obj_set_style_text_color(s->note, lv_color_hex(0x8A7FA3), 0);
    lv_label_set_long_mode(s->note, LV_LABEL_LONG_MODE_WRAP); /* the attribution is never cut */
    if (s->compact) { /* stacked over the coordinates */
        lv_obj_set_width(s->note, lv_pct(90));
        lv_obj_align(s->note, LV_ALIGN_BOTTOM_LEFT, 14, -22);
    } else {
        /* Under 1200 px (smaller screens, 0.9.0) the status line is as wide
         * as the map: the note goes over it, on the right. */
        lv_display_t *d = lv_obj_get_display(s->map);
        bool narrow = d != NULL && lv_display_get_horizontal_resolution(d) < 1200;
        lv_obj_set_width(s->note, lv_pct(narrow ? 60 : 46));
        lv_obj_set_style_text_align(s->note, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_align(s->note, LV_ALIGN_BOTTOM_RIGHT, -52, narrow ? -36 : -14);
    }
    meshcore_workspace_set_backdrop(workspace, true);
    const char *city = NULL;
    meshcore_geo_point_t home = meshcore_geo_capital("fr", &city); /* interface in French */
    char label[48];
    snprintf(label, sizeof(label), "%s • POSITION PAR DÉFAUT", city);
    for (char *p = label; *p; ++p) /* ASCII capitals; accents left as they are */
        if (*p >= 'a' && *p <= 'z')
            *p = (char)(*p - 'a' + 'A');
    meshcore_map_set_view(s->map, home, DEFAULT_ZOOM, label);
    shared.live = s;
    apply_basemap(s);
    update_note(s); /* until the first frame */
    return s->map;
fail:
    LV_LOG_ERROR("Cannot assemble the map");
    lv_obj_delete(s->map); /* frees s */
    return NULL;
}

bool meshcore_map_snapshot(lv_obj_t *map, meshcore_map_snapshot_t *out)
{
    map_t *s = state(map);
    if (s == NULL || out == NULL)
        return false;
    memset(out, 0, sizeof(*out));
    out->centre = meshcore_geo_from_pixel(s->cx, s->cy, s->zoom);
    out->zoom = s->zoom;
    out->storage = shared.root[0] != '\0' && shared.card.present;
    out->tiles_drawn = s->drawn;
    out->tiles_missing = s->missing;
    out->tiles_pending = s->pending;
    out->tiles_cache = s->from_cache;
    out->tiles_memory = s->from_memory;
    out->acquisition = (int)s->acquire.phase;
    out->tiles_parent = s->from_parent;
    snprintf(out->basemap, sizeof(out->basemap), "%s", shared.has_current ? shared.current.id : "");
    snprintf(out->indicator, sizeof(out->indicator), "%s", indicator(s));
    snprintf(out->status, sizeof(out->status), "%s", lv_label_get_text(s->status));
    snprintf(out->note, sizeof(out->note), "%s", lv_label_get_text(s->note));
    out->tiles = s->tiles;
    out->zoom_in = s->zoom_in;
    out->zoom_out = s->zoom_out;
    out->recentre = s->recentre;
    meshcore_map_position_t pos;
    current_position(&pos);
    out->position = s->reticle.locked_once ? (int)pos.source : 0;
    out->position_point = pos.point;
    out->reticle_locking = meshcore_reticle_locking(&s->reticle, lv_tick_get());
    out->tap_pending = s->tap_pending;
    out->card_open = card_open_now(s);
    out->card_point = s->card_point;
    if (s->card_coords != NULL)
        snprintf(out->card_coordinates, sizeof(out->card_coordinates), "%s", lv_label_get_text(s->card_coords));
    out->card = s->card;
    out->card_copy = s->card_copy;
    out->card_use = s->card_use;
    out->card_close = s->card_close;
    out->node_markers = s->spot_count;
    out->node_labels = s->labels;
    out->node_selected = s->selected;
    if (s->card_title != NULL)
        snprintf(out->card_title, sizeof(out->card_title), "%s", lv_label_get_text(s->card_title));
    if (s->card_line != NULL)
        snprintf(out->card_line, sizeof(out->card_line), "%s", lv_label_get_text(s->card_line));
    for (unsigned int k = 0; k < s->spot_count && k < MESHCORE_MAP_SNAPSHOT_SPOTS; ++k) {
        out->spots[k].x = s->spots[k].x;
        out->spots[k].y = s->spots[k].y;
        out->spot_nodes[k] = s->spots[k].index;
    }
    return true;
}

/* ---- Settings shared with Options > Carte --------------------------------------------- */

const meshcore_map_config_t *meshcore_map_config(void)
{
    ensure_config();
    return &shared.config;
}

void meshcore_map_set_config(const meshcore_map_config_t *config)
{
    if (config == NULL)
        return;
    ensure_config();
    bool basemap_changed = strcmp(config->basemap, shared.config.basemap) != 0;
    meshcore_map_config_t before = shared.config;
    shared.config = *config;
    meshcore_map_config_sanitize(&shared.config);
    bool fixed_changed = shared.config.fixed_set != before.fixed_set ||
                         (shared.config.fixed_set && (shared.config.fixed.latitude != before.fixed.latitude ||
                                                      shared.config.fixed.longitude != before.fixed.longitude));
    if (fixed_changed && shared.config.fixed_set)
        shared.fixed_order = ++shared.order; /* the latest position typed wins over a pointed one */
    if (position_touch() && shared.live != NULL) {
        meshcore_map_position_t pos;
        current_position(&pos);
        if (pos.source != MESHCORE_MAP_POSITION_NONE)
            glide_to(shared.live, pos.point, POSITION_ZOOM);
    }
    save_config();
    update_online();
    meshcore_fetcher_set_cache_budget(shared.fetcher, (uint64_t)shared.config.cache_mib << 20);
    if (basemap_changed)
        select_basemap();
    if (shared.live != NULL) {
        if (basemap_changed)
            apply_basemap(shared.live);
        update_note(shared.live);
    }
}

const meshcore_basemap_list_t *meshcore_map_basemaps(void)
{
    char before[sizeof(shared.current.id)];
    snprintf(before, sizeof(before), "%s", shared.has_current ? shared.current.id : "");
    select_basemap(); /* the card may have changed */
    if (shared.live != NULL && strcmp(before, shared.has_current ? shared.current.id : "") != 0)
        apply_basemap(shared.live);
    return &shared.basemaps;
}

const meshcore_basemap_t *meshcore_map_current_basemap(void)
{
    if (!shared.has_current)
        select_basemap();
    return shared.has_current ? &shared.current : NULL;
}

bool meshcore_map_card_present(void)
{
    return shared.root[0] != '\0' && meshcore_storage_is_dir(shared.root);
}

static bool cache_dir(char *out, size_t size)
{
    int n = snprintf(out, size, "%s/core5/cache", shared.root);
    return shared.root[0] != '\0' && n > 0 && (size_t)n < size;
}

uint64_t meshcore_map_cache_used(void)
{
    char dir[MESHCORE_STORAGE_PATH_SIZE + 16];
    return cache_dir(dir, sizeof(dir)) ? meshcore_tile_cache_bytes(dir) : 0;
}

bool meshcore_map_clear_cache(void)
{
    char dir[MESHCORE_STORAGE_PATH_SIZE + 32];
    bool ok = shared.root[0] != '\0';
    /* Only the provider folders: core5/maps (permanent) is never touched. */
    static const char *providers[] = {"carto", "geoapify"};
    for (size_t i = 0; ok && i < 2; ++i) {
        int n = snprintf(dir, sizeof(dir), "%s/core5/cache/%s", shared.root, providers[i]);
        ok = n > 0 && (size_t)n < sizeof(dir) && meshcore_storage_remove_tree(dir);
    }
    if (shared.live != NULL && shared.live->tiles != NULL) {
        meshcore_tiles_forget(shared.live->tiles);
        lv_obj_invalidate(shared.live->map);
    }
    return ok;
}

meshcore_geo_point_t meshcore_map_centre(void)
{
    if (shared.live != NULL)
        return meshcore_geo_from_pixel(shared.live->cx, shared.live->cy, shared.live->zoom);
    const char *city = NULL;
    return meshcore_geo_capital("fr", &city);
}

void meshcore_map_set_network(bool online)
{
    shared.network = online;
    update_online();
    if (shared.live != NULL)
        update_note(shared.live);
}

/* ---- API keys ----------------------------------------------------------------------------- */

static meshcore_keys_t *keys_store;

/* Keys known or changed: with no basemap chosen, the default may follow. */
static void reselect_default(void)
{
    ensure_config();
    if (shared.config.basemap[0] != '\0')
        return;
    char before[sizeof(shared.current.id)];
    snprintf(before, sizeof(before), "%s", shared.has_current ? shared.current.id : "");
    select_basemap();
    if (shared.live != NULL && strcmp(before, shared.has_current ? shared.current.id : "") != 0) {
        apply_basemap(shared.live);
        update_note(shared.live);
    }
}

void meshcore_map_set_keys(meshcore_keys_t *keys)
{
    keys_store = keys;
    push_keys();
    reselect_default();
}

meshcore_keys_t *meshcore_map_keys(void)
{
    /* Without a platform store: RAM only, checks answered by test doubles
     * (simulator, tests). */
    static meshcore_keys_memory_t memory;
    static meshcore_keys_t fallback;
    static bool ready;
    if (keys_store != NULL)
        return keys_store;
    if (!ready) {
        meshcore_key_backend_t ram = meshcore_keys_memory_backend(&memory);
        meshcore_keys_init(&fallback, &ram, true);
        ready = true;
    }
    return &fallback;
}

/* ---- Network ------------------------------------------------------------------------------- */

static void update_online(void)
{
    ensure_config();
    bool online = shared.network && !shared.config.offline_only;
    static int told = -1;
    if (shared.fetcher != NULL && told != (int)online) {
        told = online;
        meshcore_trace("réseau", "téléchargement %s (accès Internet %s%s, transport %s)",
                       online ? "possible" : "arrêté", shared.network ? "vérifié" : "absent",
                       shared.config.offline_only ? ", hors ligne strict" : "",
                       shared.transport_real ? "HTTPS réel (OpenSSL)" : "de test");
    }
    meshcore_fetcher_set_online(shared.fetcher, online);
}

/* The downloader holds its own copy of each key (wiped when replaced). */
static void push_keys(void)
{
    if (shared.fetcher == NULL)
        return;
    meshcore_keys_t *keys = meshcore_map_keys();
    for (unsigned int i = 0; i < MESHCORE_KEY_COUNT; ++i) {
        char key[MESHCORE_KEY_MAX + 1];
        bool has = meshcore_keys_copy(keys, (meshcore_key_id_t)i, key, sizeof(key));
        meshcore_fetcher_set_key(shared.fetcher, (meshcore_key_id_t)i, has ? key : NULL);
        meshcore_keys_wipe(key, sizeof(key));
        /* Presence only: never a character of the key. */
        meshcore_trace("carte", "clé %s transmise au téléchargeur : %s", meshcore_keys_name((meshcore_key_id_t)i),
                       has ? "oui" : "non (absente)");
    }
}

void meshcore_map_keys_changed(void)
{
    push_keys();
    reselect_default();
}

bool meshcore_map_set_transport(const meshcore_http_transport_t *transport)
{
    if (shared.fetcher != NULL || transport == NULL)
        return false; /* once, before the screens */
    shared.fetcher = meshcore_fetcher_create(transport, true);
    if (shared.fetcher == NULL)
        return false;
    shared.transport_real = transport->real;
    shared.transport = *transport;
    shared.locate_ready = meshcore_iplocate_init(&shared.locate, &shared.transport);
    ensure_config();
    char path[MESHCORE_STORAGE_PATH_SIZE + 48];
    snprintf(path, sizeof(path), "%s/core5/cache/geoapify/quota.txt", shared.root);
    meshcore_quota_init(&shared.quota, shared.root[0] ? path : NULL, 3000.0, 0.25);
    meshcore_fetcher_set_quota(shared.fetcher, &shared.quota);
    meshcore_fetcher_set_memory(shared.fetcher, tile_memory());
    meshcore_fetcher_set_cache_budget(shared.fetcher, (uint64_t)shared.config.cache_mib << 20);
    push_keys();
    update_online();
    resume_job();
    return true;
}

bool meshcore_map_network_real(void) { return shared.fetcher != NULL && shared.transport_real; }
bool meshcore_map_online(void) { ensure_config(); return shared.network && !shared.config.offline_only; }
bool meshcore_map_network(void) { return shared.network; }

bool meshcore_map_check_key(meshcore_key_id_t id)
{
    if (shared.fetcher == NULL || !meshcore_map_online())
        return false;
    const meshcore_basemap_t *b = NULL;
    if (shared.has_current && ((id == MESHCORE_KEY_CARTO) == (shared.current.provider == MESHCORE_PROVIDER_CARTO)) &&
        shared.current.online)
        b = &shared.current;
    if (b == NULL)
        b = meshcore_basemap_find(&shared.basemaps, id == MESHCORE_KEY_CARTO ? "carto/dark_all" : "geoapify/dark-matter");
    if (b == NULL || !meshcore_fetcher_check(shared.fetcher, b))
        return false;
    meshcore_keys_checking(meshcore_map_keys(), id);
    return true;
}

void meshcore_map_shutdown(void)
{
    meshcore_fetcher_destroy(shared.fetcher); /* joins the download threads */
    shared.fetcher = NULL;
    if (shared.locate_ready)
        meshcore_iplocate_deinit(&shared.locate); /* joins a request still running */
    shared.locate_ready = false;
    shared.transport_real = false;
    meshcore_tile_memory_clear(tile_memory()); /* its lock stays for a map still alive */
}

/* ---- Area downloads (Geoapify zones, GPS prefetch) ----------------------------------- */

static bool job_path(bool permanent, char *out, size_t size)
{
    int n = snprintf(out, size, permanent ? "%s/core5/maps/.download" : "%s/core5/cache/geoapify/.prefetch", shared.root);
    return shared.root[0] != '\0' && n > 0 && (size_t)n < size;
}

static meshcore_tile_area_t zone_area(meshcore_geo_point_t centre)
{
    meshcore_tile_area_t a = {centre.latitude, centre.longitude, (double)shared.config.radius_km,
                              shared.config.zoom_min, shared.config.zoom_max};
    return a;
}

const char *meshcore_map_zone_refusal(void)
{
    ensure_config();
    if (!shared.has_current || !shared.current.online || !shared.current.permanent_allowed)
        return shared.has_current && shared.current.provider == MESHCORE_PROVIDER_CARTO
                   ? "CARTO n’autorise ni le stockage permanent ni le téléchargement massif."
                   : "Carte locale : à préparer sur un ordinateur (docs/MAPS.md).";
    if (shared.config.offline_only)
        return "Hors ligne strict : aucun téléchargement.";
    if (shared.fetcher == NULL || !shared.network)
        return "Pas d’accès Internet : connecte le Wi-Fi.";
    if (!meshcore_keys_has(meshcore_map_keys(), MESHCORE_KEY_GEOAPIFY))
        return "Clé Geoapify absente (Clés API ci-dessus).";
    if (shared.root[0] == '\0' || !shared.card.present)
        return "microSD absente.";
    meshcore_fetch_job_t js;
    meshcore_fetcher_job_status(shared.fetcher, &js);
    if (js.active)
        return "Un téléchargement est déjà en cours.";
    meshcore_tile_area_t a = zone_area(meshcore_map_centre());
    uint64_t need = meshcore_tile_area_count(&a) * MESHCORE_TILE_AVERAGE_BYTES + MESHCORE_CACHE_RESERVE_BYTES;
    if (meshcore_storage_free_bytes(shared.root) < need)
        return "Place insuffisante sur la microSD pour cette zone.";
    return NULL;
}

bool meshcore_map_zone_start(void)
{
    char path[MESHCORE_STORAGE_PATH_SIZE + 48];
    if (meshcore_map_zone_refusal() != NULL || !job_path(true, path, sizeof(path)))
        return false;
    meshcore_tile_area_t a = zone_area(meshcore_map_centre());
    return meshcore_fetcher_job_start(shared.fetcher, &shared.current, &a, true, path);
}

void meshcore_map_zone_pause(void) { meshcore_fetcher_job_pause(shared.fetcher); }
bool meshcore_map_zone_continue(void) { return meshcore_fetcher_job_continue(shared.fetcher); }
void meshcore_map_zone_cancel(void) { meshcore_fetcher_job_cancel(shared.fetcher); }

void meshcore_map_zone_status(meshcore_fetch_job_t *status)
{
    if (status == NULL)
        return;
    memset(status, 0, sizeof(*status));
    bool was = false;
    meshcore_fetcher_job_status(shared.fetcher, status);
    was = status->active && (status->state == MESHCORE_JOB_DONE) && status->permanent;
    if (was) {
        select_basemap(); /* the permanent folder now holds tiles */
        if (shared.live != NULL)
            update_note(shared.live);
    }
}

/* A download interrupted by a reboot comes back paused. */
static void resume_job(void)
{
    char path[MESHCORE_STORAGE_PATH_SIZE + 48];
    for (int permanent = 1; permanent >= 0; --permanent) {
        if (!job_path(permanent != 0, path, sizeof(path)) || !meshcore_storage_is_file(path))
            continue;
        for (size_t i = 0; i < shared.basemaps.count; ++i)
            if (meshcore_fetcher_job_resume(shared.fetcher, &shared.basemaps.items[i], path))
                return;
    }
}

void meshcore_map_set_position(meshcore_geo_point_t position, bool from_gps)
{
    if (!from_gps) {
        meshcore_map_point_at(position);
        return;
    }
    if (meshcore_geo_valid(position)) {
        ensure_config();
        bool first = !shared.gps_fix;
        shared.gps = position;
        shared.gps_fix = true;
        if (position_touch() && first && shared.config.gps_enabled && shared.live != NULL)
            glide_to(shared.live, position, POSITION_ZOOM); /* the first fix: go there */
        if (first)
            meshcore_trace("position", "GPS : première position reçue");
    }
    static meshcore_geo_point_t last;
    static bool has_last;
    ensure_config();
    if (!from_gps || !shared.config.gps_enabled || !shared.config.prefetch || !meshcore_geo_valid(position) || shared.fetcher == NULL ||
        !shared.has_current || !shared.current.prefetch_allowed || meshcore_map_zone_refusal() != NULL)
        return;
    /* Again only after moving half the radius: no repeated downloads. */
    if (has_last) {
        double dlat = (position.latitude - last.latitude) * 111.0;
        double dlon = (position.longitude - last.longitude) * 111.0 * cos(position.latitude * 3.14159265358979 / 180.0);
        if (sqrt(dlat * dlat + dlon * dlon) < shared.config.radius_km / 2.0)
            return;
    }
    char path[MESHCORE_STORAGE_PATH_SIZE + 48];
    meshcore_tile_area_t a = zone_area(position);
    if (job_path(false, path, sizeof(path)) && meshcore_fetcher_job_start(shared.fetcher, &shared.current, &a, false, path)) {
        last = position;
        has_last = true;
    }
}
