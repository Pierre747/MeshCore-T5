#define _POSIX_C_SOURCE 200809L
#include "meshcore_tile_fetch.h"
#include "meshcore_trace.h"
#include "meshcore_png.h"
#include "meshcore_tile_cache.h"
#include "meshcore_tiles.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

#ifndef MESHCORE_TILES_ALLOC
#define MESHCORE_TILES_ALLOC(size) malloc(size)
#define MESHCORE_TILES_FREE(pointer) free(pointer)
#endif

#define EVENTS 64
#define WANTED 64
#define PNG_WORK MESHCORE_PNG_WORK_SIZE(MESHCORE_TILE_SIDE, MESHCORE_TILE_SIDE)
#define PURGE_EVERY 200U
#define CHECK_Z 2U /* key check: tile 2/2/1, western Europe, tiny */
#define CHECK_X 2U
#define CHECK_Y 1U

typedef enum { JOB_FREE = 0, JOB_QUEUED, JOB_RUNNING } job_state_t;

typedef struct {
    job_state_t state;
    bool check, cancel;
    meshcore_basemap_t base;
    unsigned int z;
    uint32_t x, y;
    uint32_t order;
} job_t;

typedef struct {
    char key[MESHCORE_KEY_MAX + 1];
    uint32_t epoch, accepted_epoch;
    bool blocked;          /* key refused or restricted: wait for a new key */
    uint64_t paused_until; /* monotonic ms */
    unsigned int failures;
    bool watermark;        /* CARTO's "API KEY REQUIRED" tile is known */
    uint32_t watermark_crc;
    size_t watermark_size;
} provider_t;

typedef struct {
    uint8_t *body, *work;
    uint16_t *pixels;
} buffers_t;

typedef struct {
    struct meshcore_fetcher *f;
    unsigned int index;
} worker_arg_t;

struct meshcore_fetcher {
    pthread_mutex_t lock;
    worker_arg_t args[MESHCORE_FETCH_WORKERS];
    pthread_cond_t wake;
    pthread_t threads[MESHCORE_FETCH_WORKERS];
    unsigned int thread_count;
    bool running;
    meshcore_http_transport_t transport;
    job_t jobs[MESHCORE_FETCH_QUEUE];
    uint32_t order;
    provider_t providers[MESHCORE_KEY_COUNT];
    bool online;
    meshcore_clock_reading_t (*clock)(void *);
    void *clock_user;
    meshcore_fetch_time_t time;
    void *time_user;
    meshcore_quota_t *quota;
    meshcore_tile_memory_t *memory;
    uint64_t budget;
    unsigned int stored_since_purge;
    meshcore_fetch_event_t events[EVENTS];
    size_t event_head, event_count;
    char wanted_id[48];
    uint64_t wanted[WANTED];
    size_t wanted_count;
    bool has_wanted;
    meshcore_fetch_stats_t stats;
    buffers_t buffers[MESHCORE_FETCH_WORKERS];
    /* Area download: one at a time, a step in a free worker. */
    meshcore_tile_job_t job;
    bool job_active, job_busy, job_stop; /* job_stop: pause or cancel asked */
    meshcore_fetch_job_t job_view;       /* counters as of the last finished step */
    uint32_t job_epoch;
};

uint64_t meshcore_fetch_pack(unsigned int z, uint32_t x, uint32_t y)
{
    return ((uint64_t)z << 40) | ((uint64_t)x << 20) | (uint64_t)y;
}

static int provider_index(meshcore_provider_t p)
{
    return p == MESHCORE_PROVIDER_CARTO ? MESHCORE_KEY_CARTO : p == MESHCORE_PROVIDER_GEOAPIFY ? MESHCORE_KEY_GEOAPIFY : -1;
}

static uint64_t monotonic(void *user)
{
    (void)user;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000U + (uint64_t)t.tv_nsec / 1000000U;
}

static meshcore_clock_reading_t system_clock(void *user)
{
    (void)user;
    meshcore_clock_reading_t r = {(int64_t)time(NULL), true};
    return r;
}

/* Under lock. */
static void push(meshcore_fetcher_t *f, const meshcore_fetch_event_t *e)
{
    if (f->event_count == EVENTS) { /* oldest dropped: the screen catches up anyway */
        f->event_head = (f->event_head + 1U) % EVENTS;
        --f->event_count;
    }
    f->events[(f->event_head + f->event_count) % EVENTS] = *e;
    ++f->event_count;
}

static void event(meshcore_fetcher_t *f, meshcore_fetch_event_type_t type, const job_t *job, const char *detail)
{
    meshcore_fetch_event_t e;
    memset(&e, 0, sizeof(e));
    e.type = type;
    if (job != NULL) {
        snprintf(e.basemap, sizeof(e.basemap), "%s", job->base.id);
        e.z = job->z;
        e.x = job->x;
        e.y = job->y;
        int p = provider_index(job->base.provider);
        e.key = p >= 0 ? (meshcore_key_id_t)p : MESHCORE_KEY_CARTO;
        e.from_check = job->check;
    }
    if (detail != NULL)
        snprintf(e.detail, sizeof(e.detail), "%s", detail);
    push(f, &e);
}

/* ---- Creation ------------------------------------------------------------------------ */

static void *worker(void *arg);


meshcore_fetcher_t *meshcore_fetcher_create(const meshcore_http_transport_t *transport, bool threaded)
{
    if (transport == NULL || transport->get == NULL)
        return NULL;
    meshcore_fetcher_t *f = calloc(1, sizeof(*f));
    if (f == NULL)
        return NULL;
    f->transport = *transport;
    f->time = monotonic;
    f->clock = system_clock;
    f->budget = (uint64_t)MESHCORE_CACHE_DEFAULT_MIB << 20;
    bool ok = true;
    for (unsigned int i = 0; i < MESHCORE_FETCH_WORKERS && ok; ++i) {
        f->buffers[i].body = MESHCORE_TILES_ALLOC(MESHCORE_TILE_FILE_MAX);
        f->buffers[i].work = MESHCORE_TILES_ALLOC(PNG_WORK);
        f->buffers[i].pixels = MESHCORE_TILES_ALLOC(MESHCORE_TILE_BYTES);
        ok = f->buffers[i].body && f->buffers[i].work && f->buffers[i].pixels;
    }
    ok = ok && pthread_mutex_init(&f->lock, NULL) == 0;
    if (ok && pthread_cond_init(&f->wake, NULL) != 0) {
        pthread_mutex_destroy(&f->lock);
        ok = false;
    }
    if (!ok) {
        for (unsigned int i = 0; i < MESHCORE_FETCH_WORKERS; ++i) {
            MESHCORE_TILES_FREE(f->buffers[i].body);
            MESHCORE_TILES_FREE(f->buffers[i].work);
            MESHCORE_TILES_FREE(f->buffers[i].pixels);
        }
        free(f);
        return NULL;
    }
    f->running = true;
    if (threaded) {
        for (unsigned int i = 0; i < MESHCORE_FETCH_WORKERS; ++i) {
            f->args[i].f = f;
            f->args[i].index = i;
            if (pthread_create(&f->threads[i], NULL, worker, &f->args[i]) != 0)
                break;
            ++f->thread_count;
        }
    }
    return f;
}

void meshcore_fetcher_destroy(meshcore_fetcher_t *f)
{
    if (f == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    f->running = false;
    for (unsigned int i = 0; i < MESHCORE_FETCH_QUEUE; ++i)
        f->jobs[i].cancel = true; /* running requests stop at their next poll */
    pthread_cond_broadcast(&f->wake);
    pthread_mutex_unlock(&f->lock);
    for (unsigned int i = 0; i < f->thread_count; ++i)
        pthread_join(f->threads[i], NULL);
    pthread_cond_destroy(&f->wake);
    pthread_mutex_destroy(&f->lock);
    for (unsigned int i = 0; i < MESHCORE_FETCH_WORKERS; ++i) {
        MESHCORE_TILES_FREE(f->buffers[i].body);
        MESHCORE_TILES_FREE(f->buffers[i].work);
        MESHCORE_TILES_FREE(f->buffers[i].pixels);
    }
    meshcore_tile_job_free(&f->job);
    meshcore_keys_wipe(f->providers, sizeof(f->providers));
    free(f);
}

/* ---- Settings ---------------------------------------------------------------------- */

void meshcore_fetcher_set_online(meshcore_fetcher_t *f, bool online)
{
    if (f == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    f->online = online;
    if (online)
        for (int i = 0; i < MESHCORE_KEY_COUNT; ++i) /* back online: try again now */
            f->providers[i].paused_until = 0, f->providers[i].failures = 0;
    pthread_cond_broadcast(&f->wake);
    pthread_mutex_unlock(&f->lock);
}

/* Under lock: queued tile requests of a provider are dropped. */
static void drop_provider(meshcore_fetcher_t *f, int p)
{
    for (unsigned int i = 0; i < MESHCORE_FETCH_QUEUE; ++i)
        if (f->jobs[i].state == JOB_QUEUED && !f->jobs[i].check && provider_index(f->jobs[i].base.provider) == p) {
            f->jobs[i].state = JOB_FREE;
            ++f->stats.dropped;
        }
}

void meshcore_fetcher_set_key(meshcore_fetcher_t *f, meshcore_key_id_t id, const char *key)
{
    if (f == NULL || (unsigned int)id >= MESHCORE_KEY_COUNT)
        return;
    pthread_mutex_lock(&f->lock);
    provider_t *p = &f->providers[id];
    bool same = key != NULL && strcmp(p->key, key) == 0;
    if (!same) {
        meshcore_keys_wipe(p->key, sizeof(p->key));
        if (key != NULL && strlen(key) <= MESHCORE_KEY_MAX)
            memcpy(p->key, key, strlen(key) + 1U);
        ++p->epoch;
        p->blocked = false;
        p->failures = 0;
        p->paused_until = 0;
        drop_provider(f, (int)id);
    }
    pthread_mutex_unlock(&f->lock);
}

void meshcore_fetcher_set_clock(meshcore_fetcher_t *f, meshcore_clock_reading_t (*clock)(void *), void *user)
{
    if (f == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    f->clock = clock != NULL ? clock : system_clock;
    f->clock_user = user;
    pthread_mutex_unlock(&f->lock);
}

void meshcore_fetcher_set_time(meshcore_fetcher_t *f, meshcore_fetch_time_t time_cb, void *user)
{
    if (f == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    f->time = time_cb != NULL ? time_cb : monotonic;
    f->time_user = user;
    pthread_mutex_unlock(&f->lock);
}

void meshcore_fetcher_set_quota(meshcore_fetcher_t *f, meshcore_quota_t *quota)
{
    if (f == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    f->quota = quota;
    pthread_mutex_unlock(&f->lock);
}

void meshcore_fetcher_set_memory(meshcore_fetcher_t *f, meshcore_tile_memory_t *memory)
{
    if (f == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    f->memory = memory;
    pthread_mutex_unlock(&f->lock);
}

static const char *provider_name(meshcore_provider_t p)
{
    return p == MESHCORE_PROVIDER_CARTO ? "CARTO" : p == MESHCORE_PROVIDER_GEOAPIFY ? "Geoapify" : "?";
}

void meshcore_fetcher_set_cache_budget(meshcore_fetcher_t *f, uint64_t max_bytes)
{
    if (f == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    f->budget = max_bytes;
    pthread_mutex_unlock(&f->lock);
}

/* ---- Requests ----------------------------------------------------------------------- */

static bool wanted_locked(const meshcore_fetcher_t *f, const job_t *j)
{
    if (!f->has_wanted)
        return true;
    if (strcmp(f->wanted_id, j->base.id) != 0)
        return false;
    uint64_t key = meshcore_fetch_pack(j->z, j->x, j->y);
    for (size_t i = 0; i < f->wanted_count; ++i)
        if (f->wanted[i] == key)
            return true;
    return false;
}

static job_t *free_job_locked(meshcore_fetcher_t *f)
{
    for (unsigned int i = 0; i < MESHCORE_FETCH_QUEUE; ++i)
        if (f->jobs[i].state == JOB_FREE)
            return &f->jobs[i];
    return NULL;
}

bool meshcore_fetcher_request(meshcore_fetcher_t *f, const meshcore_basemap_t *b, unsigned int z, uint32_t x,
                              uint32_t y)
{
    /* No card is no reason not to download: tiles go to RAM (memory) and,
     * when there is a card, to its cache too. */
    int p = b != NULL ? provider_index(b->provider) : -1;
    if (f == NULL || p < 0 || !b->online || z > MESHCORE_BASEMAP_MAX_ZOOM)
        return false;
    pthread_mutex_lock(&f->lock);
    provider_t *pr = &f->providers[p];
    bool ok = f->online && pr->key[0] != '\0' && !pr->blocked && f->time(f->time_user) >= pr->paused_until;
    if (!ok && meshcore_trace_enabled())
        meshcore_trace("réseau", "%s %u/%lu/%lu non demandée : %s", b->id, z, (unsigned long)x, (unsigned long)y,
                       !f->online             ? "pas d’accès Internet"
                       : pr->key[0] == '\0'   ? "pas de clé"
                       : pr->blocked          ? "clé refusée, en attente d’une nouvelle clé"
                                              : "fournisseur en pause");
    for (unsigned int i = 0; ok && i < MESHCORE_FETCH_QUEUE; ++i) {
        const job_t *j = &f->jobs[i];
        if (j->state != JOB_FREE && !j->check && j->z == z && j->x == x && j->y == y && strcmp(j->base.id, b->id) == 0)
            ok = false; /* already asked */
    }
    job_t *j = ok ? free_job_locked(f) : NULL;
    if (j != NULL) {
        memset(j, 0, sizeof(*j));
        j->state = JOB_QUEUED;
        j->base = *b;
        j->z = z;
        j->x = x;
        j->y = y;
        j->order = ++f->order;
        pthread_cond_signal(&f->wake);
    } else if (ok) {
        ++f->stats.dropped; /* queue full: asked again later */
        meshcore_trace("réseau", "%s %u/%lu/%lu : file pleine, redemandée plus tard", b->id, z, (unsigned long)x,
                       (unsigned long)y);
    }
    pthread_mutex_unlock(&f->lock);
    return j != NULL;
}

void meshcore_fetcher_want(meshcore_fetcher_t *f, const char *id, const uint64_t *tiles, size_t count)
{
    if (f == NULL || id == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    snprintf(f->wanted_id, sizeof(f->wanted_id), "%s", id);
    f->wanted_count = count < WANTED ? count : WANTED;
    if (tiles != NULL)
        memcpy(f->wanted, tiles, f->wanted_count * sizeof(tiles[0]));
    f->has_wanted = true;
    for (unsigned int i = 0; i < MESHCORE_FETCH_QUEUE; ++i) {
        job_t *j = &f->jobs[i];
        if (j->check || j->state == JOB_FREE || wanted_locked(f, j))
            continue;
        if (j->state == JOB_QUEUED)
            j->state = JOB_FREE;
        else
            j->cancel = true; /* running: the transport stops at its next poll */
        ++f->stats.cancelled;
    }
    pthread_mutex_unlock(&f->lock);
}

bool meshcore_fetcher_check(meshcore_fetcher_t *f, const meshcore_basemap_t *b)
{
    int p = b != NULL ? provider_index(b->provider) : -1;
    if (f == NULL || p < 0)
        return false;
    pthread_mutex_lock(&f->lock);
    bool ok = f->online && f->providers[p].key[0] != '\0';
    for (unsigned int i = 0; ok && i < MESHCORE_FETCH_QUEUE; ++i)
        if (f->jobs[i].state != JOB_FREE && f->jobs[i].check && provider_index(f->jobs[i].base.provider) == p)
            ok = false; /* one check at a time */
    job_t *j = ok ? free_job_locked(f) : NULL;
    if (j != NULL) {
        memset(j, 0, sizeof(*j));
        j->state = JOB_QUEUED;
        j->check = true;
        j->base = *b;
        j->z = CHECK_Z;
        j->x = CHECK_X;
        j->y = CHECK_Y;
        j->order = 0; /* before tiles */
        pthread_cond_signal(&f->wake);
    }
    pthread_mutex_unlock(&f->lock);
    return j != NULL;
}

unsigned int meshcore_fetcher_paused(meshcore_fetcher_t *f, meshcore_provider_t provider)
{
    int p = provider_index(provider);
    if (f == NULL || p < 0)
        return 0;
    pthread_mutex_lock(&f->lock);
    uint64_t now = f->time(f->time_user), until = f->providers[p].paused_until;
    pthread_mutex_unlock(&f->lock);
    return until > now ? (unsigned int)((until - now + 999U) / 1000U) : 0;
}

bool meshcore_fetcher_poll(meshcore_fetcher_t *f, meshcore_fetch_event_t *e)
{
    if (f == NULL || e == NULL)
        return false;
    pthread_mutex_lock(&f->lock);
    bool any = f->event_count > 0;
    if (any) {
        *e = f->events[f->event_head];
        f->event_head = (f->event_head + 1U) % EVENTS;
        --f->event_count;
    }
    pthread_mutex_unlock(&f->lock);
    return any;
}

bool meshcore_fetcher_busy(meshcore_fetcher_t *f)
{
    bool busy = false;
    if (f == NULL)
        return false;
    pthread_mutex_lock(&f->lock);
    busy = f->job_busy;
    for (unsigned int i = 0; i < MESHCORE_FETCH_QUEUE && !busy; ++i)
        busy = f->jobs[i].state != JOB_FREE;
    pthread_mutex_unlock(&f->lock);
    return busy;
}

void meshcore_fetcher_stats(meshcore_fetcher_t *f, meshcore_fetch_stats_t *s)
{
    if (f == NULL || s == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    *s = f->stats;
    pthread_mutex_unlock(&f->lock);
}

/* ---- Work ------------------------------------------------------------------------------ */

typedef struct {
    meshcore_fetcher_t *f;
    unsigned int job;
} cancel_t;

static bool cancelled(void *user)
{
    cancel_t *c = user;
    pthread_mutex_lock(&c->f->lock);
    bool stop = c->f->jobs[c->job].cancel || !c->f->running;
    pthread_mutex_unlock(&c->f->lock);
    return stop;
}

static void get(meshcore_fetcher_t *f, buffers_t *buf, const job_t *job, const char *key, cancel_t *c,
                meshcore_http_response_t *r)
{
    meshcore_http_request_t rq;
    memset(r, 0, sizeof(*r));
    r->body = buf->body;
    r->capacity = MESHCORE_TILE_FILE_MAX;
    r->max_age = -1;
    if (!meshcore_http_tile_request(&job->base, key, job->z, job->x, job->y, &rq)) {
        r->outcome = MESHCORE_HTTP_ERR_PROTOCOL;
        return;
    }
    r->outcome = f->transport.get(f->transport.context, &rq, r, cancelled, c);
    meshcore_keys_wipe(&rq, sizeof(rq)); /* the path held the key */
}

/* Under lock: the provider stops until its key changes. */
static void block_locked(meshcore_fetcher_t *f, int p)
{
    f->providers[p].blocked = true;
    drop_provider(f, p);
}

static void pause_locked(meshcore_fetcher_t *f, int p, unsigned int seconds)
{
    f->providers[p].paused_until = f->time(f->time_user) + (uint64_t)seconds * 1000U;
}

static void key_event_locked(meshcore_fetcher_t *f, const job_t *job, meshcore_key_answer_t answer, const char *detail)
{
    meshcore_fetch_event_t e;
    memset(&e, 0, sizeof(e));
    e.type = MESHCORE_FETCH_EVENT_KEY;
    snprintf(e.basemap, sizeof(e.basemap), "%s", job->base.id);
    e.key = (meshcore_key_id_t)provider_index(job->base.provider);
    e.answer = answer;
    e.from_check = job->check;
    if (detail != NULL)
        snprintf(e.detail, sizeof(e.detail), "%s", detail);
    push(f, &e);
}

/* Applies a key-related verdict (refused, restricted, quota, retry) to the
 * provider; true when it was one. Under lock. */
static bool provider_verdict_locked(meshcore_fetcher_t *f, const job_t *job, int p, meshcore_http_verdict_t v,
                                    const meshcore_http_response_t *r, const char *detail)
{
    switch (v) {
    case MESHCORE_HTTP_KEY_REFUSED:
    case MESHCORE_HTTP_KEY_RESTRICTED:
        block_locked(f, p);
        ++f->stats.refused;
        key_event_locked(f, job, meshcore_http_key_answer(v), detail);
        return true;
    case MESHCORE_HTTP_QUOTA: {
        unsigned int s = meshcore_http_backoff(++f->providers[p].failures, r->retry_after);
        if (s < 60)
            s = 60;
        pause_locked(f, p, s);
        ++f->stats.quota;
        key_event_locked(f, job, MESHCORE_KEY_ANSWER_QUOTA, detail);
        meshcore_fetch_event_t e;
        memset(&e, 0, sizeof(e));
        e.type = MESHCORE_FETCH_EVENT_PAUSE;
        e.key = (meshcore_key_id_t)p;
        e.seconds = s;
        snprintf(e.detail, sizeof(e.detail), "%s", detail);
        push(f, &e);
        return true;
    }
    case MESHCORE_HTTP_RETRY_LATER: {
        unsigned int s = meshcore_http_backoff(++f->providers[p].failures, r->retry_after);
        pause_locked(f, p, s);
        ++f->stats.retries;
        meshcore_fetch_event_t e;
        memset(&e, 0, sizeof(e));
        e.type = MESHCORE_FETCH_EVENT_PAUSE;
        e.key = (meshcore_key_id_t)p;
        e.seconds = s;
        snprintf(e.detail, sizeof(e.detail), "%s", detail);
        push(f, &e);
        if (job->check)
            key_event_locked(f, job, MESHCORE_KEY_ANSWER_UNAVAILABLE, detail);
        return true;
    }
    default:
        return false;
    }
}

static void do_tile(meshcore_fetcher_t *f, buffers_t *buf, unsigned int index, const job_t *job, const char *key,
                    uint32_t epoch)
{
    int p = provider_index(job->base.provider);
    cancel_t c = {f, index};
    pthread_mutex_lock(&f->lock);
    bool budget_ok = job->base.provider != MESHCORE_PROVIDER_GEOAPIFY || f->quota == NULL ||
                     meshcore_quota_take(f->quota, f->clock(f->clock_user));
    if (!budget_ok) {
        pause_locked(f, p, 60); /* looked at again in a minute (next UTC day) */
        drop_provider(f, p);
        event(f, MESHCORE_FETCH_EVENT_QUOTA_LOCAL, job, "Quota du jour atteint");
    }
    unsigned int number = ++f->stats.requests;
    meshcore_tile_memory_t *memory = f->memory;
    pthread_mutex_unlock(&f->lock);
    if (!budget_ok)
        return;
    meshcore_trace("réseau", "→ requête n°%u : %s %s %u/%lu/%lu (HTTPS, clé jointe, jamais journalisée)", number,
                   provider_name(job->base.provider), job->base.style, job->z, (unsigned long)job->x,
                   (unsigned long)job->y);
    meshcore_http_response_t r;
    get(f, buf, job, key, &c, &r);
    meshcore_http_verdict_t v = meshcore_http_verdict(&r);
    char detail[64];
    meshcore_http_describe(&r, detail, sizeof(detail));
    if (meshcore_trace_enabled()) {
        char what[64];
        meshcore_trace_describe_image(r.body, r.size, what, sizeof(what));
        meshcore_trace("réseau", "← réponse n°%u : %s, type « %s », %zu o, %s", number, detail,
                       r.content_type[0] ? r.content_type : "?", r.size, r.size > 0 ? what : "pas de contenu");
    }
    if (r.outcome == MESHCORE_HTTP_ERR_CANCELLED) {
        pthread_mutex_lock(&f->lock);
        ++f->stats.cancelled;
        pthread_mutex_unlock(&f->lock);
        return;
    }
    if (v == MESHCORE_HTTP_TILE) {
        bool good = meshcore_tiles_decode_any(r.body, r.size, buf->pixels, buf->work, PNG_WORK, NULL);
        pthread_mutex_lock(&f->lock);
        provider_t *pr = &f->providers[p];
        bool watermark = pr->watermark && r.size == pr->watermark_size &&
                         meshcore_png_crc32(0, r.body, r.size) == pr->watermark_crc;
        meshcore_clock_reading_t now = f->clock(f->clock_user);
        uint64_t budget = f->budget;
        pthread_mutex_unlock(&f->lock);
        if (watermark) { /* CARTO treats the key as none: refused */
            meshcore_trace("réseau", "n°%u : tuile « API KEY REQUIRED » de CARTO, la clé n’est pas prise en compte", number);
            pthread_mutex_lock(&f->lock);
            ++f->stats.watermarks;
            if (pr->epoch == epoch)
                provider_verdict_locked(f, job, p, MESHCORE_HTTP_KEY_REFUSED, &r, "Clé traitée comme absente par CARTO");
            pthread_mutex_unlock(&f->lock);
            return;
        }
        if (!good) {
            meshcore_trace("tuiles", "n°%u : décodage impossible, tuile refusée", number);
            pthread_mutex_lock(&f->lock);
            ++f->stats.rejected;
            event(f, MESHCORE_FETCH_EVENT_NO_TILE, job, "Tuile illisible");
            pthread_mutex_unlock(&f->lock);
            return;
        }
        /* Cache life: CARTO obeys a shorter max-age (file time moved back so
         * that it expires then); Geoapify's open tile policy allows keeping. */
        meshcore_trace("tuiles", "n°%u : décodée 256×256", number);
        /* RAM first: what makes it appear, card or no card (a no-store
         * answer is only kept there, for the screen). */
        bool in_memory = meshcore_tile_memory_put(memory, job->base.id, job->z, job->x, job->y, r.body, r.size);
        meshcore_trace("cache", "n°%u : %s", number, in_memory ? "gardée en mémoire" : "pas de place en mémoire");
        meshcore_cache_store_t stored = MESHCORE_CACHE_NO_FOLDER;
        if (!r.no_store && job->base.cache[0] != '\0') {
            meshcore_clock_reading_t written = now;
            int64_t limit = (int64_t)job->base.cache_days * 86400;
            if (job->base.cache_strict && r.max_age >= 0 && r.max_age < limit)
                written.now -= limit - r.max_age;
            stored = meshcore_tile_cache_store(&job->base, job->z, job->x, job->y, r.body, r.size, written);
        }
        const char *why = r.no_store                              ? "cache interdit (no-store)"
                          : job->base.cache[0] == '\0'               ? "pas de microSD"
                          : stored == MESHCORE_CACHE_STORED          ? NULL
                          : stored == MESHCORE_CACHE_FULL            ? "microSD pleine"
                          : stored == MESHCORE_CACHE_NO_CLOCK        ? "horloge non fiable"
                                                                     : "écriture impossible";
        if (why == NULL)
            meshcore_trace("cache", "n°%u : écrite sur la microSD", number);
        else
            meshcore_trace("cache", "n°%u : pas écrite sur la microSD (%s)", number, why);
        bool purge = false;
        pthread_mutex_lock(&f->lock);
        pr->failures = 0;
        if (stored != MESHCORE_CACHE_STORED)
            ++f->stats.not_cached;
        if (stored == MESHCORE_CACHE_STORED || in_memory) {
            ++f->stats.tiles;
            event(f, MESHCORE_FETCH_EVENT_TILE, job, NULL);
            if (stored == MESHCORE_CACHE_STORED) {
                purge = ++f->stored_since_purge >= PURGE_EVERY;
                if (purge)
                    f->stored_since_purge = 0;
            }
        } else {
            event(f, MESHCORE_FETCH_EVENT_NO_TILE, job, "Ni mémoire ni microSD pour la tuile");
        }
        /* A Geoapify tile is an answer of the provider: the key works. */
        if (job->base.provider == MESHCORE_PROVIDER_GEOAPIFY && pr->accepted_epoch != epoch && pr->epoch == epoch) {
            pr->accepted_epoch = epoch;
            key_event_locked(f, job, MESHCORE_KEY_ANSWER_ACCEPTED, "HTTP 200");
        }
        pthread_mutex_unlock(&f->lock);
        if (purge) {
            meshcore_tile_cache_purge(job->base.cache, now, job->base.cache_days, budget, NULL);
            pthread_mutex_lock(&f->lock);
            ++f->stats.purges;
            pthread_mutex_unlock(&f->lock);
        }
        return;
    }
    meshcore_trace("réseau", "n°%u : pas de tuile (%s)", number, detail);
    pthread_mutex_lock(&f->lock);
    if (f->providers[p].epoch == epoch && !provider_verdict_locked(f, job, p, v, &r, detail)) {
        if (v == MESHCORE_HTTP_NO_TILE)
            ++f->stats.no_tiles;
        event(f, MESHCORE_FETCH_EVENT_NO_TILE, job, detail);
    }
    pthread_mutex_unlock(&f->lock);
}

static void do_check(meshcore_fetcher_t *f, buffers_t *buf, unsigned int index, const job_t *job, const char *key,
                     uint32_t epoch)
{
    int p = provider_index(job->base.provider);
    cancel_t c = {f, index};
    meshcore_http_response_t r;
    get(f, buf, job, key, &c, &r);
    meshcore_http_verdict_t v = meshcore_http_verdict(&r);
    char detail[64];
    meshcore_http_describe(&r, detail, sizeof(detail));
    meshcore_key_answer_t answer = meshcore_http_key_answer(v);
    meshcore_trace("réseau", "vérification de la clé %s (%s %u/%lu/%lu) : %s, type « %s », %zu o",
                   provider_name(job->base.provider), job->base.style, job->z, (unsigned long)job->x,
                   (unsigned long)job->y, detail, r.content_type[0] ? r.content_type : "?", r.size);
    bool watermark_seen = false;
    uint32_t crc = 0;
    size_t size = 0;
    if (v == MESHCORE_HTTP_TILE && job->base.provider == MESHCORE_PROVIDER_CARTO) {
        /* Same tile without key: CARTO's watermark. Identical = key ignored. */
        uint32_t with_crc = meshcore_png_crc32(0, r.body, r.size);
        size_t with_size = r.size;
        get(f, buf, job, NULL, &c, &r);
        if (r.outcome == MESHCORE_HTTP_DONE && r.status == 200 && r.size > 0) {
            crc = meshcore_png_crc32(0, r.body, r.size);
            size = r.size;
            watermark_seen = true;
            bool same = size == with_size && crc == with_crc;
            answer = same ? MESHCORE_KEY_ANSWER_REFUSED : MESHCORE_KEY_ANSWER_ACCEPTED;
            snprintf(detail, sizeof(detail), "%s", same ? "Clé traitée comme absente par CARTO" : "HTTP 200");
        } else {
            answer = MESHCORE_KEY_ANSWER_UNAVAILABLE; /* not proven either way */
            snprintf(detail, sizeof(detail), "Contrôle incomplet");
        }
    }
    pthread_mutex_lock(&f->lock);
    provider_t *pr = &f->providers[p];
    if (watermark_seen) {
        pr->watermark = true;
        pr->watermark_crc = crc;
        pr->watermark_size = size;
    }
    if (pr->epoch == epoch) { /* else: the key changed meanwhile */
        if (answer == MESHCORE_KEY_ANSWER_ACCEPTED) {
            pr->blocked = false;
            pr->failures = 0;
            pr->paused_until = 0;
            pr->accepted_epoch = epoch;
        } else if (answer == MESHCORE_KEY_ANSWER_REFUSED || answer == MESHCORE_KEY_ANSWER_RESTRICTED) {
            block_locked(f, p);
        }
        if (r.outcome != MESHCORE_HTTP_ERR_CANCELLED)
            key_event_locked(f, job, answer, detail);
    }
    pthread_mutex_unlock(&f->lock);
}

/* Under lock: whether the area job may take a step now (nothing of the
 * screen waits, its provider is neither paused nor blocked). */
static bool job_ready_locked(meshcore_fetcher_t *f)
{
    if (!f->online || !f->job_active || f->job_busy || f->job_stop || f->job.state != MESHCORE_JOB_RUNNING)
        return false;
    int p = provider_index(f->job.base.provider);
    if (p < 0 || f->providers[p].blocked || f->providers[p].key[0] == '\0' ||
        f->time(f->time_user) < f->providers[p].paused_until)
        return false;
    for (unsigned int i = 0; i < MESHCORE_FETCH_QUEUE; ++i)
        if (f->jobs[i].state != JOB_FREE)
            return false;
    return true;
}

/* Under lock: next job that may run now, marked running. */
static int take_locked(meshcore_fetcher_t *f)
{
    if (!f->online)
        return -1;
    uint64_t now = f->time(f->time_user);
    int best = -1;
    for (unsigned int i = 0; i < MESHCORE_FETCH_QUEUE; ++i) {
        job_t *j = &f->jobs[i];
        int p = provider_index(j->base.provider);
        if (j->state != JOB_QUEUED || p < 0)
            continue;
        if (!j->check && (f->providers[p].blocked || now < f->providers[p].paused_until))
            continue;
        if (best < 0 || j->order < f->jobs[best].order)
            best = (int)i;
    }
    if (best >= 0)
        f->jobs[best].state = JOB_RUNNING;
    return best;
}

static void run(meshcore_fetcher_t *f, unsigned int w, int index)
{
    job_t job;
    char key[MESHCORE_KEY_MAX + 1];
    pthread_mutex_lock(&f->lock);
    job = f->jobs[index];
    int p = provider_index(job.base.provider);
    memcpy(key, f->providers[p].key, sizeof(key));
    uint32_t epoch = f->providers[p].epoch;
    pthread_mutex_unlock(&f->lock);
    if (key[0] == '\0') {
        pthread_mutex_lock(&f->lock);
        f->jobs[index].state = JOB_FREE;
        pthread_mutex_unlock(&f->lock);
        return;
    }
    if (job.check)
        do_check(f, &f->buffers[w], (unsigned int)index, &job, key, epoch);
    else
        do_tile(f, &f->buffers[w], (unsigned int)index, &job, key, epoch);
    meshcore_keys_wipe(key, sizeof(key));
    pthread_mutex_lock(&f->lock);
    f->jobs[index].state = JOB_FREE;
    f->jobs[index].cancel = false;
    pthread_mutex_unlock(&f->lock);
}

typedef struct {
    meshcore_fetcher_t *f;
    unsigned int worker;
    char key[MESHCORE_KEY_MAX + 1];
    meshcore_fetch_result_t last;
} job_fetch_t;

static bool job_cancelled(void *user)
{
    job_fetch_t *c = user;
    pthread_mutex_lock(&c->f->lock);
    bool stop = !c->f->running || c->f->job_stop || !c->f->online;
    pthread_mutex_unlock(&c->f->lock);
    return stop;
}

/* meshcore_tile_fetch_t for the area job: the same transport, the daily
 * quota counted under lock, verdicts mapped to the job's results. */
static meshcore_fetch_result_t job_fetch(void *user, const meshcore_basemap_t *b, unsigned int z, uint32_t x, uint32_t y,
                                         uint8_t *buffer, size_t capacity, size_t *size)
{
    job_fetch_t *c = user;
    meshcore_fetcher_t *f = c->f;
    pthread_mutex_lock(&f->lock);
    bool budget = b->provider != MESHCORE_PROVIDER_GEOAPIFY || f->quota == NULL ||
                  meshcore_quota_take(f->quota, f->clock(f->clock_user));
    ++f->stats.requests;
    pthread_mutex_unlock(&f->lock);
    if (!budget)
        return c->last = MESHCORE_FETCH_QUOTA;
    meshcore_http_request_t rq;
    meshcore_http_response_t r;
    memset(&r, 0, sizeof(r));
    r.body = buffer;
    r.capacity = capacity;
    if (!meshcore_http_tile_request(b, c->key, z, x, y, &rq))
        return c->last = MESHCORE_FETCH_ERROR;
    r.outcome = f->transport.get(f->transport.context, &rq, &r, job_cancelled, c);
    meshcore_keys_wipe(&rq, sizeof(rq));
    *size = r.size;
    switch (meshcore_http_verdict(&r)) {
    case MESHCORE_HTTP_TILE:
        return c->last = MESHCORE_FETCH_OK;
    case MESHCORE_HTTP_NO_TILE:
        return c->last = MESHCORE_FETCH_NOT_FOUND;
    case MESHCORE_HTTP_KEY_REFUSED:
    case MESHCORE_HTTP_KEY_RESTRICTED:
        return c->last = MESHCORE_FETCH_BAD_KEY;
    case MESHCORE_HTTP_QUOTA:
        return c->last = MESHCORE_FETCH_QUOTA;
    case MESHCORE_HTTP_RETRY_LATER:
        return c->last = MESHCORE_FETCH_OFFLINE; /* pause; resumed when the network is back */
    default:
        return c->last = r.outcome == MESHCORE_HTTP_ERR_CANCELLED ? MESHCORE_FETCH_OFFLINE : MESHCORE_FETCH_ERROR;
    }
}

/* Under lock, with no step running: the counters the screen reads while
 * a worker steps the job (it touches f->job without the lock). */
static void publish_job_locked(meshcore_fetcher_t *f)
{
    meshcore_fetch_job_t *v = &f->job_view;
    memset(v, 0, sizeof(*v));
    v->active = f->job_active;
    v->state = f->job.state;
    v->reason = f->job.reason;
    v->permanent = f->job.permanent;
    snprintf(v->basemap, sizeof(v->basemap), "%s", f->job.base.id);
    v->total = f->job.total;
    v->done = f->job.done;
    v->fetched = f->job.fetched;
    v->skipped = f->job.skipped;
    v->failed = f->job.failed;
}

static void job_step(meshcore_fetcher_t *f, unsigned int w)
{
    job_fetch_t c;
    memset(&c, 0, sizeof(c));
    c.f = f;
    c.worker = w;
    pthread_mutex_lock(&f->lock);
    int p = provider_index(f->job.base.provider);
    memcpy(c.key, f->providers[p].key, sizeof(c.key));
    meshcore_clock_reading_t now = f->clock(f->clock_user);
    pthread_mutex_unlock(&f->lock);
    /* Only this worker touches the job while job_busy is set. */
    meshcore_tile_job_step(&f->job, job_fetch, &c, NULL, now, 1);
    meshcore_keys_wipe(c.key, sizeof(c.key));
    pthread_mutex_lock(&f->lock);
    if (f->job_stop) {
        /* pause or cancel asked meanwhile: they finish the job's state */
    } else if (f->job.state == MESHCORE_JOB_PAUSED && f->job.reason == MESHCORE_JOB_REASON_OFFLINE) {
        /* A network hiccup: the job goes on after a growing pause. */
        pause_locked(f, p, meshcore_http_backoff(++f->providers[p].failures, 0));
        f->job.state = MESHCORE_JOB_RUNNING;
        f->job.reason = MESHCORE_JOB_REASON_NONE;
    } else if (f->job.state == MESHCORE_JOB_PAUSED && f->job.reason == MESHCORE_JOB_REASON_QUOTA) {
        pause_locked(f, p, 60);
    } else if (f->job.reason == MESHCORE_JOB_REASON_BAD_KEY) {
        block_locked(f, p);
    }
    f->job_busy = false;
    publish_job_locked(f);
    pthread_mutex_unlock(&f->lock);
}

bool meshcore_fetcher_job_start(meshcore_fetcher_t *f, const meshcore_basemap_t *base, const meshcore_tile_area_t *area,
                                bool permanent, const char *state_path)
{
    if (f == NULL)
        return false;
    pthread_mutex_lock(&f->lock);
    bool busy = f->job_active;
    pthread_mutex_unlock(&f->lock);
    meshcore_tile_job_t job;
    if (busy || !meshcore_tile_job_start(&job, base, area, permanent, state_path))
        return false;
    pthread_mutex_lock(&f->lock);
    f->job = job;
    f->job_active = true;
    publish_job_locked(f);
    pthread_cond_signal(&f->wake);
    pthread_mutex_unlock(&f->lock);
    return true;
}

bool meshcore_fetcher_job_resume(meshcore_fetcher_t *f, const meshcore_basemap_t *base, const char *state_path)
{
    if (f == NULL)
        return false;
    pthread_mutex_lock(&f->lock);
    bool busy = f->job_active;
    pthread_mutex_unlock(&f->lock);
    meshcore_tile_job_t job;
    if (busy || !meshcore_tile_job_resume(&job, base, state_path))
        return false;
    pthread_mutex_lock(&f->lock);
    f->job = job; /* paused: REPRENDRE starts it again */
    f->job_active = true;
    publish_job_locked(f);
    pthread_mutex_unlock(&f->lock);
    return true;
}

/* Waits (unlocked) for a running step to end. */
static void job_idle(meshcore_fetcher_t *f)
{
    for (;;) {
        pthread_mutex_lock(&f->lock);
        bool busy = f->job_busy;
        pthread_mutex_unlock(&f->lock);
        if (!busy)
            return;
#ifdef ESP_PLATFORM
        usleep(2000); /* ESP-IDF has no nanosleep */
#else
        struct timespec t = {0, 2000000};
        nanosleep(&t, NULL);
#endif
    }
}

void meshcore_fetcher_job_pause(meshcore_fetcher_t *f)
{
    if (f == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    f->job_stop = true; /* a running step stops at its next poll */
    pthread_mutex_unlock(&f->lock);
    job_idle(f);
    pthread_mutex_lock(&f->lock);
    if (f->job_active && (f->job.state == MESHCORE_JOB_RUNNING || f->job.state == MESHCORE_JOB_PAUSED)) {
        f->job.state = MESHCORE_JOB_RUNNING;
        meshcore_tile_job_pause(&f->job); /* PAUSED by the user, progress saved */
    }
    f->job_stop = false;
    pthread_mutex_unlock(&f->lock);
}

bool meshcore_fetcher_job_continue(meshcore_fetcher_t *f)
{
    if (f == NULL)
        return false;
    job_idle(f);
    pthread_mutex_lock(&f->lock);
    bool ok = f->job_active && meshcore_tile_job_continue(&f->job);
    int p = ok ? provider_index(f->job.base.provider) : -1;
    if (p >= 0 && f->job.reason == MESHCORE_JOB_REASON_NONE)
        f->providers[p].paused_until = 0;
    pthread_cond_signal(&f->wake);
    pthread_mutex_unlock(&f->lock);
    return ok;
}

void meshcore_fetcher_job_cancel(meshcore_fetcher_t *f)
{
    if (f == NULL)
        return;
    pthread_mutex_lock(&f->lock);
    f->job_stop = true;
    pthread_mutex_unlock(&f->lock);
    job_idle(f);
    pthread_mutex_lock(&f->lock);
    if (f->job_active)
        meshcore_tile_job_cancel(&f->job); /* tiles already kept stay */
    f->job_active = false;
    f->job_stop = false;
    pthread_mutex_unlock(&f->lock);
}

void meshcore_fetcher_job_status(meshcore_fetcher_t *f, meshcore_fetch_job_t *out)
{
    if (f == NULL || out == NULL)
        return;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&f->lock);
    if (f->job_active && f->job_busy) {
        *out = f->job_view; /* a worker is stepping it: the last finished step */
        out->active = true;
    } else if (f->job_active) {
        publish_job_locked(f);
        *out = f->job_view;
        if (f->job.state == MESHCORE_JOB_DONE || f->job.state == MESHCORE_JOB_FAILED) {
            /* finished: the next status call no longer shows it as active */
            if (!f->job_busy) {
                meshcore_tile_job_free(&f->job);
                f->job_active = false;
            }
        }
    }
    pthread_mutex_unlock(&f->lock);
}

bool meshcore_fetcher_work(meshcore_fetcher_t *f)
{
    if (f == NULL)
        return false;
    pthread_mutex_lock(&f->lock);
    int index = take_locked(f);
    bool step = index < 0 && job_ready_locked(f);
    if (step)
        f->job_busy = true;
    pthread_mutex_unlock(&f->lock);
    if (step) {
        job_step(f, 0);
        return true;
    }
    if (index < 0)
        return false;
    run(f, 0, index);
    return true;
}

static void *worker(void *arg)
{
    worker_arg_t *a = arg;
    meshcore_fetcher_t *f = a->f;
    /* 0.9.2: a connection kept open holds internal RAM on the Tab5 (0.9.1
     * log: 54 KB left after browsing the map, never given back); after
     * MESHCORE_FETCH_IDLE_CLOSE_MS without a request, it is closed. */
    bool kept = false;
    uint64_t last = 0;
    pthread_mutex_lock(&f->lock);
    while (f->running) {
        int index = take_locked(f);
        if (index < 0 && job_ready_locked(f)) {
            f->job_busy = true;
            pthread_mutex_unlock(&f->lock);
            job_step(f, a->index);
            pthread_mutex_lock(&f->lock);
            kept = true;
            last = f->time(f->time_user);
            continue;
        }
        if (index < 0 && kept && f->time(f->time_user) - last >= MESHCORE_FETCH_IDLE_CLOSE_MS) {
            kept = false;
            ++f->stats.idle_closed;
            pthread_mutex_unlock(&f->lock);
            meshcore_http_release(&f->transport);
            pthread_mutex_lock(&f->lock);
            continue;
        }
        if (index < 0) {
            /* Nothing runnable: wake on a request, or soon for a pause ending. */
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_nsec += 500000000L;
            if (until.tv_nsec >= 1000000000L) {
                until.tv_sec += 1;
                until.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&f->wake, &f->lock, &until);
            continue;
        }
        pthread_mutex_unlock(&f->lock);
        run(f, a->index, index);
        pthread_mutex_lock(&f->lock);
        kept = true;
        last = f->time(f->time_user);
    }
    pthread_mutex_unlock(&f->lock);
    meshcore_http_release(&f->transport); /* the worker ends: its connection with it */
    return NULL;
}
