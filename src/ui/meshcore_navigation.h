#ifndef MESHCORE_NAVIGATION_H
#define MESHCORE_NAVIGATION_H

/* Automatic MeshCore actions (advert position, automatic advert): checked this often. */
#define MESHCORE_NAVIGATION_MESH_MS 1000U
#include "lvgl/lvgl.h"
#include "app/meshcore_model.h"

enum {
    MESHCORE_TAB_HOME,
    MESHCORE_TAB_MESSAGES,
    MESHCORE_TAB_CONTACTS,
    MESHCORE_TAB_MAP,
    MESHCORE_TAB_SETTINGS,
    MESHCORE_TAB_COUNT
};

/* Create a native LVGL tabview on the LVGL thread after display initialization.
 * Parent must be live and non-NULL. Returns NULL on failure.
 * Parent owns the entire tree, including LVGL's navigation callbacks.
 * A borrowed home pointer is cleared on deletion; user_data is reserved.
 * Use lv_tabview_* with this object for programmatic navigation; indices must
 * be less than MESHCORE_TAB_COUNT. */
lv_obj_t * meshcore_navigation_create(lv_obj_t * parent);
bool meshcore_navigation_select(lv_obj_t * navigation, unsigned int index);
lv_obj_t * meshcore_navigation_get_home(lv_obj_t * navigation);
/* Messages screen handle (see meshcore_messages.h), NULL once deleted. */
lv_obj_t * meshcore_navigation_get_messages(lv_obj_t * navigation);
/* Contacts screen handle (see meshcore_contacts.h), NULL once deleted. */
lv_obj_t * meshcore_navigation_get_contacts(lv_obj_t * navigation);
/* Map of the Carte page (see meshcore_map.h), NULL once deleted. */
lv_obj_t * meshcore_navigation_get_map(lv_obj_t * navigation);
/* Options screen (see meshcore_settings.h), NULL if absent. */
lv_obj_t * meshcore_navigation_get_settings(lv_obj_t * navigation);
/* Shows the model's device status (clock, Wi-Fi, battery) in the top bar.
 * The model is borrowed and must outlive the navigation, or be unbound with
 * NULL first. Without a model, values are shown as unknown. */
bool meshcore_navigation_bind_model(lv_obj_t * navigation, meshcore_model_t * model);
/* 0 (default): the screens follow every model change at once. Otherwise
 * changes are gathered and the screens refreshed once, period_ms after the
 * first one (the Tab5: hundreds of contacts arrive at start-up). */
void meshcore_navigation_set_deferred(lv_obj_t * navigation, uint32_t period_ms);
/* The new message banner (meshcore_notify.h), for tests. */
lv_obj_t * meshcore_navigation_get_notify(lv_obj_t * navigation);
/* Mode icons shown beside the clock (MESHCORE_STATUSBAR_DND | _OFFLINE,
 * 0.9.1): Ne pas déranger and Hors ligne, checked every second. */
unsigned int meshcore_navigation_status_modes(lv_obj_t * navigation);

#endif
