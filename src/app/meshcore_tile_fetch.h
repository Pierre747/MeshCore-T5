#ifndef MESHCORE_TILE_FETCH_H
#define MESHCORE_TILE_FETCH_H
/* Downloads the tiles the map lacks from the provider of the basemap shown
 * (CARTO, Geoapify), checks them, keeps them in the temporary cache and
 * says so; checks API keys with a real request.
 *
 * - At most two requests at a time (MESHCORE_FETCH_WORKERS), in worker
 *   threads: the screen and MeshCore never wait for the network.
 * - Requests no longer on screen are dropped, or cancelled while running
 *   (meshcore_fetcher_want).
 * - Errors: 401 → key refused, 403 → key restricted, 429 → quota (pause,
 *   Retry-After), 5xx / timeout / TLS / network → pause growing 1 to 60 s;
 *   a refused key stops every request to its provider until it changes.
 * - Geoapify requests are counted in a daily quota (meshcore_quota_t).
 * - Files are checked (decoded) before they enter the cache; Cache-Control
 *   no-store is obeyed; a shorter max-age shortens a CARTO tile's life.
 * - CARTO answers an unknown key with a watermarked "API KEY REQUIRED"
 *   tile and HTTP 200: a check compares the tile fetched with the key to the
 *   same tile without key; identical means refused, and that tile is never
 *   cached afterwards.
 * - Keys are copied in, wiped when replaced, never in an event, a log or an
 *   error text.
 *
 * Events are taken by the UI thread with meshcore_fetcher_poll(). */
#include "meshcore_basemap.h"
#include "meshcore_clock.h"
#include "meshcore_http.h"
#include "meshcore_keys.h"
#include "meshcore_tile_job.h"
#include "meshcore_tile_memory.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Download threads. The Tab5 builds with 1 (firmware CMakeLists): each
 * HTTPS connection costs internal RAM the microSD and the C6 link need
 * (0.6.8: both starved while two workers downloaded tiles). */
#ifndef MESHCORE_FETCH_WORKERS
#define MESHCORE_FETCH_WORKERS 2
#endif
#define MESHCORE_FETCH_QUEUE 32
/* A worker closes its kept connection (meshcore_http_release) after this
 * long without a request: it holds internal RAM on the Tab5 (0.9.2). */
#ifndef MESHCORE_FETCH_IDLE_CLOSE_MS
#define MESHCORE_FETCH_IDLE_CLOSE_MS 20000U
#endif

typedef enum {
    MESHCORE_FETCH_EVENT_NONE = 0,
    MESHCORE_FETCH_EVENT_TILE,       /* z/x/y of basemap now in the cache */
    MESHCORE_FETCH_EVENT_NO_TILE,    /* the server has none, or it could not be kept */
    MESHCORE_FETCH_EVENT_KEY,        /* answer about a key (check or tile request) */
    MESHCORE_FETCH_EVENT_PAUSE,      /* provider paused for `seconds` */
    MESHCORE_FETCH_EVENT_QUOTA_LOCAL, /* daily Geoapify budget used up */
} meshcore_fetch_event_type_t;

typedef struct {
    meshcore_fetch_event_type_t type;
    char basemap[48];
    unsigned int z;
    uint32_t x, y;
    meshcore_key_id_t key;
    meshcore_key_answer_t answer;
    bool from_check;      /* KEY: answer of meshcore_fetcher_check */
    unsigned int seconds; /* PAUSE */
    char detail[64];      /* "HTTP 503", "Délai dépassé"... never a key or URL */
} meshcore_fetch_event_t;

typedef struct {
    unsigned int requests, tiles, no_tiles, refused, quota, retries, cancelled, dropped, rejected, not_cached,
        watermarks, purges;
    unsigned int idle_closed; /* kept connections closed after a quiet spell (0.9.2) */
} meshcore_fetch_stats_t;

typedef struct meshcore_fetcher meshcore_fetcher_t;
typedef uint64_t (*meshcore_fetch_time_t)(void *user); /* monotonic milliseconds */

/* threaded: MESHCORE_FETCH_WORKERS threads; otherwise meshcore_fetcher_work()
 * runs in the caller (tests). The transport is copied. */
meshcore_fetcher_t *meshcore_fetcher_create(const meshcore_http_transport_t *transport, bool threaded);
void meshcore_fetcher_destroy(meshcore_fetcher_t *fetcher);

/* Settings (any thread). */
void meshcore_fetcher_set_online(meshcore_fetcher_t *fetcher, bool online);
void meshcore_fetcher_set_key(meshcore_fetcher_t *fetcher, meshcore_key_id_t id, const char *key);
void meshcore_fetcher_set_clock(meshcore_fetcher_t *fetcher, meshcore_clock_reading_t (*clock)(void *), void *user);
void meshcore_fetcher_set_time(meshcore_fetcher_t *fetcher, meshcore_fetch_time_t time, void *user);
/* Geoapify daily quota (borrowed, used under the fetcher's lock). */
void meshcore_fetcher_set_quota(meshcore_fetcher_t *fetcher, meshcore_quota_t *quota);
/* Downloaded tiles also go to RAM, where the tile reader finds them, card
 * or no card (borrowed; NULL: card cache only). */
void meshcore_fetcher_set_memory(meshcore_fetcher_t *fetcher, meshcore_tile_memory_t *memory);
/* Cache budget: the cache folder is trimmed every 200 stored tiles. */
void meshcore_fetcher_set_cache_budget(meshcore_fetcher_t *fetcher, uint64_t max_bytes);

/* Asks for a tile (any thread, e.g. the tile reader's miss hook). False
 * when offline, without key, paused, already asked or the queue is full. */
bool meshcore_fetcher_request(meshcore_fetcher_t *fetcher, const meshcore_basemap_t *base, unsigned int z,
                              uint32_t x, uint32_t y);
/* The tiles on screen (packed z << 40 | x << 20 | y) of basemap_id: any
 * other tile request is dropped or cancelled. */
void meshcore_fetcher_want(meshcore_fetcher_t *fetcher, const char *basemap_id, const uint64_t *tiles, size_t count);
/* Checks the key of base's provider with a real request (asynchronous). */
bool meshcore_fetcher_check(meshcore_fetcher_t *fetcher, const meshcore_basemap_t *base);
/* Whether a provider is paused, and for how long (seconds). */
unsigned int meshcore_fetcher_paused(meshcore_fetcher_t *fetcher, meshcore_provider_t provider);

/* UI thread: next event, false when none. */
bool meshcore_fetcher_poll(meshcore_fetcher_t *fetcher, meshcore_fetch_event_t *event);
/* Runs one queued request in the caller's thread; false when none ready. */
bool meshcore_fetcher_work(meshcore_fetcher_t *fetcher);
bool meshcore_fetcher_busy(meshcore_fetcher_t *fetcher);
void meshcore_fetcher_stats(meshcore_fetcher_t *fetcher, meshcore_fetch_stats_t *stats);

uint64_t meshcore_fetch_pack(unsigned int z, uint32_t x, uint32_t y);

/* ---- Area download (zone, GPS prefetch) ------------------------------------------
 * Runs inside the same two workers, one tile at a time and only when no
 * tile of the screen waits: never more than two requests in all. Only
 * where the provider allows it (meshcore_tile_job_start). Progress is saved
 * after every step (resume after a reboot). */
typedef struct {
    bool active;              /* a job exists (running or paused) */
    meshcore_job_state_t state;
    meshcore_job_reason_t reason;
    bool permanent;
    char basemap[48];
    uint64_t total, done, fetched, skipped, failed;
} meshcore_fetch_job_t;

/* Starts (or, with resume true, reloads from state_path) a job; replaces
 * none: false while another one exists. */
bool meshcore_fetcher_job_start(meshcore_fetcher_t *fetcher, const meshcore_basemap_t *base,
                                const meshcore_tile_area_t *area, bool permanent, const char *state_path);
bool meshcore_fetcher_job_resume(meshcore_fetcher_t *fetcher, const meshcore_basemap_t *base, const char *state_path);
void meshcore_fetcher_job_pause(meshcore_fetcher_t *fetcher);
bool meshcore_fetcher_job_continue(meshcore_fetcher_t *fetcher);
void meshcore_fetcher_job_cancel(meshcore_fetcher_t *fetcher);
void meshcore_fetcher_job_status(meshcore_fetcher_t *fetcher, meshcore_fetch_job_t *status);
#endif
