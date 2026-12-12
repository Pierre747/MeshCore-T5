#ifndef MESHCORE_HOME_H
#define MESHCORE_HOME_H

#include "lvgl/lvgl.h"
#include "app/meshcore_model.h"
#include "meshcore_radar.h"
#include "meshcore_map.h"

#define MESHCORE_HOME_TEXT_SIZE 64U

/* Call on the LVGL thread with a live parent. NULL is rejected.
 * Returns a container owned by parent, or NULL on allocation failure.
 * Delete it (or its parent) with lv_obj_delete(). Its borrowed radar pointer
 * is cleared before child deletion. user_data is reserved for this module.
 * Initialize LVGL and a display before calling. Starts paused. */
lv_obj_t * meshcore_home_create(lv_obj_t * parent);
lv_obj_t * meshcore_home_get_radar(lv_obj_t * home);
void meshcore_home_set_active(lv_obj_t * home, bool active);

/* Network panel of the dashboard: nodes heard in the last hour (with
 * repeaters), last signal received, unread messages and this node's last
 * advert. NULL or a model without time shows "—". */
void meshcore_home_update(lv_obj_t *home, const meshcore_model_t *model);
/* The last advert row has an ANNONCER shortcut: a zero-hop advert of this
 * node (flood is offered by ADVERTISE in Contacts). It needs a writable
 * model, borrowed until NULL is bound; disabled without one. */
bool meshcore_home_bind_model(lv_obj_t *home, meshcore_model_t *model);
/* SITREP radar: after an advert sent or a discovery completed, the nodes
 * heard most recently become radar contacts ("RPT-4021" / "RELAIS CRÊTE").
 * Tag of one node, also used by tests. */
void meshcore_home_radar_contact(const meshcore_node_t *node, meshcore_radar_contact_t *output);
/* Texts of the four rows, also used by tests. */
void meshcore_home_network_texts(const meshcore_model_t *model, char output[4][MESHCORE_HOME_TEXT_SIZE]);
/* "à l'instant", "il y a 7 min", "il y a 3 h", "il y a 2 j". */
void meshcore_home_format_age(uint32_t age_ms, char output[MESHCORE_HOME_TEXT_SIZE]);
/* The radar at real positions (0.9.0): the 12 nodes heard most recently,
 * each at its bearing and distance from own (GPS or fixed position) when
 * it announces its position, else on the edge; range: the outer ring
 * ("500 M" .. "500 KM"), note: what is missing. own NULL or unusable: every
 * node on the edge. Exposed for tests. */
#define MESHCORE_HOME_PLOT_EVERY_MS 5000U
void meshcore_home_plot(const meshcore_model_t *model, const meshcore_map_position_t *own, meshcore_radar_plot_t *plots,
                        size_t *count, char range[16], char note[MESHCORE_RADAR_NOTE_SIZE]);
#endif
