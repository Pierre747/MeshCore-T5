#include "meshcore_keyboard.h"
#include "meshcore_emoji.h"
#include "meshcore_field.h"
#include "meshcore_typography.h"
#include <stdio.h>
#include <string.h>

/* Keys with an action. LVGL symbols come from the fallback font. */
#define KEY_SHIFT LV_SYMBOL_UP
#define KEY_BACK LV_SYMBOL_BACKSPACE
#define KEY_HIDE LV_SYMBOL_DOWN
#define KEY_ENTER LV_SYMBOL_NEW_LINE
#define KEY_SPACE "espace"
#define KEY_DIGITS "?123"
#define KEY_LETTERS "abc"
#define KEY_SYMBOLS "#+="
#define MODE_SYMBOLS LV_KEYBOARD_MODE_NUMBER /* the "#+=" page (LVGL's own number map unused) */
#define KEY_EMOJI "\xF0\x9F\x98\x80" /* 😀: the emoji pages */
#define KEY_PREV LV_SYMBOL_LEFT
#define KEY_NEXT LV_SYMBOL_RIGHT
#define EMOJI_ROWS 3
#define EMOJI_COLUMNS 10
#define EMOJI_PAGE (EMOJI_ROWS * EMOJI_COLUMNS)
#define MESHCORE_KEY_PRESSED_BG 0x3B2368
#define MESHCORE_KEY_PRESSED_BORDER 0x9A6BE8
#define MESHCORE_KEY_CAPS_BG 0x7A48D0     /* shift while capitals are locked */
#define MESHCORE_KEY_CAPS_BORDER 0xE0C8FF
#define CAPS_DOUBLE_MS 450 /* two touches of shift this close: capitals locked */

typedef struct {
    lv_obj_t *target;
    meshcore_keyboard_cb_t callback;
    void *user_data;
    meshcore_keyboard_layout_t layout;
    bool upper;
    bool caps;          /* capitals locked: shift touched twice quickly */
    uint32_t shift_at;  /* when shift was last touched */
    bool emoji_mode;
    unsigned int emoji_page;
    /* Map of the emoji page shown (LV_KEYBOARD_MODE_SPECIAL): its emoji,
     * three line breaks, the bottom row and the end mark. */
    const char *emoji_map[EMOJI_PAGE + EMOJI_ROWS + 8];
    lv_buttonmatrix_ctrl_t emoji_ctrl[EMOJI_PAGE + 7];
    char page_label[24];
    /* Docked (wide layout): the keyboard is a child of the screen, across
     * its whole bottom; the placeholder keeps its room
     * in the owner's layout, under the part of the keyboard that covers the
     * owner. NULL on the compact layout: the keyboard is in its parent. */
    lv_obj_t *placeholder;
    /* Docked and shown: checks the owner is still on screen (it can be
     * hidden or scrolled away without telling the keyboard). */
    lv_timer_t *watch;
} keyboard_t;

/* AZERTY maps: lower case, one capital, digits and accents; hexadecimal. */
static const char *const map_lower[] = {
    "a", "z", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "q", "s", "d", "f", "g", "h", "j", "k", "l", "m", "\n",
    KEY_SHIFT, "w", "x", "c", "v", "b", "n", "é", "’", KEY_BACK, "\n",
    KEY_HIDE, KEY_DIGITS, KEY_EMOJI, ",", KEY_SPACE, ".", "?", KEY_ENTER, ""};
static const char *const map_upper[] = {
    "A", "Z", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "Q", "S", "D", "F", "G", "H", "J", "K", "L", "M", "\n",
    KEY_SHIFT, "W", "X", "C", "V", "B", "N", "É", "’", KEY_BACK, "\n",
    KEY_HIDE, KEY_DIGITS, KEY_EMOJI, ",", KEY_SPACE, ".", "?", KEY_ENTER, ""};
/* QWERTY and QWERTZ: same rows and widths as AZERTY (é moves to the
 * middle row, m to the bottom one). */
static const char *const qwerty_lower[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "é", "\n",
    KEY_SHIFT, "z", "x", "c", "v", "b", "n", "m", "’", KEY_BACK, "\n",
    KEY_HIDE, KEY_DIGITS, KEY_EMOJI, ",", KEY_SPACE, ".", "?", KEY_ENTER, ""};
static const char *const qwerty_upper[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "É", "\n",
    KEY_SHIFT, "Z", "X", "C", "V", "B", "N", "M", "’", KEY_BACK, "\n",
    KEY_HIDE, KEY_DIGITS, KEY_EMOJI, ",", KEY_SPACE, ".", "?", KEY_ENTER, ""};
static const char *const qwertz_lower[] = {
    "q", "w", "e", "r", "t", "z", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "é", "\n",
    KEY_SHIFT, "y", "x", "c", "v", "b", "n", "m", "’", KEY_BACK, "\n",
    KEY_HIDE, KEY_DIGITS, KEY_EMOJI, ",", KEY_SPACE, ".", "?", KEY_ENTER, ""};
static const char *const qwertz_upper[] = {
    "Q", "W", "E", "R", "T", "Z", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "É", "\n",
    KEY_SHIFT, "Y", "X", "C", "V", "B", "N", "M", "’", KEY_BACK, "\n",
    KEY_HIDE, KEY_DIGITS, KEY_EMOJI, ",", KEY_SPACE, ".", "?", KEY_ENTER, ""};
static meshcore_layout_t letters = MESHCORE_LAYOUT_AZERTY;

static const char *const *lower_map(void)
{
    return letters == MESHCORE_LAYOUT_QWERTY ? qwerty_lower : letters == MESHCORE_LAYOUT_QWERTZ ? qwertz_lower : map_lower;
}
static const char *const *upper_map(void)
{
    return letters == MESHCORE_LAYOUT_QWERTY ? qwerty_upper : letters == MESHCORE_LAYOUT_QWERTZ ? qwertz_upper : map_upper;
}

static const char *const map_digits[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "à", "â", "ç", "è", "ê", "ë", "î", "ï", "ô", "ù", "\n",
    KEY_SYMBOLS, "!", "@", "#", "€", "&", "-", "_", "(", ")", KEY_BACK, "\n",
    KEY_HIDE, KEY_LETTERS, ":", KEY_SPACE, "/", "«", "»", KEY_ENTER, ""};
/* "#+=": every ASCII sign missing from the letters and "?123" (API keys,
 * passwords, addresses: _ [ ] { } < > | \ ^ ~ = * % $ ' " ; `), then a few
 * typographic ones the fonts have (° § ± … • · “ ” –). The ' here is the
 * plain ASCII one; the letters keep the typographic ’. */
static const char *const map_symbols[] = {
    "[", "]", "{", "}", "<", ">", "|", "\\", "^", "~", "\n",
    "_", "=", "+", "*", "%", "$", "'", "\"", ";", "`", "\n",
    KEY_DIGITS, "°", "§", "±", "…", "•", "·", "“", "”", "–", KEY_BACK, "\n",
    KEY_HIDE, KEY_LETTERS, ":", KEY_SPACE, ".", "-", "@", KEY_ENTER, ""};
static const char *const map_hex[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "a", "b", "c", "d", "e", "f", KEY_BACK, "\n",
    KEY_HIDE, KEY_ENTER, ""};
#define N LV_BUTTONMATRIX_CTRL_NO_REPEAT
#define A (LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CHECKED) /* action key style */
#define W(width, flags) ((lv_buttonmatrix_ctrl_t)((width) | (flags)))
static const lv_buttonmatrix_ctrl_t ctrl_letters[] = {
    N, N, N, N, N, N, N, N, N, N,
    N, N, N, N, N, N, N, N, N, N,
    W(3, A), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N),
    W(3, LV_BUTTONMATRIX_CTRL_CHECKED), /* backspace repeats */
    W(2, A), W(2, A), W(2, A), W(1, N), W(5, N), W(1, N), W(1, N), W(3, A)};
/* Same rows, the emoji key hidden (passwords, keys). */
static const lv_buttonmatrix_ctrl_t ctrl_letters_plain[] = {
    N, N, N, N, N, N, N, N, N, N,
    N, N, N, N, N, N, N, N, N, N,
    W(3, A), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N),
    W(3, LV_BUTTONMATRIX_CTRL_CHECKED),
    W(2, A), W(2, A), W(1, LV_BUTTONMATRIX_CTRL_HIDDEN | LV_BUTTONMATRIX_CTRL_DISABLED), W(1, N), W(6, N), W(1, N),
    W(1, N), W(3, A)};
/* "?123" and "#+=": same widths; the page key ("#+=", "?123") in front of
 * the third row. */
static const lv_buttonmatrix_ctrl_t ctrl_digits[] = {
    N, N, N, N, N, N, N, N, N, N,
    N, N, N, N, N, N, N, N, N, N,
    W(3, A), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N),
    W(3, LV_BUTTONMATRIX_CTRL_CHECKED),
    W(2, A), W(2, A), W(1, N), W(6, N), W(1, N), W(1, N), W(1, N), W(3, A)};
static const lv_buttonmatrix_ctrl_t ctrl_hex[] = {
    N, N, N, N, N, N, N, N, N, N,
    W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(2, N), W(3, LV_BUTTONMATRIX_CTRL_CHECKED),
    W(1, A), W(1, A)};
#undef N
#undef A
#undef W

static keyboard_t *state(lv_obj_t *keyboard) { return keyboard ? lv_obj_get_user_data(keyboard) : NULL; }

static const lv_buttonmatrix_ctrl_t *letters_ctrl(const keyboard_t *k)
{
    return k->layout == MESHCORE_KEYBOARD_PLAIN ? ctrl_letters_plain : ctrl_letters;
}

/* Emoji page: 3 rows of 10, then hide, abc, previous, "n/N", next,
 * backspace, enter. The map lives in the keyboard's state. */
static void show_emoji(lv_obj_t *kb, keyboard_t *k, unsigned int page)
{
    size_t total = meshcore_emoji_count();
    unsigned int pages = (unsigned int)((total + EMOJI_PAGE - 1) / EMOJI_PAGE);
    if (pages == 0)
        return;
    page %= pages;
    k->emoji_page = page;
    k->emoji_mode = true;
    k->upper = false;
    size_t m = 0, c = 0, first = (size_t)page * EMOJI_PAGE;
    for (size_t i = 0; i < EMOJI_PAGE && first + i < total; ++i) {
        if (i > 0 && i % EMOJI_COLUMNS == 0)
            k->emoji_map[m++] = "\n";
        k->emoji_map[m++] = meshcore_emoji_text(first + i);
        k->emoji_ctrl[c++] = LV_BUTTONMATRIX_CTRL_NO_REPEAT;
    }
    snprintf(k->page_label, sizeof(k->page_label), "%u/%u", page + 1U, pages);
    static const char *const bottom[] = {KEY_HIDE, KEY_LETTERS, KEY_PREV, NULL, KEY_NEXT, KEY_BACK, KEY_ENTER};
    const lv_buttonmatrix_ctrl_t action = LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CHECKED;
    const lv_buttonmatrix_ctrl_t widths[] = {2, 2, 2, 2, 2, 3, 3};
    k->emoji_map[m++] = "\n";
    for (size_t i = 0; i < sizeof(bottom) / sizeof(bottom[0]); ++i) {
        k->emoji_map[m++] = bottom[i] != NULL ? bottom[i] : k->page_label;
        lv_buttonmatrix_ctrl_t flags = i == 3   ? LV_BUTTONMATRIX_CTRL_NO_REPEAT /* page number: types nothing */
                                       : i == 5 ? LV_BUTTONMATRIX_CTRL_CHECKED   /* backspace repeats */
                                                : action;
        k->emoji_ctrl[c++] = (lv_buttonmatrix_ctrl_t)(widths[i] | flags);
    }
    k->emoji_map[m] = "";
    lv_obj_set_style_text_font(kb, meshcore_typography_emoji_keys(), LV_PART_ITEMS);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_SPECIAL, k->emoji_map, k->emoji_ctrl);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_SPECIAL);
}

/* Back from the emoji page: the usual key font. */
static void leave_emoji(lv_obj_t *kb, keyboard_t *k)
{
    if (k->emoji_mode)
        lv_obj_set_style_text_font(kb, meshcore_typography_controls(), LV_PART_ITEMS);
    k->emoji_mode = false;
}

static void show_letters(lv_obj_t *kb, keyboard_t *k, bool upper)
{
    leave_emoji(kb, k);
    k->upper = upper;
    if (!upper)
        k->caps = false;
    lv_keyboard_set_mode(kb, upper ? LV_KEYBOARD_MODE_USER_2 : LV_KEYBOARD_MODE_USER_1);
}

/* The pressed key's colours (see meshcore_keyboard_create). */
static void pressed_look(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_current_target(e);
    lv_draw_dsc_t *dsc = lv_event_get_draw_dsc(e);
    if (dsc == NULL || dsc->obj != kb || dsc->part != LV_PART_ITEMS)
        return;
    uint32_t bg, border;
    if (lv_obj_has_state(kb, LV_STATE_PRESSED) && dsc->id1 == lv_buttonmatrix_get_selected_button(kb)) {
        bg = MESHCORE_KEY_PRESSED_BG;
        border = MESHCORE_KEY_PRESSED_BORDER;
    } else {
        /* Capitals locked: the shift key lit (the pressed key wins). */
        keyboard_t *k = lv_obj_get_user_data(kb);
        const char *text = k != NULL && k->caps ? lv_buttonmatrix_get_button_text(kb, dsc->id1) : NULL;
        if (text == NULL || strcmp(text, KEY_SHIFT) != 0)
            return;
        bg = MESHCORE_KEY_CAPS_BG;
        border = MESHCORE_KEY_CAPS_BORDER;
    }
    lv_draw_dsc_type_t type = lv_draw_dsc_get_type(dsc);
    if (type == LV_DRAW_DSC_TYPE_FILL)
        lv_draw_dsc_get_fill_dsc(dsc)->color = lv_color_hex(bg);
    else if (type == LV_DRAW_DSC_TYPE_BORDER)
        lv_draw_dsc_get_border_dsc(dsc)->color = lv_color_hex(border);
}

static void key_pressed(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_current_target(e);
    keyboard_t *k = state(kb);
    uint32_t button = lv_buttonmatrix_get_selected_button(kb);
    const char *key = button == LV_BUTTONMATRIX_BUTTON_NONE ? NULL : lv_buttonmatrix_get_button_text(kb, button);
    if (k == NULL || key == NULL)
        return;
    if (strcmp(key, KEY_EMOJI) == 0 && !k->emoji_mode) {
        show_emoji(kb, k, k->emoji_page);
    } else if (k->emoji_mode && (strcmp(key, KEY_PREV) == 0 || strcmp(key, KEY_NEXT) == 0)) {
        size_t total = meshcore_emoji_count();
        unsigned int pages = (unsigned int)((total + EMOJI_PAGE - 1) / EMOJI_PAGE);
        show_emoji(kb, k, strcmp(key, KEY_NEXT) == 0 ? k->emoji_page + 1U : k->emoji_page + pages - 1U);
    } else if (key == k->page_label) {
        /* the page number: nothing */
    } else if (strcmp(key, KEY_SHIFT) == 0) {
        /* Once: one capital. Twice quickly: capitals locked (shift lit) until
         * shift again; keys and passwords often have runs of capitals. */
        uint32_t now = lv_tick_get();
        if (k->caps) {
            show_letters(kb, k, false);
        } else if (k->upper && lv_tick_diff(now, k->shift_at) <= CAPS_DOUBLE_MS) {
            k->caps = true;
            lv_obj_invalidate(kb); /* the shift key lights up */
        } else {
            show_letters(kb, k, !k->upper);
        }
        k->shift_at = now;
    } else if (strcmp(key, KEY_DIGITS) == 0) {
        k->upper = false;
        k->caps = false;
        leave_emoji(kb, k);
        lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_3);
    } else if (strcmp(key, KEY_SYMBOLS) == 0) {
        lv_keyboard_set_mode(kb, MODE_SYMBOLS);
    } else if (strcmp(key, KEY_LETTERS) == 0) {
        show_letters(kb, k, false);
    } else if (strcmp(key, KEY_BACK) == 0) {
        if (k->target != NULL && !meshcore_field_erase_selection(k->target))
            lv_textarea_delete_char(k->target);
    } else if (strcmp(key, KEY_HIDE) == 0 || strcmp(key, KEY_ENTER) == 0) {
        /* The owner may delete or retarget the keyboard: nothing after this. */
        if (k->callback != NULL)
            k->callback(kb, strcmp(key, KEY_HIDE) == 0 ? MESHCORE_KEYBOARD_HIDE : MESHCORE_KEYBOARD_ENTER,
                        k->user_data);
    } else {
        if (k->target != NULL)
            lv_textarea_add_text(k->target, strcmp(key, KEY_SPACE) == 0 ? " " : key);
        if (k->upper && !k->caps) /* one capital, then back to lower case */
            show_letters(kb, k, false);
    }
}

static void keyboard_deleted(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_current_target(e);
    if (lv_event_get_target(e) != kb)
        return;
    keyboard_t *k = lv_obj_get_user_data(kb);
    lv_obj_set_user_data(kb, NULL);
    if (k != NULL && k->watch != NULL) {
        lv_timer_delete(k->watch);
        k->watch = NULL;
    }
    if (k != NULL && k->placeholder != NULL) { /* deleted first: its room goes too */
        lv_obj_t *placeholder = k->placeholder;
        k->placeholder = NULL;
        lv_obj_set_user_data(placeholder, NULL);
        lv_obj_delete(placeholder);
    }
    lv_free(k);
}

/* The owner is being deleted (with the placeholder): the docked keyboard,
 * which is not its child, goes with it. */
static void placeholder_deleted(lv_event_t *e)
{
    lv_obj_t *placeholder = lv_event_get_current_target(e);
    lv_obj_t *kb = lv_obj_get_user_data(placeholder);
    if (lv_event_get_target(e) != placeholder || kb == NULL)
        return;
    keyboard_t *k = state(kb);
    if (k != NULL)
        k->placeholder = NULL;
    lv_obj_delete(kb);
}

lv_obj_t *meshcore_keyboard_create(lv_obj_t *parent, bool compact, meshcore_keyboard_cb_t callback, void *user_data)
{
    keyboard_t *k = lv_zalloc(sizeof(*k));
    if (k == NULL)
        return NULL;
    /* Docked: last child of the screen, over the pages and their sheets but
     * under the confirmations of the top layer. */
    lv_obj_t *top = compact || parent == NULL ? NULL : lv_obj_get_screen(parent);
    lv_obj_t *kb = lv_keyboard_create(top != NULL ? top : parent);
    if (kb == NULL) {
        lv_free(k);
        return NULL;
    }
    lv_obj_set_user_data(kb, k);
    if (lv_obj_add_event_cb(kb, keyboard_deleted, LV_EVENT_DELETE, NULL) == NULL) {
        lv_free(k);
        lv_obj_set_user_data(kb, NULL);
        lv_obj_delete(kb);
        return NULL;
    }
    k->callback = callback;
    k->user_data = user_data;
    /* Keys are handled here: one-shot capital, layouts, hide and enter. */
    lv_obj_remove_event_cb(kb, lv_keyboard_def_event_cb);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_1, lower_map(), letters_ctrl(k));
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_2, upper_map(), letters_ctrl(k));
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_3, map_digits, ctrl_digits);
    lv_keyboard_set_map(kb, MODE_SYMBOLS, map_symbols, ctrl_digits);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_4, map_hex, ctrl_hex);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_1);
    if (top != NULL) {
        lv_display_t *d = lv_obj_get_display(top);
        lv_obj_set_size(kb, lv_pct(100), meshcore_keyboard_docked_height(d ? lv_display_get_vertical_resolution(d) : 720));
        lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
        k->placeholder = lv_obj_create(parent);
        if (k->placeholder == NULL) {
            lv_obj_delete(kb); /* frees k */
            return NULL;
        }
        lv_obj_remove_style_all(k->placeholder);
        lv_obj_set_size(k->placeholder, lv_pct(100), 0);
        lv_obj_set_clickable(k->placeholder, false);
        lv_obj_set_scrollable(k->placeholder, false);
        lv_obj_set_hidden(k->placeholder, true);
        lv_obj_set_user_data(k->placeholder, kb);
        if (lv_obj_add_event_cb(k->placeholder, placeholder_deleted, LV_EVENT_DELETE, NULL) == NULL) {
            lv_obj_delete(kb); /* frees k and the placeholder */
            return NULL;
        }
    } else {
        lv_obj_set_size(kb, lv_pct(100), compact ? 150 : 236);
    }
    lv_obj_set_style_bg_color(kb, lv_color_hex(0x0A0812), 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(kb, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(kb, 1, 0);
    lv_obj_set_style_border_color(kb, lv_color_hex(0x2F2540), 0);
    lv_obj_set_style_radius(kb, 0, 0);
    lv_obj_set_style_pad_all(kb, compact ? 4 : 10, 0);
    lv_obj_set_style_pad_gap(kb, compact ? 4 : 8, 0);
    lv_obj_set_style_text_font(kb, meshcore_typography_controls(), LV_PART_ITEMS);
    lv_obj_set_style_text_color(kb, lv_color_hex(0xECE4FB), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, lv_color_hex(0x1A1326), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_border_color(kb, lv_color_hex(0x3A2D52), LV_PART_ITEMS);
    lv_obj_set_style_border_width(kb, 1, LV_PART_ITEMS);
    lv_obj_set_style_radius(kb, 8, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, lv_color_hex(0x2A1C40), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(kb, lv_color_hex(0xD9C4FF), LV_PART_ITEMS | LV_STATE_CHECKED);
    /* No style for the pressed state, theme's included: with one, every press
     * and release changed the style of the whole keyboard, and LVGL redrew all
     * of it (1280x320, 150 ms a frame on the Tab5 in 0.6.4: the lag and the
     * missed keys). The pressed key is coloured while it is drawn instead, and
     * LVGL redraws that key only. */
    lv_obj_remove_style(kb, NULL, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_send_draw_dsc_events(kb, true);
    if (lv_obj_add_event_cb(kb, pressed_look, LV_EVENT_DRAW_DSC_BEGIN, NULL) == NULL) {
        lv_obj_delete(kb); /* frees k */
        return NULL;
    }
    lv_obj_set_hidden(kb, true);
    if (lv_obj_add_event_cb(kb, key_pressed, LV_EVENT_VALUE_CHANGED, NULL) == NULL) {
        lv_obj_delete(kb); /* frees k */
        return NULL;
    }
    return kb;
}

void meshcore_keyboard_set_target(lv_obj_t *keyboard, lv_obj_t *textarea)
{
    keyboard_t *k = state(keyboard);
    if (k != NULL)
        k->target = textarea;
    meshcore_keyboard_focus(textarea);
}

void meshcore_keyboard_focus(lv_obj_t *textarea)
{
    /* The computer's keyboard (simulator) types where the on-screen one does. */
    lv_group_t *group = textarea ? lv_obj_get_group(textarea) : NULL;
    if (group != NULL && lv_group_get_focused(group) != textarea)
        lv_group_focus_obj(textarea);
}

lv_obj_t *meshcore_keyboard_target(lv_obj_t *keyboard)
{
    keyboard_t *k = state(keyboard);
    return k ? k->target : NULL;
}

void meshcore_keyboard_set_layout(lv_obj_t *keyboard, meshcore_keyboard_layout_t layout)
{
    keyboard_t *k = state(keyboard);
    if (k == NULL)
        return;
    k->layout = layout;
    k->upper = false;
    leave_emoji(keyboard, k);
    /* The letters of Options > Affichage, taken each time a keyboard opens. */
    lv_keyboard_set_map(keyboard, LV_KEYBOARD_MODE_USER_1, lower_map(), letters_ctrl(k));
    lv_keyboard_set_map(keyboard, LV_KEYBOARD_MODE_USER_2, upper_map(), letters_ctrl(k));
    lv_keyboard_set_mode(keyboard, layout == MESHCORE_KEYBOARD_HEX ? LV_KEYBOARD_MODE_USER_4 : LV_KEYBOARD_MODE_USER_1);
}

void meshcore_keyboard_set_letters(meshcore_layout_t layout)
{
    letters = (unsigned int)layout < MESHCORE_LAYOUT_COUNT ? layout : MESHCORE_LAYOUT_AZERTY;
}

meshcore_layout_t meshcore_keyboard_letters(void) { return letters; }

/* The owner is shown and on screen: no hidden ancestor, inside the display. */
static bool owner_on_screen(lv_obj_t *owner)
{
    for (lv_obj_t *o = owner; o != NULL; o = lv_obj_get_parent(o))
        if (lv_obj_is_hidden(o))
            return false;
    lv_area_t a;
    lv_obj_get_coords(owner, &a);
    lv_display_t *d = lv_obj_get_display(owner);
    return a.x2 >= 0 && a.y2 >= 0 && a.x1 < lv_display_get_horizontal_resolution(d) &&
           a.y1 < lv_display_get_vertical_resolution(d);
}

static void watch_owner(lv_timer_t *timer)
{
    lv_obj_t *kb = lv_timer_get_user_data(timer);
    keyboard_t *k = state(kb);
    if (k != NULL && k->placeholder != NULL && !owner_on_screen(lv_obj_get_parent(k->placeholder)))
        meshcore_keyboard_show(kb, false); /* deletes this timer */
}

void meshcore_keyboard_show(lv_obj_t *keyboard, bool shown)
{
    keyboard_t *k = state(keyboard);
    if (keyboard == NULL)
        return;
    if (k != NULL && k->placeholder != NULL) {
        /* Room for the part of the keyboard over the owner: from the
         * keyboard's top edge down to the owner's bottom edge. */
        lv_obj_t *owner = lv_obj_get_parent(k->placeholder);
        lv_area_t a;
        lv_obj_get_coords(owner, &a);
        int32_t screen_h = lv_display_get_vertical_resolution(lv_obj_get_display(keyboard));
        int32_t docked = meshcore_keyboard_docked_height(screen_h);
        int32_t covered = a.y2 + 1 - (screen_h - docked);
        lv_obj_set_height(k->placeholder, LV_CLAMP(0, covered, docked));
        lv_obj_set_hidden(k->placeholder, !shown);
        if (shown)
            lv_obj_move_foreground(keyboard); /* over sheets opened since */
        if (shown && k->watch == NULL)
            k->watch = lv_timer_create(watch_owner, 50, keyboard);
        else if (!shown && k->watch != NULL) {
            lv_timer_delete(k->watch);
            k->watch = NULL;
        }
    }
    lv_obj_set_hidden(keyboard, !shown);
}

bool meshcore_keyboard_shown(lv_obj_t *keyboard)
{
    return keyboard != NULL && !lv_obj_is_hidden(keyboard);
}

bool meshcore_keyboard_docked(lv_obj_t *keyboard)
{
    keyboard_t *k = state(keyboard);
    return k != NULL && k->placeholder != NULL;
}

/* The keyboard of root: inside it (compact), or docked, through the
 * placeholder root contains. */
static lv_obj_t *find_in(lv_obj_t *obj)
{
    if (lv_obj_check_type(obj, &lv_keyboard_class))
        return obj;
    for (uint32_t i = 0; i < lv_obj_get_event_count(obj); ++i)
        if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(obj, i)) == placeholder_deleted)
            return lv_obj_get_user_data(obj);
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
        lv_obj_t *found = find_in(lv_obj_get_child(obj, (int32_t)i));
        if (found != NULL)
            return found;
    }
    return NULL;
}

lv_obj_t *meshcore_keyboard_find(lv_obj_t *root)
{
    return root != NULL ? find_in(root) : NULL;
}

int32_t meshcore_keyboard_docked_height(int32_t screen_height)
{
    int32_t h = screen_height * 44 / 100; /* 320 of 720 lines */
    return LV_CLAMP(120, h, MESHCORE_KEYBOARD_DOCKED_HEIGHT);
}
