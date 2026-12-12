#ifndef MESHCORE_GEO_H
#define MESHCORE_GEO_H
/* Positions on the map: Web Mercator (EPSG:3857), the projection of the
 * OpenStreetMap "slippy map" tiles: at zoom z the world is a square of
 * 256 * 2^z pixels, tile (x, y) covers pixels [256x, 256x+256) and
 * [256y, 256y+256), x eastward from 180° W, y southward from 85.0511° N.
 * World pixel coordinates are doubles, at the given zoom. */
#include <stdbool.h>
#include <stdint.h>

#define MESHCORE_GEO_TILE_SIZE 256
#define MESHCORE_GEO_MIN_ZOOM 2
#define MESHCORE_GEO_MAX_ZOOM 19
#define MESHCORE_GEO_MAX_LATITUDE 85.0511287798 /* Mercator square */

typedef struct {
    double latitude, longitude; /* degrees, WGS84 */
} meshcore_geo_point_t;

/* False for a latitude outside ±90 or a longitude outside ±180; latitudes
 * beyond the Mercator square are clamped to it. */
bool meshcore_geo_to_pixel(meshcore_geo_point_t point, unsigned int zoom, double *x, double *y);
/* Inverse; the pixel wraps around in x and is clamped in y. */
meshcore_geo_point_t meshcore_geo_from_pixel(double x, double y, unsigned int zoom);
/* Great-circle distance (metres, mean Earth radius) and initial bearing
 * (degrees from true north, clockwise, 0..360) from a to b (0.9.0, the
 * radar). False when a point is outside ±90/±180. */
bool meshcore_geo_distance(meshcore_geo_point_t a, meshcore_geo_point_t b, double *metres, double *bearing);
/* World size in pixels at that zoom. */
double meshcore_geo_world_size(unsigned int zoom);
/* Ground metres per pixel at that latitude and zoom. */
double meshcore_geo_metres_per_pixel(double latitude, unsigned int zoom);
bool meshcore_geo_valid(meshcore_geo_point_t point);

/* Default map centre when there is neither a GPS fix nor a position set in
 * Options: the capital of the country of the interface language (ISO 639-1
 * code: "fr" Paris, "en" London, "de" Berlin, "es" Madrid, "it" Rome, "pt"
 * Lisbon, "nl" Amsterdam...). Unknown or NULL: Paris. Only a view: this
 * position is never announced on the mesh. name gets the city. */
meshcore_geo_point_t meshcore_geo_capital(const char *language, const char **name);

/* "48.8566 N  2.3522 E": 4 decimals, about 10 m. */
#define MESHCORE_GEO_TEXT_SIZE 32U
void meshcore_geo_format(meshcore_geo_point_t point, char output[MESHCORE_GEO_TEXT_SIZE]);
/* "44.49850 N, 0.16600 E": 5 decimals (about 1 m), what COPIER puts in
 * the clipboard and meshcore_geo_parse() reads back. */
void meshcore_geo_format_copy(meshcore_geo_point_t point, char output[MESHCORE_GEO_TEXT_SIZE]);
/* Coordinates typed or pasted by hand, latitude first unless the letters
 * say otherwise: "44.49850 N, 0.16600 E", "44.4985, 0.166", "44.4985 0.166",
 * "44,4985; 0,166", "44,4985 0,166", "44.4985N 0.166E", "N 44.4985 E 0.166",
 * "33.5 S 70.25 W" (S, W or O for the south and the west), "°" allowed.
 * False for anything else, or outside the Mercator square. */
bool meshcore_geo_parse(const char *text, meshcore_geo_point_t *out);
#endif
