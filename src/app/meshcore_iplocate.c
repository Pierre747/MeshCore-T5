#include "meshcore_iplocate.h"
#include "meshcore_keys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool meshcore_iplocate_request(const char *key, meshcore_http_request_t *rq)
{
    if (key == NULL || rq == NULL)
        return false;
    size_t n = strlen(key);
    /* Geoapify keys are hexadecimal; anything else is not sent. */
    if (n == 0 || n > MESHCORE_KEY_MAX || strspn(key, "0123456789abcdefABCDEF") != n)
        return false;
    memset(rq, 0, sizeof(*rq));
    snprintf(rq->host, sizeof(rq->host), "%s", MESHCORE_IPLOCATE_HOST);
    snprintf(rq->path, sizeof(rq->path), "/v1/ipinfo?apiKey=%s", key);
    rq->port = 443;
    rq->timeout_ms = 15000;
    return true;
}

/* The first "name" after p (within end), "" when none. */
static const char *find(const char *p, const char *end, const char *needle)
{
    size_t n = strlen(needle);
    for (; p != NULL && p + n <= end; ++p)
        if (memcmp(p, needle, n) == 0)
            return p + n;
    return NULL;
}

/* The JSON number after "key": within the object starting at from. */
static bool number_after(const char *from, const char *end, const char *key, double *out)
{
    const char *close = from;
    while (close < end && *close != '}')
        ++close;
    const char *p = find(from, close, key);
    if (p == NULL)
        return false;
    while (p < close && (*p == ' ' || *p == ':' || *p == '\t' || *p == '\n' || *p == '\r'))
        ++p;
    char text[32];
    size_t k = 0;
    while (p < close && k + 1 < sizeof(text) && strchr("+-0123456789.eE", *p) != NULL)
        text[k++] = *p++;
    text[k] = '\0';
    if (k == 0)
        return false;
    char *stop = NULL;
    double v = strtod(text, &stop);
    if (stop == NULL || *stop != '\0')
        return false;
    *out = v;
    return true;
}

meshcore_iplocate_result_t meshcore_iplocate_parse(const char *body, size_t size)
{
    meshcore_iplocate_result_t r;
    memset(&r, 0, sizeof(r));
    r.state = MESHCORE_IPLOCATE_FAILED;
    if (body == NULL)
        return r;
    const char *end = body + size;
    const char *loc = find(body, end, "\"location\"");
    double lat = 0, lon = 0;
    if (loc == NULL || !number_after(loc, end, "\"latitude\"", &lat) || !number_after(loc, end, "\"longitude\"", &lon))
        return r;
    meshcore_geo_point_t g = {lat, lon};
    if (!meshcore_geo_valid(g) || (lat == 0.0 && lon == 0.0))
        return r;
    r.state = MESHCORE_IPLOCATE_FOUND;
    r.point = g;
    /* "city": {"name": "Marmande", ...}: plain characters only (no escapes). */
    const char *city = find(body, end, "\"city\"");
    const char *name = city != NULL ? find(city, end, "\"name\"") : NULL;
    if (name != NULL) {
        while (name < end && (*name == ' ' || *name == ':'))
            ++name;
        if (name < end && *name == '"') {
            ++name;
            size_t k = 0;
            while (name < end && *name != '"' && *name != '\\' && *name != '\0' &&
                   k + 1 < sizeof(r.city))
                r.city[k++] = *name++;
            r.city[k] = '\0';
            if (name >= end || *name != '"')
                r.city[0] = '\0'; /* cut or escaped: no name rather than half of one */
        }
    }
    return r;
}

bool meshcore_iplocate_init(meshcore_iplocate_t *l, const meshcore_http_transport_t *t)
{
    if (l == NULL || t == NULL || t->get == NULL)
        return false;
    memset(l, 0, sizeof(*l));
    l->transport = *t;
    return pthread_mutex_init(&l->lock, NULL) == 0;
}

static void *run(void *arg)
{
    meshcore_iplocate_t *l = arg;
    meshcore_iplocate_result_t r;
    memset(&r, 0, sizeof(r));
    r.state = MESHCORE_IPLOCATE_FAILED;
    meshcore_http_request_t rq;
    char *body = malloc(MESHCORE_IPLOCATE_BODY_MAX + 1U);
    if (body != NULL && meshcore_iplocate_request(l->key, &rq)) {
        meshcore_http_response_t rs;
        memset(&rs, 0, sizeof(rs));
        rs.body = (uint8_t *)body;
        rs.capacity = MESHCORE_IPLOCATE_BODY_MAX;
        meshcore_http_outcome_t o = l->transport.get(l->transport.context, &rq, &rs, NULL, NULL);
        meshcore_keys_wipe(rq.path, sizeof(rq.path));
        meshcore_http_release(&l->transport); /* the thread ends: its connection with it */
        r.http_status = rs.status;
        if (o == MESHCORE_HTTP_DONE && rs.status == 200) {
            int status = rs.status;
            r = meshcore_iplocate_parse(body, rs.size);
            r.http_status = status;
        } else if (o == MESHCORE_HTTP_DONE && (rs.status == 401 || rs.status == 403)) {
            r.state = MESHCORE_IPLOCATE_REFUSED;
        }
    }
    free(body);
    meshcore_keys_wipe(l->key, sizeof(l->key));
    pthread_mutex_lock(&l->lock);
    l->result = r;
    l->running = false;
    l->ready = true;
    pthread_mutex_unlock(&l->lock);
    return NULL;
}

bool meshcore_iplocate_start(meshcore_iplocate_t *l, const char *key)
{
    if (l == NULL || key == NULL || strlen(key) > MESHCORE_KEY_MAX)
        return false;
    pthread_mutex_lock(&l->lock);
    bool busy = l->running;
    pthread_mutex_unlock(&l->lock);
    if (busy)
        return false;
    if (l->started) /* a finished request nobody read: reaped */
        pthread_join(l->thread, NULL);
    l->started = false;
    memcpy(l->key, key, strlen(key) + 1U);
    pthread_mutex_lock(&l->lock);
    l->running = true;
    l->ready = false;
    memset(&l->result, 0, sizeof(l->result));
    l->result.state = MESHCORE_IPLOCATE_RUNNING;
    pthread_mutex_unlock(&l->lock);
    if (pthread_create(&l->thread, NULL, run, l) != 0) {
        meshcore_keys_wipe(l->key, sizeof(l->key));
        pthread_mutex_lock(&l->lock);
        l->running = false;
        l->result.state = MESHCORE_IPLOCATE_FAILED;
        pthread_mutex_unlock(&l->lock);
        return false;
    }
    l->started = true;
    return true;
}

meshcore_iplocate_result_t meshcore_iplocate_poll(meshcore_iplocate_t *l)
{
    meshcore_iplocate_result_t r;
    memset(&r, 0, sizeof(r));
    if (l == NULL)
        return r;
    pthread_mutex_lock(&l->lock);
    r = l->result;
    bool done = !l->running && l->ready;
    l->ready = false; /* told once */
    if (done)
        l->result.state = MESHCORE_IPLOCATE_IDLE;
    pthread_mutex_unlock(&l->lock);
    if (done && l->started) { /* finished: its stack back at once */
        pthread_join(l->thread, NULL);
        l->started = false;
    }
    return r;
}

void meshcore_iplocate_deinit(meshcore_iplocate_t *l)
{
    if (l == NULL)
        return;
    if (l->started)
        pthread_join(l->thread, NULL);
    l->started = false;
    meshcore_keys_wipe(l->key, sizeof(l->key));
    pthread_mutex_destroy(&l->lock);
}
