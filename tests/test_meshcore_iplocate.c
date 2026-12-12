/* Approximate position from the Internet address (Geoapify IP Geolocation):
 * request, parsing of real and hostile answers, thread and its result. */
#include "app/meshcore_iplocate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);                                                 \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

static const char *answer;
static int status = 200;
static meshcore_http_outcome_t outcome = MESHCORE_HTTP_DONE;
static unsigned int released;
static char seen_path[MESHCORE_HTTP_PATH_SIZE];

static meshcore_http_outcome_t fake_get(void *context, const meshcore_http_request_t *rq, meshcore_http_response_t *rs,
                                        meshcore_http_cancel_t cancel, void *user)
{
    (void)context;
    (void)cancel;
    (void)user;
    snprintf(seen_path, sizeof(seen_path), "%s", rq->path);
    CHECK(strcmp(rq->host, "api.geoapify.com") == 0 && rq->port == 443);
    if (outcome != MESHCORE_HTTP_DONE)
        return outcome;
    rs->status = status;
    size_t n = strlen(answer);
    if (n > rs->capacity)
        n = rs->capacity;
    memcpy(rs->body, answer, n);
    rs->size = n;
    return MESHCORE_HTTP_DONE;
}

static void fake_release(void *context)
{
    (void)context;
    ++released;
}

static const char *KEY = "0123456789abcdef0123456789abcdef";

static void test_request(void)
{
    meshcore_http_request_t rq;
    CHECK(meshcore_iplocate_request(KEY, &rq));
    CHECK(strcmp(rq.path, "/v1/ipinfo?apiKey=0123456789abcdef0123456789abcdef") == 0);
    CHECK(rq.timeout_ms > 0);
    CHECK(!meshcore_iplocate_request("", &rq));
    CHECK(!meshcore_iplocate_request("abc&ip=1.2.3.4", &rq)); /* nothing but a key is sent */
    CHECK(!meshcore_iplocate_request(NULL, &rq) && !meshcore_iplocate_request(KEY, NULL));
}

static void test_parse(void)
{
    const char *real = "{\"ip\":\"203.0.113.7\",\"city\":{\"name\":\"Marmande\",\"names\":{\"en\":\"Marmande\"}},"
                       "\"continent\":{\"code\":\"EU\"},\"country\":{\"name\":\"France\",\"iso_code\":\"FR\"},"
                       "\"location\":{\"latitude\":44.5,\"longitude\":0.1667},\"state\":{\"name\":\"Nouvelle-Aquitaine\"}}";
    meshcore_iplocate_result_t r = meshcore_iplocate_parse(real, strlen(real));
    CHECK(r.state == MESHCORE_IPLOCATE_FOUND && r.point.latitude == 44.5 && r.point.longitude == 0.1667);
    CHECK(strcmp(r.city, "Marmande") == 0);
    /* Spaces, negative, exponent, no city. */
    const char *spaced = "{ \"location\" : { \"longitude\" : -7.7e1 , \"latitude\" : -33.25 } }";
    r = meshcore_iplocate_parse(spaced, strlen(spaced));
    CHECK(r.state == MESHCORE_IPLOCATE_FOUND && r.point.latitude == -33.25 && r.point.longitude == -77.0 && r.city[0] == '\0');
    /* Missing, outside the Earth, zero-zero, cut, empty, garbage. */
    const char *bad[] = {"{\"city\":{\"name\":\"X\"}}",
                         "{\"location\":{\"latitude\":95,\"longitude\":0}}",
                         "{\"location\":{\"latitude\":0,\"longitude\":0}}",
                         "{\"location\":{\"latitude\":44.5",
                         "",
                         "{\"location\":{\"latitude\":\"44\",\"longitude\":1}}",
                         "{\"location\":{}, \"latitude\":44,\"longitude\":1}"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        r = meshcore_iplocate_parse(bad[i], strlen(bad[i]));
        CHECK(r.state == MESHCORE_IPLOCATE_FAILED);
    }
    CHECK(meshcore_iplocate_parse(NULL, 10).state == MESHCORE_IPLOCATE_FAILED);
    /* A city name too long or escaped: none, the position kept. */
    char longname[300];
    snprintf(longname, sizeof(longname),
             "{\"city\":{\"name\":\"%0120d\"},\"location\":{\"latitude\":1,\"longitude\":2}}", 7);
    r = meshcore_iplocate_parse(longname, strlen(longname));
    CHECK(r.state == MESHCORE_IPLOCATE_FOUND && r.city[0] == '\0');
    const char *escaped = "{\"city\":{\"name\":\"Saint-\\\"X\\\"\"},\"location\":{\"latitude\":1,\"longitude\":2}}";
    r = meshcore_iplocate_parse(escaped, strlen(escaped));
    CHECK(r.state == MESHCORE_IPLOCATE_FOUND && r.city[0] == '\0');
    /* The body is not NUL-terminated: nothing read past size. */
    char cut[64];
    memset(cut, '9', sizeof(cut));
    memcpy(cut, "{\"location\":{\"latitude\":4", 26);
    r = meshcore_iplocate_parse(cut, 26);
    CHECK(r.state == MESHCORE_IPLOCATE_FAILED);
}

static meshcore_iplocate_result_t wait_result(meshcore_iplocate_t *l)
{
    meshcore_iplocate_result_t r;
    for (int i = 0; i < 5000; ++i) {
        r = meshcore_iplocate_poll(l);
        if (r.state != MESHCORE_IPLOCATE_RUNNING)
            return r;
        struct timespec ms = {0, 1000000};
        nanosleep(&ms, NULL);
    }
    return r;
}

static void test_thread(void)
{
    meshcore_http_transport_t t = {"test", false, fake_get, NULL, fake_release};
    meshcore_iplocate_t l;
    CHECK(!meshcore_iplocate_init(NULL, &t) && meshcore_iplocate_init(&l, &t));
    CHECK(meshcore_iplocate_poll(&l).state == MESHCORE_IPLOCATE_IDLE);
    answer = "{\"city\":{\"name\":\"Marmande\"},\"location\":{\"latitude\":44.5,\"longitude\":0.1667}}";
    CHECK(meshcore_iplocate_start(&l, KEY));
    meshcore_iplocate_result_t r = wait_result(&l);
    CHECK(r.state == MESHCORE_IPLOCATE_FOUND && r.http_status == 200 && strcmp(r.city, "Marmande") == 0);
    CHECK(!l.started && released == 1); /* joined once read; its connection closed */
    CHECK(strstr(seen_path, KEY) != NULL);
    CHECK(l.key[0] == '\0'); /* the key wiped after use */
    CHECK(meshcore_iplocate_poll(&l).state == MESHCORE_IPLOCATE_IDLE); /* told once */
    /* Refused key, server error, no network. */
    status = 401;
    CHECK(meshcore_iplocate_start(&l, KEY));
    CHECK(wait_result(&l).state == MESHCORE_IPLOCATE_REFUSED);
    status = 503;
    CHECK(meshcore_iplocate_start(&l, KEY));
    r = wait_result(&l);
    CHECK(r.state == MESHCORE_IPLOCATE_FAILED && r.http_status == 503);
    status = 200;
    outcome = MESHCORE_HTTP_ERR_TIMEOUT;
    CHECK(meshcore_iplocate_start(&l, KEY));
    CHECK(wait_result(&l).state == MESHCORE_IPLOCATE_FAILED);
    outcome = MESHCORE_HTTP_DONE;
    /* A bad key never leaves: the thread fails without a request. */
    seen_path[0] = '\0';
    CHECK(meshcore_iplocate_start(&l, "not a key"));
    CHECK(wait_result(&l).state == MESHCORE_IPLOCATE_FAILED && seen_path[0] == '\0');
    /* Started, never read: deinit joins it. */
    CHECK(meshcore_iplocate_start(&l, KEY));
    meshcore_iplocate_deinit(&l);
}

int main(void)
{
    test_request();
    test_parse();
    test_thread();
    if (failures == 0)
        puts("IP position: request, answers and thread passed");
    return failures == 0 ? 0 : 1;
}
