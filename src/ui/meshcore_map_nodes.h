#ifndef MESHCORE_MAP_NODES_H
#define MESHCORE_MAP_NODES_H
/* MeshCore nodes on the map: the position each node advertised (contacts of
 * the radio, and nodes heard by an advert or a discovery), never estimated.
 *
 * One shape and colour per kind, readable on dark and light tiles (a dark
 * outline): companion = cyan disc, repeater = amber diamond, room = green
 * square, sensor = pink triangle, unknown = grey disc. A node heard but not
 * in the radio's contacts is hollow; one not heard for a day is faded.
 * Names beside the markers, never over another name. */
#include "lvgl/lvgl.h"
#include "app/meshcore_geo.h"
#include "app/meshcore_model.h"
#include <stdbool.h>
#include <stddef.h>

#define MESHCORE_MAP_NODES_MAX 128U        /* markers drawn (and touchable) in one frame */
#define MESHCORE_MAP_NODES_STALE_MS 86400000U /* faded after a day without news */
#define MESHCORE_MAP_NODES_TEXT 192U

typedef struct {
    int32_t x, y;   /* screen centre of the marker */
    uint16_t index; /* meshcore_model_node index */
} meshcore_map_node_spot_t;

/* "COMPAGNON", "RÉPÉTEUR", "ROOM", "CAPTEUR", "NŒUD". */
const char *meshcore_map_node_kind(meshcore_node_type_t type);
uint32_t meshcore_map_node_color(meshcore_node_type_t type);
/* Marker radius in pixels. */
int32_t meshcore_map_node_radius(bool compact);
void meshcore_map_node_marker(lv_layer_t *layer, int32_t x, int32_t y, meshcore_node_type_t type, bool compact,
                              bool pending, bool stale, bool selected);
/* The name beside a marker at x, y, unless it would cover a name already
 * placed (placed[0..*count), kept within max) or leave clip; true if drawn. */
bool meshcore_map_node_label(lv_layer_t *layer, int32_t x, int32_t y, const char *name, bool compact, bool stale,
                             lv_area_t *placed, unsigned int *count, unsigned int max, const lv_area_t *clip);
/* The same in two steps (0.9.2): where the name goes and its text (cut with
 * "…"), measured once per view; then drawn in each band LVGL renders. */
#define MESHCORE_MAP_NODES_LABEL_SIZE (MESHCORE_MODEL_NAME_SIZE + 4)
bool meshcore_map_node_label_place(int32_t x, int32_t y, const char *name, bool compact, lv_area_t *placed,
                                   unsigned int *count, unsigned int max, const lv_area_t *clip,
                                   char text[MESHCORE_MAP_NODES_LABEL_SIZE], lv_area_t *box);
void meshcore_map_node_label_draw(lv_layer_t *layer, const lv_area_t *box, const char *text, bool compact, bool stale);
/* Great-circle distance in metres. */
double meshcore_map_distance_m(meshcore_geo_point_t a, meshcore_geo_point_t b);
/* "à 850 m", "à 3,2 km", "à 128 km". */
void meshcore_map_distance_text(double metres, char *out, size_t size);
/* The card's line for a node: "Entendu il y a 12 min • à 3,2 km de toi •
 * SNR 7,5 dB • batterie 80 % • pas dans tes contacts" (parts known only). */
void meshcore_map_node_details(const meshcore_node_t *node, bool have_now, uint32_t now_ms,
                               const meshcore_geo_point_t *self, char *out, size_t size);
#endif
