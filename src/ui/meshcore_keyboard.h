#ifndef MESHCORE_KEYBOARD_H
#define MESHCORE_KEYBOARD_H
/* CORE5 on-screen keyboard (an lv_keyboard with its own maps and keys).
 *   text layout: AZERTY lower case, one-shot capital (shift), then digits,
 *                accents and symbols ("?123" / "abc");
 *   hex layout:  0-9 and a-f, for a channel key.
 * Characters go to the target text area through lv_textarea_add_text(), so
 * its LV_EVENT_INSERT filters (byte limit...) apply. Hide and enter are
 * reported to the owner. The state is freed with the keyboard. */
#include "lvgl/lvgl.h"
#include "app/meshcore_prefs.h"

/* TEXT: letters, digits and the emoji pages; PLAIN: the same without the
 * emoji key (passwords, API keys); HEX: 0-9 a-f. */
typedef enum { MESHCORE_KEYBOARD_TEXT, MESHCORE_KEYBOARD_HEX, MESHCORE_KEYBOARD_PLAIN } meshcore_keyboard_layout_t;
typedef enum { MESHCORE_KEYBOARD_HIDE, MESHCORE_KEYBOARD_ENTER } meshcore_keyboard_action_t;
typedef void (*meshcore_keyboard_cb_t)(lv_obj_t *keyboard, meshcore_keyboard_action_t action, void *user_data);

/* Wide layout: docked across the whole bottom of the screen (the display's
 * top layer), keys about 70 px high, with a placeholder in parent keeping
 * the owner's content above it; deleted with parent. The screen's last
 * child: over the pages and sheets, under the top layer's confirmations. Compact: full width of
 * parent, inside it. Hidden at start; NULL on failure. */
#define MESHCORE_KEYBOARD_DOCKED_HEIGHT 320
/* Docked height on a screen of that many lines (0.9.0, interface scale):
 * 44 %, MESHCORE_KEYBOARD_DOCKED_HEIGHT at most (720 lines). */
int32_t meshcore_keyboard_docked_height(int32_t screen_height);
lv_obj_t *meshcore_keyboard_create(lv_obj_t *parent, bool compact, meshcore_keyboard_cb_t callback, void *user_data);
/* Shows or hides the keyboard (and its room in the owner's layout). */
void meshcore_keyboard_show(lv_obj_t *keyboard, bool shown);
bool meshcore_keyboard_shown(lv_obj_t *keyboard);
/* Docked across the screen's bottom (wide layout): owners leave its place
 * and size alone. */
bool meshcore_keyboard_docked(lv_obj_t *keyboard);
/* The keyboard created with parent root or one of its descendants (docked
 * or not); NULL if none. */
lv_obj_t *meshcore_keyboard_find(lv_obj_t *root);
/* Text area receiving the keys (NULL: none). */
/* Also gives the field the keyboard focus of its group (if it has one), so
 * a physical keyboard types into it too. */
void meshcore_keyboard_set_target(lv_obj_t *keyboard, lv_obj_t *textarea);
lv_obj_t *meshcore_keyboard_target(lv_obj_t *keyboard);
void meshcore_keyboard_set_layout(lv_obj_t *keyboard, meshcore_keyboard_layout_t layout);
/* Letters of every CORE5 keyboard (AZERTY by default, QWERTY, QWERTZ),
 * used from the next meshcore_keyboard_set_layout() of each keyboard. */
void meshcore_keyboard_set_letters(meshcore_layout_t layout);
meshcore_layout_t meshcore_keyboard_letters(void);
/* Keyboard focus of its group for textarea (NULL: nothing). */
void meshcore_keyboard_focus(lv_obj_t *textarea);
#endif
