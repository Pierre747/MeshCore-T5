#ifndef MESHCORE_CHROME_H
#define MESHCORE_CHROME_H
#include "lvgl/lvgl.h"
#include "app/meshcore_model.h"
/* Chrome drawn directly on the navigation, preserving tabview children:
 * top bar (brand, status bar) and rail icons. */
typedef struct meshcore_chrome meshcore_chrome_t;
/* Owned by the navigation and freed with it; NULL on failure. */
meshcore_chrome_t *meshcore_chrome_attach(lv_obj_t *navigation);
/* Borrows model (NULL: show unknown values). The owner forwards model
 * changes with meshcore_chrome_refresh(), which redraws the top bar only
 * when its device status changed. */
bool meshcore_chrome_bind_model(meshcore_chrome_t *chrome, const meshcore_model_t *model);
void meshcore_chrome_refresh(meshcore_chrome_t *chrome);
/* Mode icons beside the clock (MESHCORE_STATUSBAR_DND | _OFFLINE, 0.9.1):
 * the top bar is redrawn only when they change. */
void meshcore_chrome_set_modes(meshcore_chrome_t *chrome, unsigned int modes);
unsigned int meshcore_chrome_modes(const meshcore_chrome_t *chrome);
bool meshcore_chrome_style_button(lv_obj_t *button, unsigned int index);
#endif
