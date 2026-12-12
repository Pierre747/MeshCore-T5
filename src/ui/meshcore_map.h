#ifndef MESHCORE_MAP_H
#define MESHCORE_MAP_H
/* Map screen: a dark tactical map over the whole Carte page, behind the
 * titles and the module state (workspace backdrop), fading out towards the
 * edges of the page.
 *
 * - Tiles of the selected basemap (meshcore_basemap.h, docs/MAPS.md) read
 *   and decoded by a worker thread (meshcore_tiles.h): the drawing never
 *   waits for the microSD card. Missing tiles show a lower zoom enlarged,
 *   else the graticule (lines of latitude and longitude). The attribution
 *   of the basemap stays visible while its tiles are shown.
 * - Status line: where the tiles come from (HORS LIGNE, CACHE, EN LIGNE,
 *   HORS LIGNE STRICT), coordinates of the centre, zoom (2 to 19).
 * - Drag to move, + and − (or a double tap) to zoom, ⌖ to come back to the
 *   centre. The centre starts on the default position: for now the capital
 *   of the interface language (meshcore_geo_capital); the GPS and a position
 *   set in Options will take over. A default position is never announced.
 * - The card is watched: removed or inserted, everything is read again.
 *
 * UI thread only (the worker is internal). */
#include "lvgl/lvgl.h"
#include "app/meshcore_basemap.h"
#include "app/meshcore_geo.h"
#include "app/meshcore_model.h"
#include "app/meshcore_http.h"
#include "app/meshcore_keys.h"
#include "app/meshcore_map_config.h"
#include "app/meshcore_tiles.h"
#include "app/meshcore_tile_fetch.h"

/* Root of the microSD card (copied); NULL: none. Maps live in core5/maps
 * and core5/cache under it. Simulator: MESHCORE_SD or ./sdcard; Tab5:
 * /sdcard. */
void meshcore_map_set_storage(const char *root);

/* Turns the workspace into a backdrop page and fills it; the handle is the
 * map, child of the workspace body. NULL on failure. */
lv_obj_t *meshcore_map_create(lv_obj_t *workspace);
/* MeshCore nodes with an advertised position (contacts and nodes heard),
 * drawn over the tiles; a touch on one opens its card. NULL: none. */
void meshcore_map_bind_model(lv_obj_t *map, meshcore_model_t *model);
/* The model changed: redrawn when the nodes did (cheap otherwise). */
void meshcore_map_update(lv_obj_t *map);
/* Centre and zoom (MESHCORE_GEO_MIN_ZOOM..MESHCORE_GEO_MAX_ZOOM, clamped);
 * label names the place in the status line ("" for none). */
bool meshcore_map_set_view(lv_obj_t *map, meshcore_geo_point_t centre, unsigned int zoom, const char *label);
/* Zooms by delta steps around the centre; false at a limit. */
bool meshcore_map_zoom(lv_obj_t *map, int delta);
/* Moves the view by a drag of dx, dy screen pixels. */
void meshcore_map_pan(lv_obj_t *map, int32_t dx, int32_t dy);

typedef struct {
    meshcore_geo_point_t centre;
    unsigned int zoom;
    bool storage;              /* the card is there */
    unsigned int tiles_drawn;  /* last frame: tiles drawn (of which ...) */
    unsigned int tiles_cache;  /* ... from the temporary cache (microSD) */
    unsigned int tiles_memory; /* ... downloaded in this session (RAM) */
    int acquisition;           /* meshcore_acquire_phase_t of the loading sequence */
    unsigned int tiles_parent; /* ... enlarged from a lower zoom */
    unsigned int tiles_pending; /* being read */
    unsigned int tiles_missing; /* places drawn as graticule */
    char basemap[48];          /* id of the basemap shown */
    char indicator[24];        /* HORS LIGNE, CACHE, EN LIGNE, HORS LIGNE STRICT */
    char status[192];          /* indicator, coordinates, zoom, GPS satellites */
    char note[192];            /* attribution or why nothing is shown */
    meshcore_tiles_t *tiles;   /* for tests: meshcore_tiles_stats */
    lv_obj_t *zoom_in, *zoom_out, *recentre; /* for tests */
    /* Position and reticle. */
    int position;              /* meshcore_map_position_source_t shown by the reticle */
    meshcore_geo_point_t position_point;
    bool reticle_locking;      /* lock-on running */
    bool tap_pending;          /* a single tap waits for a possible second one */
    /* Coordinates card (long press). */
    bool card_open;
    meshcore_geo_point_t card_point;
    char card_coordinates[MESHCORE_GEO_TEXT_SIZE]; /* "44.49850 N, 0.16600 E", what COPIER copies */
    lv_obj_t *card, *card_copy, *card_use, *card_close;
    char card_title[64], card_line[192];
    /* MeshCore nodes drawn last frame (for tests: where they are). */
    unsigned int node_markers, node_labels;
    int node_selected; /* node index of the open card, -1 none */
#define MESHCORE_MAP_SNAPSHOT_SPOTS 16U
    lv_point_t spots[MESHCORE_MAP_SNAPSHOT_SPOTS];
    unsigned int spot_nodes[MESHCORE_MAP_SNAPSHOT_SPOTS];
} meshcore_map_snapshot_t;
bool meshcore_map_snapshot(lv_obj_t *map, meshcore_map_snapshot_t *output);

/* ---- Shared with Options > Carte ---------------------------------------------------- */

const meshcore_map_config_t *meshcore_map_config(void);
/* Copies (sanitized) and applies: a new basemap is shown at once. */
void meshcore_map_set_config(const meshcore_map_config_t *config);
/* Basemaps on the card now (scanned again) and the one shown. */
const meshcore_basemap_list_t *meshcore_map_basemaps(void);
const meshcore_basemap_t *meshcore_map_current_basemap(void);
bool meshcore_map_card_present(void);
/* Temporary tiles: bytes used, removal (core5/cache only, never the
 * permanent maps). */
uint64_t meshcore_map_cache_used(void);
bool meshcore_map_clear_cache(void);
/* Centre of the map on screen (else the default position). */
meshcore_geo_point_t meshcore_map_centre(void);
/* Internet reachable (Wi-Fi manager, or the computer in the simulator). */
void meshcore_map_set_network(bool online);
/* Network transport for tile downloads and key checks (copied); once,
 * before the screens. Without one (tests), keys get test answers. */
bool meshcore_map_set_transport(const meshcore_http_transport_t *transport);
/* A transport going to the real Internet is set. */
bool meshcore_map_network_real(void);
/* Internet reachable and strict offline mode off. */
bool meshcore_map_online(void);
/* Internet reachable (the Wi-Fi check), whatever the Hors ligne setting. */
bool meshcore_map_network(void);
/* Real check of a key (asynchronous); false without transport or offline. */
bool meshcore_map_check_key(meshcore_key_id_t id);
/* A key was saved or erased: the downloader takes the new one. */
void meshcore_map_keys_changed(void);
/* Geoapify zone around the map's centre (radius and zooms of the settings),
 * kept permanently. Refusal: why it cannot start now (NULL: it can). */
const char *meshcore_map_zone_refusal(void);
bool meshcore_map_zone_start(void);
void meshcore_map_zone_pause(void);
bool meshcore_map_zone_continue(void);
void meshcore_map_zone_cancel(void);
void meshcore_map_zone_status(meshcore_fetch_job_t *status);
/* ---- Position ------------------------------------------------------------------------
 * Where "I am", shown by the tactical reticle (meshcore_map_reticle.h); no
 * reticle while there is none:
 * - GPS: a fix from the module, used while Options > Carte > GPS is on;
 * - FIXED: the fixed position of Options (coordinates), kept in the
 *   settings;
 * - POINTED: a point touched on the map (session only).
 * With the GPS on and a fix, the GPS wins; otherwise the latest of FIXED
 * and POINTED. A touch on the map recentres on the point; without a GPS
 * fix it also becomes the POINTED position and the reticle locks on it.
 * Nothing here is sent on the mesh, except, when the user asks for it
 * (Options > Profil > Position dans les annonces, 0.8.0), the GPS or FIXED
 * position, rounded or not, given to the radio for its adverts; a POINTED
 * position never is. */
typedef enum {
    MESHCORE_MAP_POSITION_NONE = 0,
    MESHCORE_MAP_POSITION_GPS,
    MESHCORE_MAP_POSITION_FIXED,
    MESHCORE_MAP_POSITION_POINTED,
    /* 0.9.2: from the Internet address (Options > Système > GPS, on by
     * default), when there is no other: a town-level zone on the map, never
     * on the mesh, never for distances or the radar. */
    MESHCORE_MAP_POSITION_APPROX,
} meshcore_map_position_source_t;
typedef struct {
    meshcore_map_position_source_t source;
    meshcore_geo_point_t point;
    char place[48];                      /* APPROX: the town when known, else "" */
    bool gps_fix;                        /* the GPS has a fix (used or not) */
    uint32_t serial;                     /* changes with the position or its source */
} meshcore_map_position_t;
void meshcore_map_position(meshcore_map_position_t *out);
/* A point touched on the map (or chosen on the coordinates card). */
bool meshcore_map_point_at(meshcore_geo_point_t point);
/* The GPS lost its fix (or the module went away). */
void meshcore_map_gps_lost(void);

/* A position: from the GPS (from_gps), it becomes the GPS fix shown by the
 * reticle while the GPS is on, and may start the prefetch (setting on,
 * Geoapify, after moving half the radius). Not from the GPS: a pointed
 * position (as meshcore_map_point_at). A default position never prefetches. */
void meshcore_map_set_position(meshcore_geo_point_t position, bool from_gps);
/* Forgets the approximate position and asks again when it can (tests, a
 * new network). */
void meshcore_map_forget_approx(void);
/* Stops the downloads (end of program, tests), after the screens. */
void meshcore_map_shutdown(void);
/* API keys (borrowed, outlives the screens): the platform store, e.g. the
 * encrypted NVS of the Tab5. NULL: a RAM store whose checks are answered by
 * test doubles (simulator, tests). */
void meshcore_map_set_keys(meshcore_keys_t *keys);
meshcore_keys_t *meshcore_map_keys(void);
#endif
