#ifndef MESHCORE_MAP_CONFIG_H
#define MESHCORE_MAP_CONFIG_H
/* Map settings (Options > Carte) and the small computations behind them:
 * steps of the controls, size texts, download estimates. No LVGL. */
#include "meshcore_geo.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char basemap[48];          /* basemap id; "" = the default one */
    bool auto_cache;           /* keep the tiles seen online (phase 2) */
    unsigned int cache_mib;    /* temporary cache budget */
    bool offline_only;         /* no Internet request at all */
    bool prefetch;             /* GPS prefetch, off by default */
    unsigned int radius_km;    /* prefetch and zone download */
    unsigned int zoom_min, zoom_max;
    /* Position (Options > Carte > POSITION). */
    bool gps_enabled;           /* use the GPS module when there is one (on by default) */
    bool fixed_set;             /* a fixed position was typed */
    meshcore_geo_point_t fixed; /* ... here */
    /* Approximate position from the Internet address (Geoapify, 0.9.2) when
     * there is no better one: map only, never on the mesh. On by default. */
    bool ip_position;
} meshcore_map_config_t;

void meshcore_map_config_defaults(meshcore_map_config_t *config);
/* Clamps every field to its allowed values. */
void meshcore_map_config_sanitize(meshcore_map_config_t *config);

/* The settings as "key=value" lines (basemap=…, auto_cache=…, fixed=…), as
 * in the [map] section of a backup and in core5/config/map.txt; the length,
 * 0 when it does not fit. Never a key or a password: there are none here. */
size_t meshcore_map_config_write(const meshcore_map_config_t *config, char *out, size_t size);
/* One "key=value" line: a known key with a valid value changes config, the
 * rest is ignored (true when something was applied). */
bool meshcore_map_config_set(meshcore_map_config_t *config, const char *key, const char *value);
/* A whole core5/config/map.txt: header line, then the lines above. False
 * when the text is not such a file (config unchanged); otherwise read over
 * config (what is missing keeps its value) and sanitized. */
#define MESHCORE_MAP_CONFIG_MAGIC "# CORE5 carte v1"
#define MESHCORE_MAP_CONFIG_FILE_MAX 1024
size_t meshcore_map_config_compose_file(const meshcore_map_config_t *config, char *out, size_t size);
bool meshcore_map_config_parse_file(const char *text, meshcore_map_config_t *config);

/* Next allowed value in direction dir (−1, +1); the same at a limit. */
unsigned int meshcore_map_cache_step(unsigned int mib, int dir);   /* 128 … 4096 MiB */
unsigned int meshcore_map_radius_step(unsigned int km, int dir);   /* 5, 10, 25, 50 km */

/* "820 Kio", "17 Mio", "1,5 Gio" (binary units, French decimal comma). */
void meshcore_map_format_bytes(uint64_t bytes, char *out, size_t size);
/* "1 234" (thin groups with a plain space). */
void meshcore_map_format_count(uint64_t count, char *out, size_t size);
/* One line: "env. 1 234 tuiles • 17 Mio • 41 % du quota du jour" (no "≈":
 * not in the interface fonts). tiles_per_day
 * 0: no quota part. */
void meshcore_map_format_estimate(uint64_t tiles, uint64_t bytes, unsigned int tiles_per_day, char *out, size_t size);
#endif
