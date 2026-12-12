#include "meshcore_geo.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define GEO_PI 3.14159265358979323846
#define EARTH_CIRCUMFERENCE 40075016.686 /* metres, equator, WGS84 */

double meshcore_geo_world_size(unsigned int zoom)
{
    return MESHCORE_GEO_TILE_SIZE * ldexp(1.0, (int)zoom);
}

bool meshcore_geo_valid(meshcore_geo_point_t p)
{
    return isfinite(p.latitude) && isfinite(p.longitude) && p.latitude >= -90.0 && p.latitude <= 90.0 &&
           p.longitude >= -180.0 && p.longitude <= 180.0;
}

bool meshcore_geo_to_pixel(meshcore_geo_point_t p, unsigned int zoom, double *x, double *y)
{
    if (!meshcore_geo_valid(p) || x == NULL || y == NULL)
        return false;
    double lat = p.latitude;
    if (lat > MESHCORE_GEO_MAX_LATITUDE)
        lat = MESHCORE_GEO_MAX_LATITUDE;
    if (lat < -MESHCORE_GEO_MAX_LATITUDE)
        lat = -MESHCORE_GEO_MAX_LATITUDE;
    double size = meshcore_geo_world_size(zoom), s = sin(lat * GEO_PI / 180.0);
    *x = (p.longitude + 180.0) / 360.0 * size;
    *y = (0.5 - log((1.0 + s) / (1.0 - s)) / (4.0 * GEO_PI)) * size;
    return true;
}

meshcore_geo_point_t meshcore_geo_from_pixel(double x, double y, unsigned int zoom)
{
    double size = meshcore_geo_world_size(zoom);
    x = fmod(x, size);
    if (x < 0)
        x += size;
    if (y < 0)
        y = 0;
    if (y > size)
        y = size;
    meshcore_geo_point_t p;
    p.longitude = x / size * 360.0 - 180.0;
    p.latitude = atan(sinh(GEO_PI * (1.0 - 2.0 * y / size))) * 180.0 / GEO_PI;
    return p;
}

double meshcore_geo_metres_per_pixel(double latitude, unsigned int zoom)
{
    return EARTH_CIRCUMFERENCE * cos(latitude * GEO_PI / 180.0) / meshcore_geo_world_size(zoom);
}

meshcore_geo_point_t meshcore_geo_capital(const char *language, const char **name)
{
    static const struct {
        const char *code, *city;
        double latitude, longitude;
    } capitals[] = {
        {"fr", "Paris", 48.8566, 2.3522},      {"en", "London", 51.5072, -0.1276},
        {"de", "Berlin", 52.5200, 13.4050},    {"es", "Madrid", 40.4168, -3.7038},
        {"it", "Roma", 41.9028, 12.4964},      {"pt", "Lisboa", 38.7223, -9.1393},
        {"nl", "Amsterdam", 52.3676, 4.9041},  {"pl", "Warszawa", 52.2297, 21.0122},
        {"cs", "Praha", 50.0755, 14.4378},     {"sv", "Stockholm", 59.3293, 18.0686},
        {"da", "København", 55.6761, 12.5683}, {"fi", "Helsinki", 60.1699, 24.9384},
        {"no", "Oslo", 59.9139, 10.7522},      {"nb", "Oslo", 59.9139, 10.7522},
        {"el", "Athína", 37.9838, 23.7275},    {"hu", "Budapest", 47.4979, 19.0402},
        {"ro", "București", 44.4268, 26.1025}, {"uk", "Kyiv", 50.4501, 30.5234},
        {"ja", "Tōkyō", 35.6762, 139.6503},
    };
    size_t chosen = 0; /* Paris */
    for (size_t i = 0; language != NULL && i < sizeof(capitals) / sizeof(capitals[0]); ++i)
        if (strncmp(language, capitals[i].code, 2) == 0 && (language[2] == '\0' || language[2] == '-' ||
                                                           language[2] == '_'))
            chosen = i;
    if (name != NULL)
        *name = capitals[chosen].city;
    meshcore_geo_point_t p = {capitals[chosen].latitude, capitals[chosen].longitude};
    return p;
}

void meshcore_geo_format(meshcore_geo_point_t p, char out[MESHCORE_GEO_TEXT_SIZE])
{
    if (!meshcore_geo_valid(p)) {
        snprintf(out, MESHCORE_GEO_TEXT_SIZE, "—");
        return;
    }
    snprintf(out, MESHCORE_GEO_TEXT_SIZE, "%.4f %c  %.4f %c", fabs(p.latitude), p.latitude < 0 ? 'S' : 'N',
             fabs(p.longitude), p.longitude < 0 ? 'W' : 'E');
}

void meshcore_geo_format_copy(meshcore_geo_point_t p, char out[MESHCORE_GEO_TEXT_SIZE])
{
    if (!meshcore_geo_valid(p)) {
        snprintf(out, MESHCORE_GEO_TEXT_SIZE, "—");
        return;
    }
    snprintf(out, MESHCORE_GEO_TEXT_SIZE, "%.5f %c, %.5f %c", fabs(p.latitude), p.latitude < 0 ? 'S' : 'N',
             fabs(p.longitude), p.longitude < 0 ? 'W' : 'E');
}

typedef struct {
    double value;
    char hemisphere; /* 'N', 'S', 'E', 'W' or 0 */
    bool sign;       /* written with + or - */
} geo_item_t;

static bool is_hemisphere(char c) { return c == 'N' || c == 'S' || c == 'E' || c == 'W' || c == 'O'; }

bool meshcore_geo_parse(const char *text, meshcore_geo_point_t *out)
{
    if (text == NULL || out == NULL || strlen(text) >= 96)
        return false;
    char buf[96];
    size_t n = 0;
    for (const unsigned char *u = (const unsigned char *)text; *u != '\0'; ++u) {
        if (u[0] == 0xC2 && u[1] == 0xB0) { /* ° */
            buf[n++] = ' ';
            ++u;
            continue;
        }
        if (*u >= 0x80 || (*u < 0x20 && *u != '\t' && *u != '\n' && *u != '\r'))
            return false;
        buf[n++] = (char)toupper(*u);
    }
    buf[n] = '\0';
    bool dot = strchr(buf, '.') != NULL, semicolon = strchr(buf, ';') != NULL, comma_decimal = false;
    if (semicolon) {
        comma_decimal = !dot;
    } else if (!dot) { /* "48,85 2,35": two blank-separated numbers, each with its comma */
        unsigned int groups = 0;
        bool in_group = false;
        for (const char *p = buf; *p != '\0'; ++p) {
            bool blank = *p == ' ' || *p == '\t' || *p == '\n' || *p == '\r';
            if (!blank && !in_group && (isdigit((unsigned char)*p) || *p == '-' || *p == '+'))
                ++groups;
            in_group = !blank;
        }
        comma_decimal = groups == 2;
    }
    geo_item_t items[3];
    size_t count = 0;
    char pending = 0;
    bool last_number = false;
    for (const char *p = buf; *p != '\0';) {
        char c = *p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ';' || (c == ',' && !comma_decimal)) {
            ++p;
            continue;
        }
        if (c == ',' && comma_decimal) { /* a comma left after a number: "48,85, 2,35" */
            ++p;
            continue;
        }
        if (is_hemisphere(c) && !isalpha((unsigned char)p[1])) {
            char h = c == 'O' ? 'W' : c;
            if (last_number && count > 0 && items[count - 1].hemisphere == 0 && pending == 0)
                items[count - 1].hemisphere = h;
            else if (pending == 0)
                pending = h;
            else
                return false;
            last_number = false;
            ++p;
            continue;
        }
        if (isdigit((unsigned char)c) || c == '-' || c == '+') {
            char number[32];
            size_t k = 0;
            bool sign = c == '-' || c == '+';
            if (sign)
                number[k++] = *p++;
            size_t digits = 0;
            while (isdigit((unsigned char)*p) && k + 1 < sizeof(number))
                number[k++] = *p++, ++digits;
            if ((*p == '.' || (*p == ',' && comma_decimal)) && isdigit((unsigned char)p[1])) {
                number[k++] = '.';
                ++p;
                while (isdigit((unsigned char)*p) && k + 1 < sizeof(number))
                    number[k++] = *p++, ++digits;
            }
            if (digits == 0 || isdigit((unsigned char)*p) || count == 3)
                return false;
            number[k] = '\0';
            items[count].value = strtod(number, NULL);
            items[count].sign = sign;
            items[count].hemisphere = pending;
            pending = 0;
            ++count;
            last_number = true;
            continue;
        }
        return false;
    }
    if (count != 2 || pending != 0)
        return false;
    /* Which is which: the letters, else latitude first. */
    geo_item_t *lat = &items[0], *lon = &items[1];
    bool h0 = items[0].hemisphere != 0, h1 = items[1].hemisphere != 0;
    if (h0 && h1) {
        bool ns0 = items[0].hemisphere == 'N' || items[0].hemisphere == 'S';
        bool ns1 = items[1].hemisphere == 'N' || items[1].hemisphere == 'S';
        if (ns0 == ns1)
            return false;
        if (ns1) {
            lat = &items[1];
            lon = &items[0];
        }
    } else if ((h0 && items[0].hemisphere != 'N' && items[0].hemisphere != 'S') ||
               (h1 && items[1].hemisphere != 'E' && items[1].hemisphere != 'W')) {
        return false;
    }
    meshcore_geo_point_t g = {lat->value, lon->value};
    if (lat->hemisphere != 0) {
        if (lat->sign && g.latitude < 0)
            return false; /* "-44 S": which one? */
        g.latitude = lat->hemisphere == 'S' ? -fabs(g.latitude) : fabs(g.latitude);
    }
    if (lon->hemisphere != 0) {
        if (lon->sign && g.longitude < 0)
            return false;
        g.longitude = lon->hemisphere == 'W' ? -fabs(g.longitude) : fabs(g.longitude);
    }
    if (!meshcore_geo_valid(g) || fabs(g.latitude) > MESHCORE_GEO_MAX_LATITUDE)
        return false;
    *out = g;
    return true;
}

bool meshcore_geo_distance(meshcore_geo_point_t a, meshcore_geo_point_t b, double *metres, double *bearing)
{
    if (a.latitude < -90.0 || a.latitude > 90.0 || b.latitude < -90.0 || b.latitude > 90.0 || a.longitude < -180.0 ||
        a.longitude > 180.0 || b.longitude < -180.0 || b.longitude > 180.0)
        return false;
    const double r = 6371008.8, rad = 3.14159265358979323846 / 180.0;
    double p1 = a.latitude * rad, p2 = b.latitude * rad, dp = p2 - p1, dl = (b.longitude - a.longitude) * rad;
    double h = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
    if (metres != NULL)
        *metres = 2.0 * r * atan2(sqrt(h), sqrt(h < 1.0 ? 1.0 - h : 0.0));
    if (bearing != NULL) {
        double t = atan2(sin(dl) * cos(p2), cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl)) / rad;
        *bearing = fmod(t + 360.0, 360.0);
    }
    return true;
}
