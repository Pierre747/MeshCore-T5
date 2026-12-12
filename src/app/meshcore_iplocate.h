#ifndef MESHCORE_IPLOCATE_H
#define MESHCORE_IPLOCATE_H
/* Approximate position from the Internet address (0.9.2): Geoapify's IP
 * Geolocation (GET https://api.geoapify.com/v1/ipinfo?apiKey=…, one credit
 * a request), the same key as the Geoapify maps.
 *
 * For the map only, when there is no better position (no GPS fix, no fixed
 * position): a town-level guess, shown as an approximate zone. It is never
 * sent on the mesh, never used for distances, and never written to the
 * microSD. Nothing here logs the key, the address or the coordinates.
 *
 * One request in a worker thread, the screen polls the result; the thread
 * is joined as soon as its result is read (internal RAM on the Tab5). */
#include "meshcore_geo.h"
#include "meshcore_http.h"
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

#define MESHCORE_IPLOCATE_HOST "api.geoapify.com"
#define MESHCORE_IPLOCATE_BODY_MAX 4096U
#define MESHCORE_IPLOCATE_CITY_SIZE 48U

typedef enum {
    MESHCORE_IPLOCATE_IDLE = 0,
    MESHCORE_IPLOCATE_RUNNING,
    MESHCORE_IPLOCATE_FOUND,
    MESHCORE_IPLOCATE_FAILED,  /* no answer, or one without a position */
    MESHCORE_IPLOCATE_REFUSED, /* 401/403: the key is not accepted */
} meshcore_iplocate_state_t;

typedef struct {
    meshcore_iplocate_state_t state;
    meshcore_geo_point_t point;
    char city[MESHCORE_IPLOCATE_CITY_SIZE]; /* "" when not given */
    int http_status;
} meshcore_iplocate_result_t;

/* The request for key (path holds the key: wipe it after use). False for
 * an empty or odd key. */
bool meshcore_iplocate_request(const char *key, meshcore_http_request_t *request);
/* An answer's body (not necessarily NUL-terminated): FOUND with the point
 * (and the city when given), else FAILED. */
meshcore_iplocate_result_t meshcore_iplocate_parse(const char *body, size_t size);

typedef struct {
    meshcore_http_transport_t transport;
    char key[MESHCORE_KEY_MAX + 1];
    pthread_mutex_t lock;
    pthread_t thread;
    bool started, running, ready;
    meshcore_iplocate_result_t result;
} meshcore_iplocate_t;

bool meshcore_iplocate_init(meshcore_iplocate_t *locate, const meshcore_http_transport_t *transport);
/* One request with key; false when one runs or no thread could start. */
bool meshcore_iplocate_start(meshcore_iplocate_t *locate, const char *key);
/* The state now; once finished, the result (and the thread is joined).
 * RUNNING while it runs, IDLE before any start. */
meshcore_iplocate_result_t meshcore_iplocate_poll(meshcore_iplocate_t *locate);
void meshcore_iplocate_deinit(meshcore_iplocate_t *locate);
#endif
