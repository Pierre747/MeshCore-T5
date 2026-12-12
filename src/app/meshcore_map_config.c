#include "meshcore_map_config.h"
#include "meshcore_basemap.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const unsigned int cache_steps[] = {128, 256, 512, 1024, 2048, 4096};
static const unsigned int radius_steps[] = {5, 10, 25, 50};

void meshcore_map_config_defaults(meshcore_map_config_t *c)
{
    if (c == NULL)
        return;
    memset(c, 0, sizeof(*c));
    c->auto_cache = true;
    c->cache_mib = 512;
    c->radius_km = 10;
    c->zoom_min = 8; /* zooms 8 to 14 suit large areas (docs/MAPS.md) */
    c->zoom_max = 14;
    c->gps_enabled = true;
    c->ip_position = true;
}

static unsigned int step(const unsigned int *steps, size_t n, unsigned int value, int dir)
{
    if (value < steps[0])
        return steps[0];
    size_t at = 0; /* largest allowed value not above value */
    for (size_t i = 0; i < n; ++i)
        if (steps[i] <= value)
            at = i;
    if (dir > 0)
        return at + 1 < n ? steps[at + 1] : steps[at];
    if (dir < 0)
        return steps[at] == value && at > 0 ? steps[at - 1] : steps[at];
    return steps[at];
}

unsigned int meshcore_map_cache_step(unsigned int mib, int dir)
{
    return step(cache_steps, sizeof(cache_steps) / sizeof(cache_steps[0]), mib, dir);
}

unsigned int meshcore_map_radius_step(unsigned int km, int dir)
{
    return step(radius_steps, sizeof(radius_steps) / sizeof(radius_steps[0]), km, dir);
}

void meshcore_map_config_sanitize(meshcore_map_config_t *c)
{
    if (c == NULL)
        return;
    c->basemap[sizeof(c->basemap) - 1] = '\0';
    c->cache_mib = meshcore_map_cache_step(c->cache_mib, 0);
    c->radius_km = meshcore_map_radius_step(c->radius_km, 0);
    if (c->zoom_max > MESHCORE_BASEMAP_MAX_ZOOM)
        c->zoom_max = MESHCORE_BASEMAP_MAX_ZOOM;
    if (c->zoom_min < 2)
        c->zoom_min = 2;
    if (c->zoom_min > c->zoom_max)
        c->zoom_min = c->zoom_max;
    if (!c->fixed_set || !meshcore_geo_valid(c->fixed) || fabs(c->fixed.latitude) > MESHCORE_GEO_MAX_LATITUDE) {
        c->fixed_set = false;
        c->fixed.latitude = c->fixed.longitude = 0;
    }
}

void meshcore_map_format_bytes(uint64_t bytes, char *out, size_t size)
{
    if (out == NULL || size == 0)
        return;
    static const char *units[] = {"o", "Kio", "Mio", "Gio", "Tio"};
    double v = (double)bytes;
    size_t u = 0;
    while (v >= 1024.0 && u + 1 < sizeof(units) / sizeof(units[0])) {
        v /= 1024.0;
        ++u;
    }
    if (u == 0 || v >= 10.0) {
        snprintf(out, size, "%.0f %s", v, units[u]);
    } else {
        unsigned int tenths = (unsigned int)(v * 10.0 + 0.5);
        if (tenths % 10 == 0)
            snprintf(out, size, "%u %s", tenths / 10, units[u]); /* "1 Gio", not "1,0 Gio" */
        else
            snprintf(out, size, "%u,%u %s", tenths / 10, tenths % 10, units[u]);
    }
}

void meshcore_map_format_count(uint64_t count, char *out, size_t size)
{
    char digits[24], text[32];
    if (out == NULL || size == 0)
        return;
    int n = snprintf(digits, sizeof(digits), "%llu", (unsigned long long)count);
    size_t k = 0;
    for (int i = 0; i < n && k + 2 < sizeof(text); ++i) {
        if (i > 0 && (n - i) % 3 == 0)
            text[k++] = ' ';
        text[k++] = digits[i];
    }
    text[k] = '\0';
    snprintf(out, size, "%s", text);
}

void meshcore_map_format_estimate(uint64_t tiles, uint64_t bytes, unsigned int per_day, char *out, size_t size)
{
    char count[32], weight[24];
    if (out == NULL || size == 0)
        return;
    meshcore_map_format_count(tiles, count, sizeof(count));
    meshcore_map_format_bytes(bytes, weight, sizeof(weight));
    if (per_day == 0) {
        snprintf(out, size, "env. %s tuiles • %s", count, weight);
    } else if (tiles <= per_day) {
        snprintf(out, size, "env. %s tuiles • %s • %llu %% du quota du jour", count, weight,
                 (unsigned long long)((tiles * 100U + per_day - 1U) / per_day));
    } else {
        unsigned long long tenths = (tiles * 10U + per_day - 1U) / per_day;
        snprintf(out, size, "env. %s tuiles • %s • %llu,%llu jours de quota", count, weight, tenths / 10, tenths % 10);
    }
}

size_t meshcore_map_config_write(const meshcore_map_config_t *config, char *out, size_t size)
{
    if (config == NULL || out == NULL || size == 0)
        return 0;
    meshcore_map_config_t m = *config;
    meshcore_map_config_sanitize(&m);
    char fixed[64] = "";
    if (m.fixed_set)
        snprintf(fixed, sizeof(fixed), "%.6f,%.6f", m.fixed.latitude, m.fixed.longitude);
    int n = snprintf(out, size,
                     "basemap=%s\nauto_cache=%d\ncache_mib=%u\noffline_only=%d\nprefetch=%d\nradius_km=%u\n"
                     "zoom_min=%u\nzoom_max=%u\ngps=%d\nfixed=%s\nip_position=%d\n",
                     m.basemap, m.auto_cache, m.cache_mib, m.offline_only, m.prefetch, m.radius_km, m.zoom_min,
                     m.zoom_max, m.gps_enabled, fixed, m.ip_position);
    if (n < 0 || (size_t)n >= size) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

static bool uint_value(const char *v, unsigned int max, unsigned int *out)
{
    if (v[0] < '0' || v[0] > '9' || strlen(v) > 6)
        return false;
    char *end = NULL;
    unsigned long x = strtoul(v, &end, 10);
    if (*end != '\0' || x > max)
        return false;
    *out = (unsigned int)x;
    return true;
}

static bool flag_value(const char *v, bool *out)
{
    if (strcmp(v, "0") != 0 && strcmp(v, "1") != 0)
        return false;
    *out = v[0] == '1';
    return true;
}

bool meshcore_map_config_set(meshcore_map_config_t *m, const char *k, const char *v)
{
    unsigned int u;
    bool b;
    if (m == NULL || k == NULL || v == NULL)
        return false;
    if (strcmp(k, "basemap") == 0 && strlen(v) < sizeof(m->basemap) &&
        strspn(v, "abcdefghijklmnopqrstuvwxyz0123456789_-/.") == strlen(v))
        snprintf(m->basemap, sizeof(m->basemap), "%s", v);
    else if (strcmp(k, "auto_cache") == 0 && flag_value(v, &b))
        m->auto_cache = b;
    else if (strcmp(k, "offline_only") == 0 && flag_value(v, &b))
        m->offline_only = b;
    else if (strcmp(k, "prefetch") == 0 && flag_value(v, &b))
        m->prefetch = b;
    else if (strcmp(k, "gps") == 0 && flag_value(v, &b))
        m->gps_enabled = b;
    else if (strcmp(k, "ip_position") == 0 && flag_value(v, &b))
        m->ip_position = b;
    else if (strcmp(k, "cache_mib") == 0 && uint_value(v, 65536, &u))
        m->cache_mib = u;
    else if (strcmp(k, "radius_km") == 0 && uint_value(v, 1000, &u))
        m->radius_km = u;
    else if (strcmp(k, "zoom_min") == 0 && uint_value(v, 30, &u))
        m->zoom_min = u;
    else if (strcmp(k, "zoom_max") == 0 && uint_value(v, 30, &u))
        m->zoom_max = u;
    else if (strcmp(k, "fixed") == 0 && v[0] == '\0')
        m->fixed_set = false;
    else if (strcmp(k, "fixed") == 0) {
        meshcore_geo_point_t p;
        if (!meshcore_geo_parse(v, &p))
            return false;
        m->fixed_set = true;
        m->fixed = p;
    } else
        return false;
    return true;
}

size_t meshcore_map_config_compose_file(const meshcore_map_config_t *config, char *out, size_t size)
{
    static const char head[] = MESHCORE_MAP_CONFIG_MAGIC "\n# Réglages de Options > Carte. Aucune clé API dans ce fichier.\n";
    if (out == NULL || size <= sizeof(head))
        return 0;
    memcpy(out, head, sizeof(head));
    size_t n = meshcore_map_config_write(config, out + sizeof(head) - 1, size - (sizeof(head) - 1));
    if (n == 0) {
        out[0] = '\0';
        return 0;
    }
    return sizeof(head) - 1 + n;
}

bool meshcore_map_config_parse_file(const char *text, meshcore_map_config_t *config)
{
    if (text == NULL || config == NULL || strncmp(text, MESHCORE_MAP_CONFIG_MAGIC, strlen(MESHCORE_MAP_CONFIG_MAGIC)) != 0 ||
        strlen(text) > MESHCORE_MAP_CONFIG_FILE_MAX)
        return false;
    while (*text != '\0') {
        size_t len = strcspn(text, "\r\n");
        char line[160];
        if (len < sizeof(line) && text[0] != '#') {
            memcpy(line, text, len);
            line[len] = '\0';
            char *eq = strchr(line, '=');
            if (eq != NULL) {
                *eq = '\0';
                (void)meshcore_map_config_set(config, line, eq + 1);
            }
        }
        text += len;
        text += strspn(text, "\r\n");
    }
    meshcore_map_config_sanitize(config);
    return true;
}
