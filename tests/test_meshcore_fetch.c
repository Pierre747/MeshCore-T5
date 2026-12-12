/* Network part without a network: tile URLs, key masking, HTTP parsing,
 * verdicts, backoff, and the downloader against a scripted server (tiles
 * stored, 401 / 403 / 429 / 5xx / TLS, pauses, cancellation of tiles off
 * screen, daily quota, CARTO watermark check, no-store and max-age, full
 * card, corrupt answers, worker threads) — and no key in any event. */
#define _POSIX_C_SOURCE 200809L
#include "app/meshcore_http.h"
#include "app/meshcore_png.h"
#include "app/meshcore_storage.h"
#include "app/meshcore_tile_fetch.h"
#include "app/meshcore_tiles.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <zlib.h>

#define CHECK(condition)                                                                                   \
    do {                                                                                                   \
        if (!(condition)) {                                                                                \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);                                \
            exit(EXIT_FAILURE);                                                                            \
        }                                                                                                  \
    } while (0)

#define NOW 1800000000LL
static const char *const GEO_KEY = "6dc7fb95a3b246cfa0f3bcef5ce9ed9a";
static const char *const CARTO_KEY = "carto-key-0123456789abcdef";
static char card[64];

/* ---- A solid 256 × 256 PNG (stored deflate through zlib) ---------------------------- */

static size_t put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
    return 4;
}

static size_t chunk(uint8_t *out, const char *type, const uint8_t *data, size_t size)
{
    size_t n = put32(out, (uint32_t)size);
    memcpy(out + n, type, 4);
    if (size)
        memcpy(out + 8, data, size);
    n = 8 + size;
    return n + put32(out + n, meshcore_png_crc32(0, out + 4, size + 4));
}

static size_t solid_png(uint8_t *out, uint8_t r, uint8_t g, uint8_t b)
{
    static uint8_t raw[(256 * 3 + 1) * 256], packed[300000];
    for (int y = 0; y < 256; ++y) {
        raw[y * 769] = 0;
        for (int x = 0; x < 256; ++x) {
            raw[y * 769 + 1 + 3 * x] = r;
            raw[y * 769 + 2 + 3 * x] = g;
            raw[y * 769 + 3 + 3 * x] = b;
        }
    }
    uLongf n = sizeof(packed);
    CHECK(compress2(packed, &n, raw, sizeof(raw), 6) == Z_OK);
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    uint8_t ihdr[13] = {0, 0, 1, 0, 0, 0, 1, 0, 8, 2, 0, 0, 0};
    memcpy(out, sig, 8);
    size_t k = 8;
    k += chunk(out + k, "IHDR", ihdr, 13);
    k += chunk(out + k, "IDAT", packed, n);
    k += chunk(out + k, "IEND", NULL, 0);
    return k;
}

/* ---- Scripted server ------------------------------------------------------------------- */

typedef enum { S_TILE, S_STATUS, S_TLS, S_SLOW, S_GARBAGE, S_WATERMARK } script_t;

typedef struct {
    script_t script;
    int status;
    unsigned int retry_after;
    long max_age;
    bool no_store, keyless_watermark;
    unsigned int calls, keyless_calls;
    char last_path[600];
} server_t;

static server_t server;
static uint8_t tile_png[200000], watermark_png[200000];
static size_t tile_size, watermark_size;

/* Monotonic time of the threaded test, moved by hand (idle close). */
static uint64_t idle_ms = 1000;
static uint64_t idle_time(void *user)
{
    (void)user;
    return __atomic_load_n(&idle_ms, __ATOMIC_SEQ_CST);
}
/* Connections closed by the threads that end (meshcore_http_release). */
static unsigned int released;
static void fake_release(void *context)
{
    (void)context;
    __atomic_add_fetch(&released, 1U, __ATOMIC_SEQ_CST);
}

static meshcore_http_outcome_t fake_get(void *context, const meshcore_http_request_t *rq, meshcore_http_response_t *rs,
                                        meshcore_http_cancel_t cancel, void *user)
{
    server_t *s = context;
    __atomic_add_fetch(&s->calls, 1U, __ATOMIC_SEQ_CST); /* read by the test thread */
    snprintf(s->last_path, sizeof(s->last_path), "%s", rq->path);
    bool keyed = strstr(rq->path, "key=") != NULL || strstr(rq->path, "apiKey=") != NULL;
    if (!keyed)
        ++s->keyless_calls;
    rs->status = 0;
    rs->size = 0;
    rs->max_age = s->max_age;
    rs->no_store = s->no_store;
    rs->retry_after = s->retry_after;
    if (s->script == S_TLS)
        return rs->outcome = MESHCORE_HTTP_ERR_TLS;
    if (s->script == S_SLOW) {
        for (int i = 0; i < 2000; ++i) { /* until cancelled */
            if (cancel != NULL && cancel(user))
                return rs->outcome = MESHCORE_HTTP_ERR_CANCELLED;
            struct timespec t = {0, 1000000};
            nanosleep(&t, NULL);
        }
        return rs->outcome = MESHCORE_HTTP_ERR_TIMEOUT;
    }
    rs->status = s->script == S_STATUS ? s->status : 200;
    const uint8_t *body = NULL;
    size_t size = 0;
    if (s->script == S_GARBAGE) {
        body = (const uint8_t *)"not a picture";
        size = 13;
    } else if (rs->status == 200) {
        bool mark = s->script == S_WATERMARK || (!keyed && s->keyless_watermark);
        body = mark ? watermark_png : tile_png;
        size = mark ? watermark_size : tile_size;
    }
    if (size > rs->capacity)
        return rs->outcome = MESHCORE_HTTP_ERR_TOO_LARGE;
    if (size)
        memcpy(rs->body, body, size);
    rs->size = size;
    return rs->outcome = MESHCORE_HTTP_DONE;
}

static uint64_t fake_ms;
static uint64_t fake_time(void *user)
{
    (void)user;
    return fake_ms;
}

static meshcore_clock_reading_t fixed_clock(void *user)
{
    (void)user;
    meshcore_clock_reading_t r = {NOW, true};
    return r;
}

static uint64_t free_space = UINT64_MAX;
static uint64_t fake_free(const char *path)
{
    (void)path;
    return free_space;
}

static unsigned int drain(meshcore_fetcher_t *f, meshcore_fetch_event_t *events, unsigned int max)
{
    unsigned int n = 0;
    meshcore_fetch_event_t e;
    while (meshcore_fetcher_poll(f, &e)) {
        CHECK(strstr(e.detail, GEO_KEY) == NULL && strstr(e.detail, CARTO_KEY) == NULL);
        if (n < max)
            events[n] = e;
        ++n;
    }
    return n;
}

static bool has_event(const meshcore_fetch_event_t *e, unsigned int n, meshcore_fetch_event_type_t type)
{
    for (unsigned int i = 0; i < n; ++i)
        if (e[i].type == type)
            return true;
    return false;
}

static const meshcore_fetch_event_t *find_event(const meshcore_fetch_event_t *e, unsigned int n,
                                                meshcore_fetch_event_type_t type)
{
    for (unsigned int i = 0; i < n; ++i)
        if (e[i].type == type)
            return &e[i];
    return NULL;
}

/* ---- Pure parts --------------------------------------------------------------------------- */

static void test_http(void)
{
    meshcore_basemap_list_t list;
    meshcore_basemap_scan(NULL, &list);
    const meshcore_basemap_t *carto = meshcore_basemap_find(&list, "carto/dark_all");
    const meshcore_basemap_t *geo = meshcore_basemap_find(&list, "geoapify/dark-matter");
    meshcore_http_request_t rq;
    CHECK(meshcore_http_tile_request(carto, CARTO_KEY, 12, 2074, 1409, &rq));
    CHECK(strcmp(rq.host, "basemaps.cartocdn.com") == 0 && rq.port == 443);
    char expect[200];
    snprintf(expect, sizeof(expect), "/rastertiles/dark_all/12/2074/1409.png?key=%s", CARTO_KEY);
    CHECK(strcmp(rq.path, expect) == 0);
    CHECK(meshcore_http_tile_request(carto, NULL, 2, 2, 1, &rq) && strcmp(rq.path, "/rastertiles/dark_all/2/2/1.png") == 0);
    CHECK(meshcore_http_tile_request(geo, GEO_KEY, 3, 4, 2, &rq) && strcmp(rq.host, "maps.geoapify.com") == 0);
    snprintf(expect, sizeof(expect), "/v1/tile/dark-matter/3/4/2.png?apiKey=%s", GEO_KEY);
    CHECK(strcmp(rq.path, expect) == 0);
    CHECK(!meshcore_http_tile_request(geo, NULL, 3, 4, 2, &rq));         /* Geoapify needs its key */
    CHECK(!meshcore_http_tile_request(geo, GEO_KEY, 3, 8, 2, &rq));      /* x out of range */
    char red[300];
    meshcore_http_redact(expect, red, sizeof(red));
    CHECK(strcmp(red, "/v1/tile/dark-matter/3/4/2.png?apiKey=…") == 0);
    meshcore_http_redact("https://basemaps.cartocdn.com/x.png?a=1&key=SECRET123&b=2", red, sizeof(red));
    CHECK(strcmp(red, "https://basemaps.cartocdn.com/x.png?a=1&key=…&b=2") == 0);

    /* Parsing: plain, chunked, headers, truncation, size limit. */
    uint8_t body[64];
    meshcore_http_response_t r = {0};
    r.body = body;
    r.capacity = sizeof(body);
    const char *plain = "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: 5\r\n"
                        "Cache-Control: public, max-age=3600\r\n\r\nhello";
    CHECK(meshcore_http_parse((const uint8_t *)plain, strlen(plain), &r) == MESHCORE_HTTP_DONE);
    CHECK(r.status == 200 && r.size == 5 && memcmp(body, "hello", 5) == 0 && r.max_age == 3600 && !r.no_store);
    CHECK(strcmp(r.content_type, "image/png") == 0);
    const char *chunked = "HTTP/1.1 200 OK\r\ntransfer-encoding: chunked\r\nCache-Control: no-store\r\n\r\n"
                          "3\r\nabc\r\n4\r\ndefg\r\n0\r\n\r\n";
    CHECK(meshcore_http_parse((const uint8_t *)chunked, strlen(chunked), &r) == MESHCORE_HTTP_DONE);
    CHECK(r.size == 7 && memcmp(body, "abcdefg", 7) == 0 && r.no_store);
    const char *quota = "HTTP/1.1 429 Too Many Requests\r\nRetry-After: 120\r\nContent-Length: 0\r\n\r\n";
    CHECK(meshcore_http_parse((const uint8_t *)quota, strlen(quota), &r) == MESHCORE_HTTP_DONE);
    r.outcome = MESHCORE_HTTP_DONE;
    CHECK(r.status == 429 && r.retry_after == 120 && meshcore_http_verdict(&r) == MESHCORE_HTTP_QUOTA);
    const char *cut = "HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\nshort";
    CHECK(meshcore_http_parse((const uint8_t *)cut, strlen(cut), &r) == MESHCORE_HTTP_ERR_PROTOCOL);
    const char *bad_chunk = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n";
    CHECK(meshcore_http_parse((const uint8_t *)bad_chunk, strlen(bad_chunk), &r) == MESHCORE_HTTP_ERR_PROTOCOL);
    char big[200];
    snprintf(big, sizeof(big), "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n%0100d", 0);
    CHECK(meshcore_http_parse((const uint8_t *)big, strlen(big), &r) == MESHCORE_HTTP_ERR_TOO_LARGE);
    CHECK(meshcore_http_parse((const uint8_t *)"SSH-2.0 hello\r\n\r\n", 17, &r) == MESHCORE_HTTP_ERR_PROTOCOL);
    CHECK(meshcore_http_parse((const uint8_t *)"HTTP/1.1 200 OK\r\n", 17, &r) == MESHCORE_HTTP_ERR_PROTOCOL);

    /* Verdicts and what they prove about a key. */
    static const struct {
        meshcore_http_outcome_t outcome;
        int status;
        size_t size;
        meshcore_http_verdict_t verdict;
        meshcore_key_answer_t answer;
    } cases[] = {
        {MESHCORE_HTTP_DONE, 200, 10, MESHCORE_HTTP_TILE, MESHCORE_KEY_ANSWER_ACCEPTED},
        {MESHCORE_HTTP_DONE, 404, 0, MESHCORE_HTTP_NO_TILE, MESHCORE_KEY_ANSWER_ACCEPTED},
        {MESHCORE_HTTP_DONE, 401, 0, MESHCORE_HTTP_KEY_REFUSED, MESHCORE_KEY_ANSWER_REFUSED},
        {MESHCORE_HTTP_DONE, 403, 0, MESHCORE_HTTP_KEY_RESTRICTED, MESHCORE_KEY_ANSWER_RESTRICTED},
        {MESHCORE_HTTP_DONE, 429, 0, MESHCORE_HTTP_QUOTA, MESHCORE_KEY_ANSWER_QUOTA},
        {MESHCORE_HTTP_DONE, 503, 0, MESHCORE_HTTP_RETRY_LATER, MESHCORE_KEY_ANSWER_UNAVAILABLE},
        {MESHCORE_HTTP_ERR_TLS, 0, 0, MESHCORE_HTTP_RETRY_LATER, MESHCORE_KEY_ANSWER_UNAVAILABLE},
        {MESHCORE_HTTP_ERR_DNS, 0, 0, MESHCORE_HTTP_RETRY_LATER, MESHCORE_KEY_ANSWER_UNAVAILABLE},
        {MESHCORE_HTTP_DONE, 400, 0, MESHCORE_HTTP_FAILED, MESHCORE_KEY_ANSWER_UNAVAILABLE},
        {MESHCORE_HTTP_DONE, 200, 0, MESHCORE_HTTP_FAILED, MESHCORE_KEY_ANSWER_UNAVAILABLE},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        meshcore_http_response_t c = {0};
        c.outcome = cases[i].outcome;
        c.status = cases[i].status;
        c.size = cases[i].size;
        CHECK(meshcore_http_verdict(&c) == cases[i].verdict);
        CHECK(meshcore_http_key_answer(cases[i].verdict) == cases[i].answer);
    }
    meshcore_http_response_t tls = {0};
    tls.outcome = MESHCORE_HTTP_ERR_TLS;
    meshcore_http_describe(&tls, red, sizeof(red));
    CHECK(strcmp(red, "TLS : certificat ou chiffrement refusé") == 0);
    CHECK(meshcore_http_backoff(0, 0) == 0 && meshcore_http_backoff(1, 0) == 1 && meshcore_http_backoff(3, 0) == 4);
    CHECK(meshcore_http_backoff(10, 0) == 60 && meshcore_http_backoff(1, 300) == 300 && meshcore_http_backoff(2, 99999) == 3600);
}

/* ---- Downloader -------------------------------------------------------------------------------- */

static void test_fetcher(void)
{
    meshcore_basemap_list_t list;
    meshcore_basemap_scan(card, &list);
    meshcore_basemap_t geo = *meshcore_basemap_find(&list, "geoapify/dark-matter");
    meshcore_basemap_t carto = *meshcore_basemap_find(&list, "carto/dark_all");
    meshcore_http_transport_t t = {"test", false, fake_get, &server, fake_release};
    meshcore_fetcher_t *f = meshcore_fetcher_create(&t, false);
    CHECK(f != NULL);
    meshcore_fetcher_set_time(f, fake_time, NULL);
    meshcore_fetcher_set_clock(f, fixed_clock, NULL);
    meshcore_fetch_event_t ev[64];
    char path[320];

    /* Offline, then without key: nothing asked. */
    CHECK(!meshcore_fetcher_request(f, &geo, 12, 2074, 1409));
    meshcore_fetcher_set_online(f, true);
    CHECK(!meshcore_fetcher_request(f, &geo, 12, 2074, 1409));
    meshcore_fetcher_set_key(f, MESHCORE_KEY_GEOAPIFY, GEO_KEY);

    /* A tile: fetched, checked, cached, announced; the key is accepted. */
    server = (server_t){.script = S_TILE, .max_age = -1};
    CHECK(meshcore_fetcher_request(f, &geo, 12, 2074, 1409));
    CHECK(!meshcore_fetcher_request(f, &geo, 12, 2074, 1409)); /* already asked */
    CHECK(meshcore_fetcher_work(f) && !meshcore_fetcher_work(f));
    unsigned int n = drain(f, ev, 64);
    const meshcore_fetch_event_t *tile = find_event(ev, n, MESHCORE_FETCH_EVENT_TILE);
    CHECK(tile && tile->z == 12 && tile->x == 2074 && tile->y == 1409 && strcmp(tile->basemap, "geoapify/dark-matter") == 0);
    const meshcore_fetch_event_t *key = find_event(ev, n, MESHCORE_FETCH_EVENT_KEY);
    CHECK(key && key->answer == MESHCORE_KEY_ANSWER_ACCEPTED && key->key == MESHCORE_KEY_GEOAPIFY && !key->from_check);
    snprintf(path, sizeof(path), "%s/12/2074/1409.png", geo.cache);
    struct stat st;
    CHECK(stat(path, &st) == 0 && st.st_mtime == (time_t)NOW && (size_t)st.st_size == tile_size);
    CHECK(strstr(server.last_path, "apiKey=") != NULL);
    /* The tile store now reads it from the cache. */
    meshcore_tiles_t *store = meshcore_tiles_create(2, false);
    meshcore_tiles_set_clock(store, fixed_clock, NULL);
    meshcore_tiles_set_basemap(store, &geo);
    meshcore_tile_info_t info;
    meshcore_tiles_begin_frame(store);
    meshcore_tiles_get(store, 12, 2074, 1409, &info);
    while (meshcore_tiles_work(store)) {
    }
    meshcore_tiles_poll(store);
    meshcore_tiles_begin_frame(store);
    const uint16_t *px = meshcore_tiles_get(store, 12, 2074, 1409, &info);
    CHECK(px != NULL && info.source == MESHCORE_TILE_SOURCE_CACHE);
    meshcore_tiles_destroy(store);

    /* Corrupt answer: refused, nothing cached. */
    server.script = S_GARBAGE;
    CHECK(meshcore_fetcher_request(f, &geo, 12, 2075, 1409) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    CHECK(has_event(ev, n, MESHCORE_FETCH_EVENT_NO_TILE));
    snprintf(path, sizeof(path), "%s/12/2075/1409.png", geo.cache);
    CHECK(!meshcore_storage_is_file(path));

    /* 503 then TLS: pauses 1 s then 2 s; requests wait for the pause. */
    server.script = S_STATUS;
    server.status = 503;
    CHECK(meshcore_fetcher_request(f, &geo, 12, 2076, 1409) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    const meshcore_fetch_event_t *pause = find_event(ev, n, MESHCORE_FETCH_EVENT_PAUSE);
    CHECK(pause && pause->seconds == 1 && strcmp(pause->detail, "HTTP 503") == 0);
    CHECK(meshcore_fetcher_paused(f, MESHCORE_PROVIDER_GEOAPIFY) == 1);
    CHECK(!meshcore_fetcher_request(f, &geo, 12, 2077, 1409)); /* paused */
    fake_ms += 1000;
    server.script = S_TLS;
    CHECK(meshcore_fetcher_request(f, &geo, 12, 2077, 1409) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    pause = find_event(ev, n, MESHCORE_FETCH_EVENT_PAUSE);
    CHECK(pause && pause->seconds == 2 && strcmp(pause->detail, "TLS : certificat ou chiffrement refusé") == 0);
    fake_ms += 2000;
    /* Back online resets the pause at once. */
    meshcore_fetcher_set_online(f, false);
    meshcore_fetcher_set_online(f, true);
    CHECK(meshcore_fetcher_paused(f, MESHCORE_PROVIDER_GEOAPIFY) == 0);

    /* 429 with Retry-After: quota, paused at least that long. */
    server.script = S_STATUS;
    server.status = 429;
    server.retry_after = 120;
    CHECK(meshcore_fetcher_request(f, &geo, 12, 2078, 1409) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    key = find_event(ev, n, MESHCORE_FETCH_EVENT_KEY);
    CHECK(key && key->answer == MESHCORE_KEY_ANSWER_QUOTA);
    CHECK(meshcore_fetcher_paused(f, MESHCORE_PROVIDER_GEOAPIFY) == 120);
    fake_ms += 121000;
    server.retry_after = 0;

    /* 401: refused, the provider stops until the key changes. */
    server.status = 401;
    CHECK(meshcore_fetcher_request(f, &geo, 12, 2079, 1409));
    CHECK(meshcore_fetcher_request(f, &geo, 12, 2080, 1409));
    CHECK(meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    key = find_event(ev, n, MESHCORE_FETCH_EVENT_KEY);
    CHECK(key && key->answer == MESHCORE_KEY_ANSWER_REFUSED && strcmp(key->detail, "HTTP 401") == 0);
    CHECK(!meshcore_fetcher_work(f));                            /* the second was dropped */
    CHECK(!meshcore_fetcher_request(f, &geo, 12, 2081, 1409)); /* blocked */
    meshcore_fetcher_set_key(f, MESHCORE_KEY_GEOAPIFY, "a-brand-new-key-0000");
    CHECK(meshcore_fetcher_request(f, &geo, 12, 2081, 1409));
    server.status = 403; /* restricted */
    CHECK(meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    key = find_event(ev, n, MESHCORE_FETCH_EVENT_KEY);
    CHECK(key && key->answer == MESHCORE_KEY_ANSWER_RESTRICTED);

    /* Check of a key: a real request, its own event. */
    meshcore_fetcher_set_key(f, MESHCORE_KEY_GEOAPIFY, GEO_KEY);
    server.script = S_TILE;
    CHECK(meshcore_fetcher_check(f, &geo) && !meshcore_fetcher_check(f, &geo)); /* one at a time */
    CHECK(meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    key = find_event(ev, n, MESHCORE_FETCH_EVENT_KEY);
    CHECK(key && key->from_check && key->answer == MESHCORE_KEY_ANSWER_ACCEPTED);
    server.script = S_STATUS;
    server.status = 500;
    CHECK(meshcore_fetcher_check(f, &geo) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    key = find_event(ev, n, MESHCORE_FETCH_EVENT_KEY);
    CHECK(key && key->from_check && key->answer == MESHCORE_KEY_ANSWER_UNAVAILABLE);
    fake_ms += 61000;

    /* CARTO: a key treated as none (watermark both ways) is refused; a real
     * key differs from the keyless tile and is accepted; the watermark is
     * never cached afterwards. */
    meshcore_fetcher_set_key(f, MESHCORE_KEY_CARTO, CARTO_KEY);
    server = (server_t){.script = S_WATERMARK, .max_age = -1};
    CHECK(meshcore_fetcher_check(f, &carto) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    key = find_event(ev, n, MESHCORE_FETCH_EVENT_KEY);
    CHECK(key && key->answer == MESHCORE_KEY_ANSWER_REFUSED && strcmp(key->detail, "Clé traitée comme absente par CARTO") == 0);
    CHECK(server.keyless_calls == 1);
    meshcore_fetcher_set_key(f, MESHCORE_KEY_CARTO, "carto-key-the-good-one-0000");
    server = (server_t){.script = S_TILE, .keyless_watermark = true, .max_age = -1};
    CHECK(meshcore_fetcher_check(f, &carto) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    key = find_event(ev, n, MESHCORE_FETCH_EVENT_KEY);
    CHECK(key && key->answer == MESHCORE_KEY_ANSWER_ACCEPTED);
    server.script = S_WATERMARK; /* the key stops working later */
    CHECK(meshcore_fetcher_request(f, &carto, 5, 16, 11) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    key = find_event(ev, n, MESHCORE_FETCH_EVENT_KEY);
    CHECK(key && key->answer == MESHCORE_KEY_ANSWER_REFUSED);
    snprintf(path, sizeof(path), "%s/5/16/11.png", carto.cache);
    CHECK(!meshcore_storage_is_file(path));
    meshcore_fetcher_set_key(f, MESHCORE_KEY_CARTO, "carto-key-the-good-one-0001");

    /* CARTO max-age shorter than 30 days: the tile expires then. */
    server = (server_t){.script = S_TILE, .max_age = 86400};
    CHECK(meshcore_fetcher_request(f, &carto, 5, 16, 12) && meshcore_fetcher_work(f));
    snprintf(path, sizeof(path), "%s/5/16/12.png", carto.cache);
    CHECK(stat(path, &st) == 0 && st.st_mtime == (time_t)(NOW - 29LL * 86400));
    /* no-store, without RAM: kept nowhere, so nothing to show. */
    server.no_store = true;
    CHECK(meshcore_fetcher_request(f, &carto, 5, 16, 13) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    const meshcore_fetch_event_t *no = find_event(ev, n, MESHCORE_FETCH_EVENT_NO_TILE);
    CHECK(no && strcmp(no->detail, "Ni mémoire ni microSD pour la tuile") == 0);
    snprintf(path, sizeof(path), "%s/5/16/13.png", carto.cache);
    CHECK(!meshcore_storage_is_file(path));
    /* With RAM (the map always has it): no-store is shown, from RAM only. */
    static meshcore_tile_memory_t memory;
    CHECK(meshcore_tile_memory_init(&memory, 0));
    meshcore_fetcher_set_memory(f, &memory);
    CHECK(meshcore_fetcher_request(f, &carto, 5, 16, 13) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    CHECK(find_event(ev, n, MESHCORE_FETCH_EVENT_TILE) && !find_event(ev, n, MESHCORE_FETCH_EVENT_NO_TILE));
    CHECK(meshcore_tile_memory_has(&memory, carto.id, 5, 16, 13) && !meshcore_storage_is_file(path));
    server.no_store = false;
    /* Full card: still shown, from RAM. */
    meshcore_storage_set_free_hook(fake_free);
    free_space = 1000;
    CHECK(meshcore_fetcher_request(f, &carto, 5, 16, 14) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    CHECK(find_event(ev, n, MESHCORE_FETCH_EVENT_TILE) && meshcore_tile_memory_has(&memory, carto.id, 5, 16, 14));
    snprintf(path, sizeof(path), "%s/5/16/14.png", carto.cache);
    CHECK(!meshcore_storage_is_file(path));
    meshcore_storage_set_free_hook(NULL);
    /* No card at all (no cache folder): asked, downloaded, shown from RAM.
     * This was the panne: without a microSD nothing was ever asked. */
    meshcore_basemap_t nocard = carto;
    nocard.cache[0] = '\0';
    CHECK(meshcore_fetcher_request(f, &nocard, 5, 17, 11) && meshcore_fetcher_work(f));
    n = drain(f, ev, 64);
    const meshcore_fetch_event_t *arrived = find_event(ev, n, MESHCORE_FETCH_EVENT_TILE);
    CHECK(arrived && arrived->z == 5 && arrived->x == 17 && arrived->y == 11);
    CHECK(meshcore_tile_memory_has(&memory, carto.id, 5, 17, 11));
    meshcore_fetcher_set_memory(f, NULL);
    meshcore_tile_memory_deinit(&memory);

    /* Off screen: queued requests dropped when the view moves. */
    meshcore_fetch_stats_t before, after;
    meshcore_fetcher_stats(f, &before);
    for (uint32_t i = 0; i < 6; ++i)
        CHECK(meshcore_fetcher_request(f, &geo, 14, 8000 + i, 5000));
    uint64_t keep = meshcore_fetch_pack(14, 8001, 5000);
    meshcore_fetcher_want(f, "geoapify/dark-matter", &keep, 1);
    meshcore_fetcher_stats(f, &after);
    CHECK(after.cancelled - before.cancelled == 5);
    unsigned int calls = server.calls;
    CHECK(meshcore_fetcher_work(f) && !meshcore_fetcher_work(f) && server.calls == calls + 1);
    meshcore_fetcher_want(f, "carto/dark_all", NULL, 0); /* another basemap: nothing of Geoapify wanted */
    CHECK(meshcore_fetcher_request(f, &geo, 14, 8100, 5000));
    meshcore_fetcher_want(f, "carto/dark_all", NULL, 0);
    CHECK(!meshcore_fetcher_work(f));
    meshcore_fetcher_want(f, "geoapify/dark-matter", NULL, 0);
    drain(f, ev, 64);

    /* Daily quota of 2 tiles (margin 90 %): the third is not sent. */
    meshcore_quota_t quota;
    char qpath[300];
    snprintf(qpath, sizeof(qpath), "%s/core5/cache/geoapify/quota.txt", card);
    meshcore_quota_init(&quota, qpath, 2.0 / 0.9 * 0.25 + 1e-6, 0.25);
    meshcore_fetcher_set_quota(f, &quota);
    uint64_t three[3] = {meshcore_fetch_pack(15, 1, 1), meshcore_fetch_pack(15, 2, 1), meshcore_fetch_pack(15, 3, 1)};
    meshcore_fetcher_want(f, "geoapify/dark-matter", three, 3);
    calls = server.calls;
    for (uint32_t i = 1; i <= 3; ++i) {
        CHECK(meshcore_fetcher_request(f, &geo, 15, i, 1));
        meshcore_fetcher_work(f);
    }
    n = drain(f, ev, 64);
    CHECK(server.calls == calls + 2 && has_event(ev, n, MESHCORE_FETCH_EVENT_QUOTA_LOCAL));
    meshcore_fetcher_set_quota(f, NULL);
    meshcore_fetcher_destroy(f);

    /* Worker threads: a slow request on screen is cancelled when the view
     * leaves it; a tile gets through; destroy joins everything. */
    f = meshcore_fetcher_create(&t, true);
    CHECK(f != NULL);
    meshcore_fetcher_set_clock(f, fixed_clock, NULL);
    meshcore_fetcher_set_time(f, idle_time, NULL);
    meshcore_fetcher_set_key(f, MESHCORE_KEY_GEOAPIFY, GEO_KEY);
    meshcore_fetcher_set_online(f, true);
    server = (server_t){.script = S_SLOW, .max_age = -1};
    CHECK(meshcore_fetcher_request(f, &geo, 16, 1, 1));
    for (int i = 0; i < 200 && __atomic_load_n(&server.calls, __ATOMIC_SEQ_CST) == 0; ++i) {
        struct timespec ms = {0, 1000000};
        nanosleep(&ms, NULL);
    }
    meshcore_fetcher_want(f, "geoapify/dark-matter", NULL, 0);
    for (int i = 0; i < 2000 && meshcore_fetcher_busy(f); ++i) {
        struct timespec ms = {0, 1000000};
        nanosleep(&ms, NULL);
    }
    CHECK(!meshcore_fetcher_busy(f));
    meshcore_fetcher_stats(f, &after);
    CHECK(after.cancelled >= 1);
    server.script = S_TILE;
    uint64_t one = meshcore_fetch_pack(16, 2, 1);
    meshcore_fetcher_want(f, "geoapify/dark-matter", &one, 1);
    CHECK(meshcore_fetcher_request(f, &geo, 16, 2, 1));
    bool got = false;
    for (int i = 0; i < 3000 && !got; ++i) {
        n = drain(f, ev, 64);
        got = has_event(ev, n, MESHCORE_FETCH_EVENT_TILE);
        struct timespec ms = {0, 1000000};
        nanosleep(&ms, NULL);
    }
    CHECK(got);
    /* Quiet for 20 s: each worker that worked closes its connection
     * (0.9.2), once. */
    unsigned int before_idle = __atomic_load_n(&released, __ATOMIC_SEQ_CST);
    __atomic_store_n(&idle_ms, __atomic_load_n(&idle_ms, __ATOMIC_SEQ_CST) + MESHCORE_FETCH_IDLE_CLOSE_MS + 1,
                     __ATOMIC_SEQ_CST);
    for (int i = 0; i < 3000 && __atomic_load_n(&released, __ATOMIC_SEQ_CST) == before_idle; ++i) {
        struct timespec ms = {0, 1000000};
        nanosleep(&ms, NULL);
    }
    {
        struct timespec settle = {1, 200000000}; /* every worker woke at least twice */
        nanosleep(&settle, NULL);
    }
    meshcore_fetcher_stats(f, &after);
    unsigned int closed = __atomic_load_n(&released, __ATOMIC_SEQ_CST) - before_idle;
    CHECK(closed >= 1 && closed <= MESHCORE_FETCH_WORKERS && after.idle_closed == closed);
    server.script = S_SLOW; /* destroyed while a request runs */
    uint64_t two = meshcore_fetch_pack(16, 3, 1);
    meshcore_fetcher_want(f, "geoapify/dark-matter", &two, 1);
    CHECK(meshcore_fetcher_request(f, &geo, 16, 3, 1));
    unsigned int released_before = __atomic_load_n(&released, __ATOMIC_SEQ_CST);
    meshcore_fetcher_destroy(f);
    /* Each worker closed its kept connection as it ended (0.7.1). */
    CHECK(__atomic_load_n(&released, __ATOMIC_SEQ_CST) == released_before + MESHCORE_FETCH_WORKERS);
}

/* Area downloads inside the downloader: screen tiles first, permanent
 * Geoapify zone, pause / resume / cancel, network loss, reboot, CARTO
 * refused, refused key. */
static void test_jobs(void)
{
    meshcore_basemap_list_t list;
    meshcore_basemap_scan(card, &list);
    meshcore_basemap_t geo = *meshcore_basemap_find(&list, "geoapify/dark-matter");
    meshcore_basemap_t carto = *meshcore_basemap_find(&list, "carto/dark_all");
    meshcore_http_transport_t t = {"test", false, fake_get, &server, NULL};
    meshcore_fetcher_t *f = meshcore_fetcher_create(&t, false);
    CHECK(f != NULL);
    fake_ms = 0;
    meshcore_fetcher_set_time(f, fake_time, NULL);
    meshcore_fetcher_set_clock(f, fixed_clock, NULL);
    meshcore_fetcher_set_key(f, MESHCORE_KEY_GEOAPIFY, GEO_KEY);
    meshcore_fetcher_set_key(f, MESHCORE_KEY_CARTO, CARTO_KEY);
    meshcore_fetcher_set_online(f, true);
    server = (server_t){.script = S_TILE, .max_age = -1};
    char state[300];
    snprintf(state, sizeof(state), "%s/core5/maps/.download", card);
    meshcore_tile_area_t area = {45.0, 3.0, 2.0, 12, 13};
    uint64_t total = meshcore_tile_area_count(&area);
    CHECK(!meshcore_fetcher_job_start(f, &carto, &area, true, state)); /* CARTO forbids it */
    CHECK(meshcore_fetcher_job_start(f, &geo, &area, true, state));
    CHECK(!meshcore_fetcher_job_start(f, &geo, &area, true, state)); /* one at a time */
    meshcore_fetch_job_t js;
    meshcore_fetcher_job_status(f, &js);
    CHECK(js.active && js.state == MESHCORE_JOB_RUNNING && js.total == total && js.permanent);
    /* A tile of the screen goes first. */
    CHECK(meshcore_fetcher_request(f, &geo, 10, 500, 300));
    CHECK(meshcore_fetcher_work(f));
    meshcore_fetcher_job_status(f, &js);
    CHECK(js.fetched == 0);
    char path[320];
    snprintf(path, sizeof(path), "%s/10/500/300.png", geo.cache);
    CHECK(meshcore_storage_is_file(path));
    /* Two steps, a pause (saved), a "reboot", a resume. */
    CHECK(meshcore_fetcher_work(f) && meshcore_fetcher_work(f));
    meshcore_fetcher_job_pause(f);
    meshcore_fetcher_job_status(f, &js);
    CHECK(js.state == MESHCORE_JOB_PAUSED && js.reason == MESHCORE_JOB_REASON_USER && js.fetched == 2);
    CHECK(!meshcore_fetcher_work(f)); /* paused: nothing runs */
    meshcore_fetcher_destroy(f);
    f = meshcore_fetcher_create(&t, false);
    meshcore_fetcher_set_time(f, fake_time, NULL);
    meshcore_fetcher_set_clock(f, fixed_clock, NULL);
    meshcore_fetcher_set_key(f, MESHCORE_KEY_GEOAPIFY, GEO_KEY);
    meshcore_fetcher_set_online(f, true);
    CHECK(meshcore_fetcher_job_resume(f, &geo, state));
    meshcore_fetcher_job_status(f, &js);
    CHECK(js.active && js.state == MESHCORE_JOB_PAUSED && js.fetched == 2);
    CHECK(meshcore_fetcher_job_continue(f));
    /* Network loss mid-way: paused a moment, then goes on by itself. */
    server.script = S_TLS;
    CHECK(meshcore_fetcher_work(f));
    meshcore_fetcher_job_status(f, &js);
    CHECK(js.state == MESHCORE_JOB_RUNNING && meshcore_fetcher_paused(f, MESHCORE_PROVIDER_GEOAPIFY) >= 1);
    CHECK(!meshcore_fetcher_work(f));
    fake_ms += 2000;
    server.script = S_TILE;
    while (meshcore_fetcher_work(f)) {
    }
    meshcore_fetcher_job_status(f, &js);
    CHECK(js.state == MESHCORE_JOB_DONE && js.fetched + js.skipped == total);
    CHECK(!meshcore_storage_is_file(state));
    snprintf(path, sizeof(path), "%s/layer.json", geo.permanent);
    CHECK(meshcore_storage_is_file(path));
    meshcore_fetcher_job_status(f, &js);
    CHECK(!js.active); /* finished jobs go away */
    /* Cancel keeps the tiles already there. */
    meshcore_tile_area_t other = {-20.0, 57.5, 2.0, 12, 12};
    CHECK(meshcore_fetcher_job_start(f, &geo, &other, false, state)); /* prefetch into the cache */
    CHECK(meshcore_fetcher_work(f));
    meshcore_fetcher_job_cancel(f);
    meshcore_fetcher_job_status(f, &js);
    CHECK(!js.active && !meshcore_storage_is_file(state));
    /* Refused key: the job fails and the provider stops. */
    meshcore_tile_area_t third = {60.0, 10.0, 2.0, 12, 12};
    CHECK(meshcore_fetcher_job_start(f, &geo, &third, true, state));
    server.script = S_STATUS;
    server.status = 401;
    CHECK(meshcore_fetcher_work(f));
    meshcore_fetcher_job_status(f, &js);
    CHECK(js.state == MESHCORE_JOB_FAILED && js.reason == MESHCORE_JOB_REASON_BAD_KEY);
    CHECK(!meshcore_fetcher_request(f, &geo, 9, 1, 1));
    meshcore_fetcher_job_cancel(f);
    meshcore_fetcher_destroy(f);
}

int main(void)
{
    snprintf(card, sizeof(card), "/tmp/meshcore-fetch-XXXXXX");
    CHECK(mkdtemp(card) != NULL);
    tile_size = solid_png(tile_png, 30, 30, 40);
    watermark_size = solid_png(watermark_png, 200, 200, 200);
    test_http();
    test_fetcher();
    test_jobs();
    CHECK(meshcore_storage_remove_tree(card));
    puts("Fetch: URLs, key masking, HTTP parsing, verdicts, backoff, downloader, CARTO watermark, quota, threads passed");
    return EXIT_SUCCESS;
}
