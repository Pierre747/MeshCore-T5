/* Interactions driven by real SDL events, as a mouse or a finger produces
 * them, through the simulator's own input path (simulator_input.c, LVGL's
 * SDL driver): wheel under the pointer, drag, rail, clicks, Escape, typed
 * text, page changes. One configuration per run:
 *     test_interactions <width> <height> <zoom>
 * (1280 720 1 | 0.75 | 0.5, 320 480 1, ...), SDL_VIDEODRIVER=dummy. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include <math.h>
#include "simulator.h"
#include "simulator_input.h"
#include "app/meshcore_keys.h"
#include "app/meshcore_sim.h"
#include "ui/meshcore_clipboard.h"
#include "ui/meshcore_contacts.h"
#include "ui/meshcore_device.h"
#include "ui/meshcore_field.h"
#include "ui/meshcore_input.h"
#include "ui/meshcore_map.h"
#include "ui/meshcore_map_settings.h"
#include "ui/meshcore_messages.h"
#include "ui/meshcore_navigation.h"
#include "ui/meshcore_overlay.h"
#include "ui/meshcore_settings.h"
#include "ui/meshcore_ui_common.h"
#include "ui/meshcore_workspace.h"

#define CHECK(expr) do { if(!(expr)) { \
    fprintf(stderr, "%s:%d: %s [%s]\n", __FILE__, __LINE__, #expr, config); \
    exit(EXIT_FAILURE); \
} } while(0)

static char config[48];
static uint32_t tick;
static uint32_t clock_now(void) { return tick; }
static meshcore_model_t model;
static meshcore_sim_t sim;
static lv_display_t *display;
static lv_obj_t *nav;
static Uint32 window;
static float zoom;

static void pump(unsigned int frames)
{
    for (unsigned int i = 0; i < frames; ++i) {
        meshcore_sim_advance(&sim, 10);
        tick += 10;
        lv_timer_handler();
    }
}

/* ---- SDL events, in window coordinates (logical point times the zoom) ---- */

static int wx(int32_t x) { return (int)((float)x * zoom + 0.5f); }
static int wy(int32_t y) { return (int)((float)y * zoom + 0.5f); }

static void push(SDL_Event *e)
{
    CHECK(SDL_PushEvent(e) >= 0); /* 0: consumed by the simulator filter */
    pump(2);
}

static void move(lv_point_t p)
{
    SDL_Event e;
    memset(&e, 0, sizeof(e)); /* {0} would clear only the first member (GCC 15) */
    e.type = SDL_MOUSEMOTION;
    e.motion.windowID = window;
    e.motion.x = wx(p.x);
    e.motion.y = wy(p.y);
    push(&e);
}

static void button(lv_point_t p, bool down)
{
    SDL_Event e;
    memset(&e, 0, sizeof(e)); /* {0} would clear only the first member (GCC 15) */
    e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    e.button.windowID = window;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.button.x = wx(p.x);
    e.button.y = wy(p.y);
    push(&e);
}

static void wheel(lv_point_t p, int notches)
{
    move(p);
    SDL_Event e;
    memset(&e, 0, sizeof(e)); /* {0} would clear only the first member (GCC 15) */
    e.type = SDL_MOUSEWHEEL;
    e.wheel.windowID = window;
    e.wheel.y = notches;
#if SDL_VERSION_ATLEAST(2, 0, 18)
    e.wheel.preciseY = (float)notches;
#endif
    e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    push(&e);
    pump(3);
}

/* As a real keyboard: the key and its physical position. SDL3 (and SDL2
 * through sdl2-compat, as on Arch and CachyOS) works the key out of the
 * scancode, so an event without one would arrive as SDLK_UNKNOWN. */
static void keysym(SDL_Event *e, SDL_Keycode code, Uint16 mod)
{
    e->key.keysym.sym = code;
    e->key.keysym.scancode = SDL_GetScancodeFromKey(code);
    e->key.keysym.mod = mod;
}

static void key_mod(SDL_Keycode code, Uint16 mod)
{
    SDL_Event e;
    memset(&e, 0, sizeof(e)); /* {0} would clear only the first member (GCC 15) */
    e.type = SDL_KEYDOWN;
    e.key.windowID = window;
    e.key.state = SDL_PRESSED;
    keysym(&e, code, mod);
    push(&e);
    e.type = SDL_KEYUP;
    e.key.state = SDL_RELEASED;
    push(&e);
    pump(3);
}

/* When a shortcut did nothing: what the simulator's filter received, and
 * whether giving it the same event directly works (then the SDL event
 * path is what differs, e.g. SDL3 through sdl2-compat). */
static lv_obj_t *diag_field; /* the field report_shortcut() checks */

static void print_stats(const char *when)
{
    meshcore_simulator_input_stats_t st;
    meshcore_simulator_input_stats(&st);
    fprintf(stderr,
            "  %s: %u keys seen, last sym 0x%x scancode %d mod 0x%x repeat %u; shortcuts %u seen, %u ignored as "
            "repeats; commands %u queued, %u applied, %u without focus\n",
            when, st.keys_seen, (unsigned int)st.last_sym, (int)st.last_scancode, (unsigned int)st.last_mod,
            (unsigned int)st.last_repeat, st.shortcuts_seen, st.shortcuts_repeated, st.commands_queued,
            st.commands_applied, st.commands_unfocused);
}

static void report_shortcut(const char *what, SDL_Keycode code, Uint16 mod, bool (*done)(void))
{
    SDL_version linked;
    SDL_GetVersion(&linked);
    fprintf(stderr, "%s did nothing [%s]. SDL %d.%d.%d (built with %d.%d.%d), video %s.\n", what, config, linked.major,
            linked.minor, linked.patch, SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL,
            SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?");
    fprintf(stderr, "  sent: sym 0x%x scancode %d mod 0x%x; headers: KMOD_CTRL 0x%x SDLK_a 0x%x SDL_KEYDOWN 0x%x\n",
            (unsigned int)code, (int)SDL_GetScancodeFromKey(code), (unsigned int)mod, (unsigned int)KMOD_CTRL,
            (unsigned int)SDLK_a, (unsigned int)SDL_KEYDOWN);
    print_stats("through SDL");
    lv_obj_t *focused = meshcore_field_focused();
    fprintf(stderr, "  focused field: %s\n",
            focused == NULL ? "none" : focused == diag_field ? "the one tested" : "another one");
    SDL_Event e;
    memset(&e, 0, sizeof(e)); /* {0} would clear only the first member (GCC 15) */
    e.type = SDL_KEYDOWN;
    e.key.windowID = window;
    e.key.state = SDL_PRESSED;
    keysym(&e, code, mod);
    meshcore_simulator_input_filter(NULL, &e);
    e.type = SDL_KEYUP;
    e.key.state = SDL_RELEASED;
    meshcore_simulator_input_filter(NULL, &e);
    pump(3);
    print_stats("given directly");
    fprintf(stderr, "  the same event given to the filter directly: %s\n", done() ? "works" : "does nothing either");
}

static void key(SDL_Keycode code)
{
    SDL_Event e;
    memset(&e, 0, sizeof(e)); /* {0} would clear only the first member (GCC 15) */
    e.type = SDL_KEYDOWN;
    e.key.windowID = window;
    e.key.state = SDL_PRESSED;
    keysym(&e, code, KMOD_NONE);
    push(&e);
    e.type = SDL_KEYUP;
    e.key.state = SDL_RELEASED;
    push(&e);
    pump(3);
}

static void type_text(const char *text)
{
    SDL_Event e;
    memset(&e, 0, sizeof(e)); /* {0} would clear only the first member (GCC 15) */
    e.type = SDL_TEXTINPUT;
    e.text.windowID = window;
    snprintf(e.text.text, sizeof(e.text.text), "%s", text);
    push(&e);
    pump(3);
}

static lv_obj_t *find_label(lv_obj_t *root, const char *text)
{
    if (lv_obj_check_type(root, &lv_label_class) && strcmp(lv_label_get_text(root), text) == 0)
        return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = find_label(lv_obj_get_child(root, (int32_t)i), text);
        if (found != NULL)
            return found;
    }
    return NULL;
}

static lv_point_t centre(lv_obj_t *obj)
{
    lv_area_t a;
    lv_obj_update_layout(obj);
    lv_obj_get_coords(obj, &a);
    return (lv_point_t){(a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2};
}

static bool inside(lv_obj_t *obj, lv_obj_t *ancestor)
{
    for (; obj != NULL; obj = lv_obj_get_parent(obj))
        if (obj == ancestor)
            return true;
    return false;
}

/* What a press at p reaches, as LVGL searches it. */
static lv_obj_t *hit(lv_point_t p)
{
    lv_obj_t *layers[] = {lv_display_get_layer_sys(display), lv_display_get_layer_top(display),
                          lv_display_get_screen_active(display)};
    for (size_t i = 0; i < 3; ++i) {
        lv_point_t q = p;
        lv_obj_t *found = lv_indev_search_obj(layers[i], &q);
        if (found != NULL)
            return found;
    }
    return NULL;
}

static int call_line; /* the test line of the last click/reachable, for the report */

/* No invisible object takes the press meant for obj. */
static void reachable_at(lv_obj_t *obj)
{
    lv_obj_t *found = hit(centre(obj));
    if (!inside(found, obj)) {
        lv_point_t p = centre(obj);
        fprintf(stderr, "press at %d,%d reaches %p, not %p (line %d)\n", (int)p.x, (int)p.y, (void *)found, (void *)obj,
                call_line);
    }
    CHECK(inside(found, obj));
}

#define reachable(obj) (call_line = __LINE__, reachable_at(obj))

static void click_at(lv_obj_t *obj)
{
    reachable_at(obj);
    lv_point_t p = centre(obj);
    move(p);
    button(p, true);
    pump(3);
    button(p, false);
    pump(8);
}
#define click(obj) (call_line = __LINE__, click_at(obj))

static void drag(lv_point_t from, lv_point_t to)
{
    move(from);
    button(from, true);
    for (int i = 1; i <= 12; ++i)
        move((lv_point_t){from.x + (to.x - from.x) * i / 12, from.y + (to.y - from.y) * i / 12});
    button(to, false);
    pump(30); /* scroll throw settles */
}

/* ---- The pages ------------------------------------------------------------- */

static lv_obj_t *page(unsigned int tab)
{
    lv_obj_t *workspace = meshcore_navigation_get_home(nav);
    if (tab == MESHCORE_TAB_HOME)
        return workspace;
    /* Workspaces are the only child of each tab page. */
    lv_obj_t *content = lv_tabview_get_content(nav);
    return lv_obj_get_child(lv_obj_get_child(content, (int32_t)tab), 0);
}

static void select_tab(unsigned int tab)
{
    click(lv_tabview_get_tab_button(nav, (int32_t)tab));
    pump(10);
}

/* First visible vertical scroller with overflowing content under root. */
static lv_obj_t *scroller(lv_obj_t *root)
{
    if (lv_obj_is_hidden(root))
        return NULL;
    if (lv_obj_is_scrollable(root) && lv_obj_get_scroll_dir(root) == LV_DIR_VER &&
        lv_obj_get_scroll_top(root) + lv_obj_get_scroll_bottom(root) > 0)
        return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = scroller(lv_obj_get_child(root, (int32_t)i));
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* A point of the scroller clear of its children's buttons: its left
 * padding column, and its middle height. */
static lv_point_t inner(lv_obj_t *obj)
{
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    return (lv_point_t){(a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2};
}

static void nothing_left_open(void)
{
    CHECK(meshcore_overlay_count() == 0);
    CHECK(meshcore_overlay_confirmation(NULL, NULL) == NULL);
}

static void check_nav_reachable(void)
{
    for (unsigned int t = 0; t < MESHCORE_TAB_COUNT; ++t)
        reachable(lv_tabview_get_tab_button(nav, (int32_t)t));
}

/* The navigation never scrolls nor takes the focus from a wheel. */
static void check_nav_still(unsigned int tab)
{
    CHECK(lv_tabview_get_tab_active(nav) == tab);
    CHECK(lv_obj_get_scroll_y(lv_tabview_get_tab_bar(nav)) == 0);
    lv_group_t *g = lv_group_get_default();
    lv_obj_t *focused = g ? lv_group_get_focused(g) : NULL;
    CHECK(focused == NULL || !lv_obj_has_state(focused, LV_STATE_FOCUS_KEY) ||
          !inside(focused, lv_tabview_get_tab_bar(nav)));
}

/* The page shown is the selected one: the stack of pages sits on it. */
static void check_page_shown(unsigned int tab)
{
    lv_area_t content, p;
    lv_obj_get_coords(lv_tabview_get_content(nav), &content);
    lv_obj_get_coords(lv_obj_get_child(lv_tabview_get_content(nav), (int32_t)tab), &p);
    CHECK(p.y1 == content.y1 && p.x1 == content.x1);
}

/* A pressable object shown in the upper half of area, inside root, or NULL. */
static lv_obj_t *button_in(lv_obj_t *root, const lv_area_t *area)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *c = lv_obj_get_child(root, (int32_t)i);
        if (lv_obj_is_hidden(c))
            continue;
        if (lv_obj_is_clickable(c) && !lv_obj_is_scrollable(c) && !lv_obj_has_state(c, LV_STATE_DISABLED)) {
            lv_point_t p = centre(c);
            if (p.y > area->y1 + 10 && p.y < (area->y1 + area->y2) / 2 && p.x > area->x1 && p.x < area->x2 - 20)
                return c;
        }
        lv_obj_t *found = button_in(c, area);
        if (found != NULL)
            return found;
    }
    return NULL;
}

static void test_wheel_and_drag(void)
{
    select_tab(MESHCORE_TAB_SETTINGS);
    check_page_shown(MESHCORE_TAB_SETTINGS);
    /* Every page of Options fits the screen since 0.7.0; Stockage, made
     * longer than the screen, for the scrolling. */
    lv_obj_t *settings = meshcore_navigation_get_settings(nav);
    meshcore_settings_snapshot_t os;
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_STORAGE) && meshcore_settings_snapshot(settings, &os));
    lv_obj_t *filler = lv_obj_create(os.columns[MESHCORE_OPTIONS_STORAGE]);
    lv_obj_remove_style_all(filler);
    lv_obj_set_clickable(filler, false);
    lv_obj_set_size(filler, 10, 1400);
    pump(2);
    lv_obj_t *frame = scroller(page(MESHCORE_TAB_SETTINGS));
    CHECK(frame != NULL);
    CHECK(lv_obj_is_clickable(frame));
    lv_obj_scroll_to_y(frame, 0, LV_ANIM_OFF);
    pump(2);

    /* Wheel over the page: the page scrolls, the navigation does not move. */
    wheel(inner(frame), -2);
    int32_t y = lv_obj_get_scroll_y(frame);
    CHECK(y > 0);
    check_nav_still(MESHCORE_TAB_SETTINGS);
    check_page_shown(MESHCORE_TAB_SETTINGS);
    wheel(inner(frame), 1);
    CHECK(lv_obj_get_scroll_y(frame) < y);
    /* Wheel over the navigation: nothing scrolls, no page changes. */
    y = lv_obj_get_scroll_y(frame);
    wheel(centre(lv_tabview_get_tab_button(nav, MESHCORE_TAB_MAP)), -3);
    CHECK(lv_obj_get_scroll_y(frame) == y);
    check_nav_still(MESHCORE_TAB_SETTINGS);
    check_page_shown(MESHCORE_TAB_SETTINGS);
    /* Wheel over the header of the page (no scroller): nothing moves. */
    lv_area_t f;
    lv_obj_get_coords(frame, &f);
    lv_area_t w;
    lv_obj_get_coords(page(MESHCORE_TAB_SETTINGS), &w);
    if (f.y1 - w.y1 > 30) {
        wheel((lv_point_t){(f.x1 + f.x2) / 2, w.y1 + 10}, -3);
        CHECK(lv_obj_get_scroll_y(frame) == y);
        check_page_shown(MESHCORE_TAB_SETTINGS);
    }

    /* Drag with the left button held, as a finger. */
    lv_obj_scroll_to_y(frame, 0, LV_ANIM_OFF);
    pump(2);
    lv_area_t a;
    lv_obj_get_coords(frame, &a);
    int32_t h = lv_area_get_height(&a);
    lv_point_t low = {(a.x1 + a.x2) / 2, a.y1 + h * 3 / 4}, high = {(a.x1 + a.x2) / 2, a.y1 + h / 4};
    drag(low, high);
    y = lv_obj_get_scroll_y(frame);
    CHECK(y > 0);
    check_page_shown(MESHCORE_TAB_SETTINGS);
    drag(high, low);
    CHECK(lv_obj_get_scroll_y(frame) < y);
    check_nav_still(MESHCORE_TAB_SETTINGS);

    /* A drag starting on a button scrolls and does not press it. */
    lv_obj_scroll_to_y(frame, 0, LV_ANIM_OFF);
    pump(2);
    int32_t y0 = lv_obj_get_scroll_y(frame);
    lv_obj_t *btn = button_in(frame, &a);
    CHECK(btn != NULL);
    lv_point_t on = centre(btn);
    reachable(btn);
    drag(on, (lv_point_t){on.x, on.y - h / 3});
    CHECK(lv_obj_get_scroll_y(frame) > y0);
    nothing_left_open();

    /* The rail: pressed near the bottom, the content follows; back up. */
    lv_obj_scroll_to_y(frame, 0, LV_ANIM_OFF);
    pump(2);
    lv_point_t rail_low = {a.x2 - 4, a.y2 - 6}, rail_high = {a.x2 - 4, a.y1 + 6};
    CHECK(meshcore_ui_rail_hit(frame, rail_low));
    reachable(frame); /* its middle */
    CHECK(inside(hit(rail_low), frame));
    move(rail_low);
    button(rail_low, true);
    pump(3);
    CHECK(meshcore_ui_rail_dragging());
    int32_t bottom = lv_obj_get_scroll_y(frame) + lv_obj_get_scroll_bottom(frame);
    CHECK(lv_obj_get_scroll_bottom(frame) <= 2 && bottom > 0);
    move(rail_high);
    pump(3);
    CHECK(lv_obj_get_scroll_y(frame) <= 2);
    button(rail_high, false);
    pump(3);
    CHECK(!meshcore_ui_rail_dragging());
    nothing_left_open();
    lv_obj_delete(filler);
    CHECK(meshcore_settings_open(settings, -1));
}

/* Options tab on Position et carte: leaving the tab returns Options to its
 * tiles (0.8.2), so the page is opened again each time. */
static void position_page(void)
{
    select_tab(MESHCORE_TAB_SETTINGS);
    lv_obj_t *settings = meshcore_navigation_get_settings(nav);
    CHECK(meshcore_settings_opened(settings) == -1 || meshcore_settings_opened(settings) == MESHCORE_OPTIONS_POSITION);
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_POSITION));
    pump(2);
}

/* Brings obj into its scroller with the wheel, as a user would. */
static void wheel_to(lv_obj_t *frame, lv_obj_t *obj)
{
    lv_area_t a, o;
    if (frame == NULL) { /* the page fits the screen: obj on it, no wheel */
        CHECK(lv_obj_is_visible(obj));
        return;
    }
    for (int guard = 0; guard < 80; ++guard) {
        lv_obj_get_coords(frame, &a);
        lv_obj_get_coords(obj, &o);
        if (o.y1 >= a.y1 && o.y2 <= a.y2)
            return;
        wheel(inner(frame), o.y2 > a.y2 ? -1 : 1);
    }
    CHECK(false);
}

/* A point of the scrim root outside the panel (left of it or above it). */
static lv_point_t beside(lv_obj_t *root, lv_obj_t *panel)
{
    lv_area_t r, p;
    lv_obj_update_layout(root);
    lv_obj_get_coords(root, &r);
    lv_obj_get_coords(panel, &p);
    if (p.x1 - r.x1 >= 8)
        return (lv_point_t){r.x1 + (p.x1 - r.x1) / 2, (p.y1 + p.y2) / 2};
    if (p.y1 - r.y1 >= 4)
        return (lv_point_t){(r.x1 + r.x2) / 2, r.y1 + (p.y1 - r.y1) / 2};
    return (lv_point_t){(r.x1 + r.x2) / 2, r.y2 - (r.y2 - p.y2) / 2};
}

static void test_map_sheet(void)
{
    select_tab(MESHCORE_TAB_SETTINGS);
    CHECK(meshcore_settings_open(meshcore_navigation_get_settings(nav), MESHCORE_OPTIONS_POSITION));
    pump(2);
    lv_obj_t *frame = scroller(page(MESHCORE_TAB_SETTINGS));
    lv_obj_t *section = meshcore_settings_map(meshcore_navigation_get_settings(nav));
    meshcore_map_settings_snapshot_t ms;
    CHECK(meshcore_map_settings_snapshot(section, &ms));
    lv_obj_t *root = lv_obj_get_parent(ms.sheet);

    /* RÉGLER reached with the wheel, then clicked. */
    wheel_to(frame, ms.configure);
    click(ms.configure);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.open);
    CHECK(meshcore_overlay_count() == 1 && meshcore_overlay_top() == root);
    /* The wheel scrolls the sheet, never the page behind it. */
    int32_t behind = lv_obj_get_scroll_y(frame);
    CHECK(lv_obj_get_scroll_top(ms.content) + lv_obj_get_scroll_bottom(ms.content) > 0);
    lv_obj_scroll_to_y(ms.content, 0, LV_ANIM_OFF);
    wheel(centre(ms.content), -2);
    CHECK(lv_obj_get_scroll_y(ms.content) > 0);
    CHECK(lv_obj_get_scroll_y(frame) == behind);
    /* At the end of the sheet the wheel goes no further. */
    wheel(centre(ms.content), -60);
    CHECK(lv_obj_get_scroll_bottom(ms.content) <= 1);
    CHECK(lv_obj_get_scroll_y(frame) == behind);
    /* A drag in the sheet scrolls it too. */
    lv_area_t c;
    lv_obj_get_coords(ms.content, &c);
    int32_t y = lv_obj_get_scroll_y(ms.content);
    drag((lv_point_t){(c.x1 + c.x2) / 2 - 40, c.y1 + lv_area_get_height(&c) / 4},
         (lv_point_t){(c.x1 + c.x2) / 2 - 40, c.y1 + lv_area_get_height(&c) * 3 / 4});
    CHECK(lv_obj_get_scroll_y(ms.content) < y);
    CHECK(lv_obj_get_scroll_y(frame) == behind);

    /* A press outside the panel closes it. */
    lv_point_t out = beside(root, ms.sheet);
    CHECK(hit(out) == root);
    move(out);
    button(out, true);
    pump(2);
    button(out, false);
    pump(5);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.open);
    nothing_left_open();

    /* Escape closes it. */
    click(ms.configure);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.open);
    key(SDLK_ESCAPE);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.open);
    nothing_left_open();
    key(SDLK_ESCAPE); /* nothing open: nothing happens */
    CHECK(lv_tabview_get_tab_active(nav) == MESHCORE_TAB_SETTINGS);

    /* Another page: the sheet closes, nothing of Options stays over it. */
    for (unsigned int t = 0; t < MESHCORE_TAB_COUNT; ++t) {
        if (t == MESHCORE_TAB_SETTINGS)
            continue;
        position_page(); /* back on Options: its tiles, then Position et carte */
        wheel_to(frame, ms.configure);
        click(ms.configure);
        CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.open);
        select_tab(t);
        CHECK(lv_tabview_get_tab_active(nav) == t);
        check_page_shown(t);
        CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.open);
        CHECK(lv_obj_is_hidden(root));
        nothing_left_open();
        check_nav_reachable();
    }

    /* Typed key, then another page: asked first. */
    position_page(); /* back on Options: its tiles, then Position et carte */
    wheel_to(frame, ms.configure);
    click(ms.configure);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.open);
    lv_obj_scroll_to_view_recursive(ms.key_edit[0], LV_ANIM_OFF); /* placement only */
    pump(2);
    click(ms.key_edit[0]);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open);
    CHECK(meshcore_overlay_top() == lv_obj_get_parent(ms.editor) && meshcore_overlay_count() == 2);
    /* The computer keyboard types into the field as soon as it opens. */
    type_text("abcd1234efgh5678");
    CHECK(strcmp(lv_textarea_get_text(ms.field), "abcd1234efgh5678") == 0);
    select_tab(MESHCORE_TAB_MESSAGES);
    CHECK(lv_tabview_get_tab_active(nav) == MESHCORE_TAB_SETTINGS);
    check_page_shown(MESHCORE_TAB_SETTINGS);
    lv_obj_t *keep = NULL, *discard = NULL;
    CHECK(meshcore_overlay_confirmation(&keep, &discard) != NULL && keep && discard);
    /* Escape keeps the text: back to the editor. */
    key(SDLK_ESCAPE);
    pump(3);
    CHECK(meshcore_overlay_confirmation(NULL, NULL) == NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open);
    CHECK(strcmp(lv_textarea_get_text(ms.field), "abcd1234efgh5678") == 0);
    /* Escape on the editor asks too; CONTINUER keeps it. */
    key(SDLK_ESCAPE);
    CHECK(meshcore_overlay_confirmation(&keep, &discard) != NULL);
    click(keep);
    pump(3);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open);
    /* A press beside the editor's panel asks as well. */
    select_tab(MESHCORE_TAB_MESSAGES);
    CHECK(meshcore_overlay_confirmation(&keep, &discard) != NULL);
    click(discard);
    pump(5);
    CHECK(lv_tabview_get_tab_active(nav) == MESHCORE_TAB_MESSAGES);
    check_page_shown(MESHCORE_TAB_MESSAGES);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.editor_open && !ms.open);
    CHECK(strcmp(lv_textarea_get_text(ms.field), "") == 0); /* wiped */
    CHECK(!meshcore_keys_has(meshcore_map_keys(), MESHCORE_KEY_CARTO));
    nothing_left_open();
    /* The focus is not left on the hidden field. */
    lv_group_t *g = lv_group_get_default();
    CHECK(g == NULL || lv_group_get_focused(g) != ms.field);

    /* Escape on an empty editor closes it without asking. */
    position_page(); /* back on Options: its tiles, then Position et carte */
    wheel_to(frame, ms.configure);
    click(ms.configure);
    lv_obj_scroll_to_view_recursive(ms.key_edit[1], LV_ANIM_OFF);
    pump(2);
    click(ms.key_edit[1]);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open);
    key(SDLK_ESCAPE);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.editor_open && ms.open);
    CHECK(meshcore_overlay_count() == 1);
    key(SDLK_ESCAPE);
    nothing_left_open();
}

static void test_messages_and_contacts(void)
{
    /* Messages: the list scrolls under the wheel when it overflows. */
    select_tab(MESHCORE_TAB_MESSAGES);
    lv_obj_t *messages = meshcore_navigation_get_messages(nav);
    lv_obj_t *list = scroller(page(MESHCORE_TAB_MESSAGES));
    if (list != NULL) {
        lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
        wheel(inner(list), -1);
        CHECK(lv_obj_get_scroll_y(list) > 0);
        check_nav_still(MESHCORE_TAB_MESSAGES);
    }
    /* An open conversation: its history scrolls under the wheel. */
    lv_obj_t *history = NULL;
    for (size_t i = 0; history == NULL && i < meshcore_model_conversation_count(&model); ++i) {
        CHECK(meshcore_messages_open(messages, i));
        pump(10);
        history = scroller(page(MESHCORE_TAB_MESSAGES));
    }
    /* The demo conversations overflow the compact screen only. */
    CHECK(history != NULL || lv_display_get_horizontal_resolution(display) >= 640);
    if (history != NULL) {
        lv_obj_scroll_to_y(history, lv_obj_get_scroll_y(history) + lv_obj_get_scroll_bottom(history), LV_ANIM_OFF);
        int32_t end = lv_obj_get_scroll_y(history);
        wheel(inner(history), 2);
        CHECK(lv_obj_get_scroll_y(history) < end);
        check_nav_still(MESHCORE_TAB_MESSAGES);
    }
    meshcore_messages_close(messages);
    pump(10);
    /* The channel sheet: outside press, then a page change. */
    lv_obj_t *add = meshcore_messages_header_button(messages, true);
    lv_obj_t *sheet = meshcore_messages_channel_sheet(messages);
    CHECK(add != NULL && sheet != NULL);
    click(add);
    CHECK(!lv_obj_is_hidden(sheet) && meshcore_overlay_top() == sheet);
    key(SDLK_ESCAPE);
    CHECK(lv_obj_is_hidden(sheet));
    nothing_left_open();
    click(add);
    CHECK(!lv_obj_is_hidden(sheet));
    select_tab(MESHCORE_TAB_CONTACTS);
    CHECK(lv_obj_is_hidden(sheet));
    nothing_left_open();

    /* Contacts: the QR card closes on a press outside and on a page change. */
    lv_obj_t *contacts = meshcore_navigation_get_contacts(nav);
    meshcore_contacts_snapshot_t cs;
    CHECK(meshcore_contacts_snapshot(contacts, &cs) && cs.qr_button != NULL);
    lv_obj_t *cl = scroller(page(MESHCORE_TAB_CONTACTS));
    if (cl != NULL) {
        lv_obj_scroll_to_y(cl, 0, LV_ANIM_OFF);
        wheel(inner(cl), -1);
        CHECK(lv_obj_get_scroll_y(cl) > 0);
        check_nav_still(MESHCORE_TAB_CONTACTS);
    }
    click(cs.qr_button);
    CHECK(meshcore_contacts_snapshot(contacts, &cs) && cs.share);
    lv_obj_t *card = meshcore_overlay_top();
    CHECK(card != NULL);
    lv_obj_t *panel = lv_obj_get_child(card, 0);
    lv_point_t out = beside(card, panel);
    if (hit(out) == card) {
        move(out);
        button(out, true);
        pump(2);
        button(out, false);
        pump(5);
        CHECK(meshcore_contacts_snapshot(contacts, &cs) && !cs.share);
        nothing_left_open();
        click(cs.qr_button);
    }
    select_tab(MESHCORE_TAB_HOME);
    CHECK(meshcore_contacts_snapshot(contacts, &cs) && !cs.share);
    nothing_left_open();
}

/* ---- Text fields: clipboard, selection, eye -------------------------------- */

static char logged[65536];
static size_t logged_size;

static void capture_log(lv_log_level_t level, const char *line)
{
    (void)level;
    size_t n = strlen(line);
    if (logged_size + n < sizeof(logged)) {
        memcpy(logged + logged_size, line, n);
        logged_size += n;
        logged[logged_size] = '\0';
    }
}

static bool clipboard_is(const char *text)
{
    char *c = SDL_GetClipboardText();
    bool same = c != NULL && strcmp(c, text) == 0;
    SDL_free(c);
    return same;
}

static void set_clipboard(const char *text)
{
    CHECK(SDL_SetClipboardText(text) == 0);
    SDL_Event e;
    memset(&e, 0, sizeof(e)); /* {0} would clear only the first member (GCC 15) */
    e.type = SDL_CLIPBOARDUPDATE;
    push(&e);
    pump(3);
}

static bool selected(lv_obj_t *field, uint32_t start, uint32_t end)
{
    uint32_t s = 0, t = 0;
    return meshcore_field_selection(field, &s, &t) && s == start && t == end;
}

static const char *text_of(lv_obj_t *field) { return lv_textarea_get_text(field); }

static bool all_selected(void)
{
    uint32_t s = 0, t = 0;
    return meshcore_field_selection(diag_field, &s, &t) && s == 0 && t == lv_textarea_get_cursor_pos(diag_field) &&
           t > 0;
}

/* Every text field of the app goes through meshcore_field. */
static void fields_in(lv_obj_t *root, unsigned int *all, unsigned int *sensitive)
{
    if (lv_obj_check_type(root, &lv_textarea_class)) {
        CHECK(meshcore_field_paste_button(root) != NULL); /* registered */
        ++*all;
        if (meshcore_field_is_sensitive(root)) {
            ++*sensitive;
            CHECK(meshcore_field_eye(root) != NULL && lv_textarea_get_password_mode(root));
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i)
        fields_in(lv_obj_get_child(root, (int32_t)i), all, sensitive);
}

static void test_fields(void)
{
    unsigned int all = 0, sensitive = 0;
    fields_in(nav, &all, &sensitive);
    /* name, messages input, channel name and key, CARTO/Geoapify key, Wi-Fi password */
    CHECK(all >= 6 && sensitive >= 3);

    /* Ordinary field: the node name. */
    select_tab(MESHCORE_TAB_SETTINGS);
    lv_obj_t *settings = meshcore_navigation_get_settings(nav);
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_PROFILE)); /* the name row */
    meshcore_settings_snapshot_t ns;
    CHECK(meshcore_settings_snapshot(settings, &ns));
    pump(2);
    click(ns.edit);
    CHECK(meshcore_settings_snapshot(settings, &ns) && ns.editing);
    lv_obj_t *name = ns.field;
    CHECK(meshcore_field_focused() == name && !meshcore_field_is_sensitive(name) && meshcore_field_eye(name) == NULL);
    CHECK(strcmp(text_of(name), "T5 Démo") == 0);
    uint32_t n = 7; /* characters, "é" counts one */
    key_mod(SDLK_a, KMOD_LCTRL);
    diag_field = name;
    if (!selected(name, 0, n))
        report_shortcut("Ctrl+A", SDLK_a, KMOD_LCTRL, all_selected);
    CHECK(selected(name, 0, n));
    key_mod(SDLK_c, KMOD_LCTRL);
    CHECK(clipboard_is("T5 Démo"));
    lv_obj_t *paste = meshcore_field_paste_button(name);
    CHECK(paste != NULL && !lv_obj_is_hidden(paste));
    key_mod(SDLK_x, KMOD_LCTRL); /* cut: empty field, text kept */
    CHECK(strcmp(text_of(name), "") == 0 && clipboard_is("T5 Démo"));
    key_mod(SDLK_v, KMOD_LCTRL);
    CHECK(strcmp(text_of(name), "T5 Démo") == 0 && lv_textarea_get_cursor_pos(name) == n);
    /* Shift + arrows select; typed text replaces the selection. */
    key_mod(SDLK_LEFT, KMOD_LSHIFT);
    key_mod(SDLK_LEFT, KMOD_LSHIFT);
    key_mod(SDLK_LEFT, KMOD_LSHIFT);
    key_mod(SDLK_LEFT, KMOD_LSHIFT);
    CHECK(selected(name, 3, n));
    type_text("Nord");
    CHECK(strcmp(text_of(name), "T5 Nord") == 0 && !meshcore_field_selection(name, NULL, NULL));
    /* Backspace removes a selection at once; Home/End move. */
    key_mod(SDLK_HOME, KMOD_LSHIFT);
    CHECK(selected(name, 0, n));
    key(SDLK_BACKSPACE);
    CHECK(strcmp(text_of(name), "") == 0);
    key_mod(SDLK_v, KMOD_LCTRL);
    key(SDLK_HOME);
    CHECK(lv_textarea_get_cursor_pos(name) == 0 && !meshcore_field_selection(name, NULL, NULL));
    key(SDLK_END);
    CHECK(lv_textarea_get_cursor_pos(name) == n);
    /* Paste over a selection replaces it; line breaks become spaces. */
    set_clipboard("Relais\nSud");
    key_mod(SDLK_a, KMOD_LCTRL);
    key_mod(SDLK_v, KMOD_LCTRL);
    CHECK(strcmp(text_of(name), "Relais Sud") == 0);
    /* The paste icon pastes too, at the cursor. */
    set_clipboard("!");
    paste = meshcore_field_paste_button(name);
    CHECK(!lv_obj_is_hidden(paste));
    click(paste);
    CHECK(strcmp(text_of(name), "Relais Sud!") == 0);
    CHECK(meshcore_field_focused() == name);
    /* A drag across the text selects it (mouse or finger). */
    lv_obj_t *label = lv_textarea_get_label(name);
    lv_area_t l;
    lv_obj_get_coords(label, &l);
    lv_point_t from = {l.x1 + 2, (l.y1 + l.y2) / 2}, to = {l.x2 - 2, (l.y1 + l.y2) / 2};
    move(from);
    button(from, true);
    for (int i = 1; i <= 8; ++i)
        move((lv_point_t){from.x + (to.x - from.x) * i / 8, from.y});
    button(to, false);
    pump(5);
    uint32_t a = 0, b = 0;
    CHECK(meshcore_field_selection(name, &a, &b) && b - a >= 8);
    key(SDLK_ESCAPE); /* typed name: asks first */
    lv_obj_t *keep = NULL, *discard = NULL;
    CHECK(meshcore_overlay_confirmation(&keep, &discard) != NULL);
    click(discard);
    pump(3);
    CHECK(meshcore_settings_snapshot(settings, &ns) && !ns.editing);
    nothing_left_open();

    /* Sensitive field: the CARTO key. */
    const char *secret = "6dc7fb95a3b246cfa0f3bcef5ce9ed9a";
    lv_obj_t *section = meshcore_settings_map(settings);
    meshcore_map_settings_snapshot_t ms;
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_POSITION));
    pump(2);
    lv_obj_t *frame = scroller(page(MESHCORE_TAB_SETTINGS));
    CHECK(meshcore_map_settings_snapshot(section, &ms));
    wheel_to(frame, ms.configure);
    click(ms.configure);
    lv_obj_scroll_to_view_recursive(ms.key_edit[0], LV_ANIM_OFF);
    pump(2);
    click(ms.key_edit[0]);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open);
    lv_obj_t *field = ms.field, *eye = meshcore_field_eye(ms.field);
    CHECK(meshcore_field_is_sensitive(field) && eye != NULL && ms.editor_reveal == eye);
    CHECK(lv_textarea_get_password_mode(field) && !meshcore_field_revealed(field)); /* masked by default */
    CHECK(find_label(ms.editor, "AFFICHER") == NULL); /* the eye replaces the text button */
    reachable(eye);
    /* Paste allowed: spaces and line breaks of the copy are dropped. */
    char copied[64];
    snprintf(copied, sizeof(copied), "  %s\r\n", secret);
    set_clipboard(copied);
    key_mod(SDLK_v, KMOD_LCTRL);
    CHECK(strcmp(text_of(field), secret) == 0);
    /* Copy and cut refused, even shown in clear. */
    set_clipboard("autre chose");
    key_mod(SDLK_a, KMOD_LCTRL);
    CHECK(selected(field, 0, 32));
    key_mod(SDLK_c, KMOD_LCTRL);
    key_mod(SDLK_x, KMOD_LCTRL);
    key_mod(SDLK_INSERT, KMOD_LCTRL);
    key_mod(SDLK_DELETE, KMOD_LSHIFT);
    CHECK(clipboard_is("autre chose") && strcmp(text_of(field), secret) == 0);
    /* The eye: shown in clear, selection and cursor kept; then masked. */
    key_mod(SDLK_END, 0);
    key_mod(SDLK_LEFT, KMOD_LSHIFT);
    key_mod(SDLK_LEFT, KMOD_LSHIFT);
    CHECK(selected(field, 30, 32) && lv_textarea_get_cursor_pos(field) == 30);
    click(eye);
    CHECK(meshcore_field_revealed(field) && !lv_textarea_get_password_mode(field));
    CHECK(selected(field, 30, 32) && lv_textarea_get_cursor_pos(field) == 30 && strcmp(text_of(field), secret) == 0);
    key_mod(SDLK_c, KMOD_LCTRL);
    CHECK(clipboard_is("autre chose"));
    click(eye);
    CHECK(!meshcore_field_revealed(field) && selected(field, 30, 32) && lv_textarea_get_cursor_pos(field) == 30);
    /* Typing over the selection replaces it, masked as well. */
    type_text("ZZ");
    CHECK(strlen(text_of(field)) == 32 && strncmp(text_of(field), secret, 30) == 0 &&
          strcmp(text_of(field) + 30, "ZZ") == 0);
    /* The CORE5 keyboard types over a selection too: its first key, "a". */
    key_mod(SDLK_LEFT, KMOD_LSHIFT);
    key_mod(SDLK_LEFT, KMOD_LSHIFT);
    CHECK(selected(field, 30, 32));
    lv_area_t k;
    lv_obj_update_layout(ms.keyboard);
    lv_obj_get_coords(ms.keyboard, &k);
    int32_t kx = k.x1 + lv_obj_get_style_pad_left(ms.keyboard, 0), ky = k.y1 + lv_obj_get_style_pad_top(ms.keyboard, 0);
    int32_t kw = lv_area_get_width(&k) - lv_obj_get_style_pad_left(ms.keyboard, 0) -
                 lv_obj_get_style_pad_right(ms.keyboard, 0);
    int32_t kh = lv_area_get_height(&k) - lv_obj_get_style_pad_top(ms.keyboard, 0) -
                 lv_obj_get_style_pad_bottom(ms.keyboard, 0);
    lv_point_t first = {kx + kw / 20, ky + kh / 8};
    CHECK(inside(hit(first), ms.keyboard));
    move(first);
    button(first, true);
    pump(3);
    button(first, false);
    pump(5);
    CHECK(strlen(text_of(field)) == 31 && strncmp(text_of(field), secret, 30) == 0 && text_of(field)[30] == 'a');
    /* Its erase key with a selection removes the selection. */
    key_mod(SDLK_LEFT, KMOD_LSHIFT);
    CHECK(selected(field, 30, 31));
    key(SDLK_BACKSPACE);
    CHECK(strlen(text_of(field)) == 30);
    /* Shown, then the panel closes: masked and wiped for next time. */
    click(eye);
    CHECK(meshcore_field_revealed(field));
    click(ms.editor_cancel);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.editor_open);
    CHECK(strcmp(text_of(field), "") == 0 && lv_textarea_get_password_mode(field) && !meshcore_field_revealed(field));
    click(ms.key_edit[0]);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open && !meshcore_field_revealed(field));
    key_mod(SDLK_v, KMOD_LCTRL); /* "autre chose" pasted, then saved through the button */
    key_mod(SDLK_a, KMOD_LCTRL);
    set_clipboard(secret);
    click(meshcore_field_paste_button(field));
    CHECK(strcmp(text_of(field), secret) == 0);
    click(ms.editor_save);
    CHECK(meshcore_keys_has(meshcore_map_keys(), MESHCORE_KEY_CARTO));
    CHECK(strstr(logged, secret) == NULL && strstr(logged, "6dc7fb95") == NULL); /* no key in the logs */
    /* 0.6.7: MODIFIER opens the key saved, masked, cursor at its end: one
     * character fixed, saved; opened and left unchanged, nothing asked. */
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.editor_open);
    click(ms.key_edit[0]);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open);
    CHECK(strcmp(text_of(field), secret) == 0 && lv_textarea_get_password_mode(field) && !meshcore_field_revealed(field));
    CHECK(lv_textarea_get_cursor_pos(field) == (uint32_t)strlen(secret));
    CHECK(strstr(logged, secret) == NULL);
    key(SDLK_ESCAPE); /* unchanged: closes at once */
    CHECK(meshcore_overlay_confirmation(NULL, NULL) == NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.editor_open && strcmp(text_of(field), "") == 0);
    click(ms.key_edit[0]);
    key(SDLK_BACKSPACE);
    type_text("Q");
    char fixed[64];
    snprintf(fixed, sizeof(fixed), "%.*sQ", (int)strlen(secret) - 1, secret);
    CHECK(strcmp(text_of(field), fixed) == 0);
    key(SDLK_ESCAPE); /* changed: asked first */
    lv_obj_t *keep2 = NULL, *discard2 = NULL;
    CHECK(meshcore_overlay_confirmation(&keep2, &discard2) != NULL && keep2);
    click(keep2);
    pump(3);
    click(ms.editor_save);
    char copy[MESHCORE_KEY_MAX + 1];
    CHECK(meshcore_keys_copy(meshcore_map_keys(), MESHCORE_KEY_CARTO, copy, sizeof(copy)) && strcmp(copy, fixed) == 0);
    meshcore_keys_wipe(copy, sizeof(copy));
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.editor_open);
    key(SDLK_ESCAPE);
    nothing_left_open();
    SDL_SetClipboardText("");
    (void)meshcore_keys_erase(meshcore_map_keys(), MESHCORE_KEY_CARTO);
}

static void test_rapid_changes(void)
{
    unsigned int seed = 7;
    unsigned int last = lv_tabview_get_tab_active(nav);
    for (int i = 0; i < 60; ++i) {
        seed = seed * 1103515245U + 12345U;
        unsigned int t = (seed >> 16) % MESHCORE_TAB_COUNT;
        lv_point_t p = centre(lv_tabview_get_tab_button(nav, (int32_t)t));
        move(p);
        button(p, true);
        button(p, false); /* one frame each: as fast as clicks go */
        last = t;
        if (i % 7 == 0) {
            /* A sheet opened on the way is closed by the next change. */
            if (t == MESHCORE_TAB_SETTINGS)
                meshcore_map_settings_open(meshcore_settings_map(meshcore_navigation_get_settings(nav)));
        }
    }
    pump(20);
    CHECK(lv_tabview_get_tab_active(nav) == last);
    check_page_shown(last);
    if (last != MESHCORE_TAB_SETTINGS)
        nothing_left_open();
    else
        meshcore_overlay_close_outside(NULL);
    nothing_left_open();
    check_nav_reachable();
    CHECK(lv_mem_test() == LV_RESULT_OK);
}

/* Options (0.7.0): quick settings and twelve tiles, no header; a tile opens
 * its page, ‹ OPTIONS comes back. The tests after this one open the page
 * they need. */
static void test_tiles(void)
{
    select_tab(MESHCORE_TAB_SETTINGS);
    lv_obj_t *settings = meshcore_navigation_get_settings(nav);
    lv_obj_t *ws = page(MESHCORE_TAB_SETTINGS);
    meshcore_settings_snapshot_t snap;
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.open == -1 && meshcore_settings_opened(settings) == -1);
    for (unsigned int c = 0; c < 3; ++c) /* no workspace cards */
        CHECK(meshcore_workspace_card(ws, c) == NULL || lv_obj_is_hidden(meshcore_workspace_card(ws, c)));
    CHECK(!lv_obj_is_hidden(snap.landing) && lv_obj_is_hidden(snap.page));
    lv_obj_update_layout(nav);
    lv_area_t w, t;
    lv_obj_get_coords(ws, &w);
    for (unsigned int q = 0; q < MESHCORE_QUICK_COUNT; ++q) {
        CHECK(snap.quick[q] != NULL && snap.quick_state[q][0] != '\0');
        lv_obj_get_coords(snap.quick[q], &t);
        CHECK(t.x1 >= w.x1 && t.x2 <= w.x2 && t.y1 >= w.y1 && t.y2 <= w.y2);
    }
    for (unsigned int c = 0; c < MESHCORE_OPTIONS_CATEGORIES; ++c) {
        CHECK(snap.tiles[c] != NULL && snap.tile_name[c][0] != '\0' && snap.tile_state[c][0] != '\0');
        lv_obj_get_coords(snap.tiles[c], &t);
        CHECK(t.x1 >= w.x1 && t.x2 <= w.x2 && lv_area_get_width(&t) >= lv_area_get_width(&w) / 5);
    }
    /* Every tile opens its page, the back button the tiles again. */
    for (int c = 0; c < MESHCORE_OPTIONS_CATEGORIES; ++c) {
        CHECK(meshcore_settings_snapshot(settings, &snap));
        lv_obj_scroll_to_view_recursive(snap.tiles[c], LV_ANIM_OFF);
        pump(2);
        click(snap.tiles[c]);
        CHECK(meshcore_settings_snapshot(settings, &snap) && snap.open == c);
        CHECK(lv_obj_is_hidden(snap.landing) && !lv_obj_is_hidden(snap.page) && !lv_obj_is_hidden(snap.columns[c]));
        CHECK(snap.page_title[0] != '\0' && (strcmp(snap.page_title, snap.tile_name[c]) == 0 || lv_obj_get_width(nav) < 640));
        for (int o = 0; o < MESHCORE_OPTIONS_CATEGORIES; ++o)
            CHECK(o == c || lv_obj_is_hidden(snap.columns[o]));
        CHECK(lv_obj_get_child_count(snap.columns[c]) > 0);
        check_page_shown(MESHCORE_TAB_SETTINGS);
        check_nav_still(MESHCORE_TAB_SETTINGS);
        click(snap.back);
        CHECK(meshcore_settings_snapshot(settings, &snap) && snap.open == -1 && !lv_obj_is_hidden(snap.landing));
        nothing_left_open();
    }
    /* Quick settings: Ne pas déranger and Vision nocturne flip and flip back. */
    CHECK(meshcore_settings_snapshot(settings, &snap) && !snap.quick_on[MESHCORE_QUICK_DND]);
    click(snap.quick[MESHCORE_QUICK_DND]);
    CHECK(meshcore_device_prefs()->dnd && meshcore_settings_snapshot(settings, &snap) && snap.quick_on[MESHCORE_QUICK_DND]);
    click(snap.quick[MESHCORE_QUICK_DND]);
    CHECK(!meshcore_device_prefs()->dnd && meshcore_settings_snapshot(settings, &snap) && !snap.quick_on[MESHCORE_QUICK_DND]);
    bool night = snap.quick_on[MESHCORE_QUICK_NIGHT];
    click(snap.quick[MESHCORE_QUICK_NIGHT]);
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.quick_on[MESHCORE_QUICK_NIGHT] != night);
    click(snap.quick[MESHCORE_QUICK_NIGHT]);
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.quick_on[MESHCORE_QUICK_NIGHT] == night);
    bool offline = snap.quick_on[MESHCORE_QUICK_OFFLINE];
    click(snap.quick[MESHCORE_QUICK_OFFLINE]);
    CHECK(meshcore_map_config()->offline_only != offline);
    click(snap.quick[MESHCORE_QUICK_OFFLINE]);
    CHECK(meshcore_map_config()->offline_only == offline);
    /* Another tab and back: Options starts again from its tiles (0.8.2). */
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_RADIO));
    select_tab(MESHCORE_TAB_SETTINGS); /* staying on the tab keeps the page */
    CHECK(meshcore_settings_opened(settings) == MESHCORE_OPTIONS_RADIO);
    select_tab(MESHCORE_TAB_HOME);
    select_tab(MESHCORE_TAB_SETTINGS);
    CHECK(meshcore_settings_opened(settings) == -1);
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.open == -1);
    CHECK(!meshcore_settings_open(settings, MESHCORE_OPTIONS_CATEGORIES) && !meshcore_settings_open(settings, -2));
    CHECK(meshcore_settings_open(settings, -1));
}

static void test_every_page(void)
{
    for (unsigned int t = 0; t < MESHCORE_TAB_COUNT; ++t) {
        select_tab(t);
        CHECK(lv_tabview_get_tab_active(nav) == t);
        check_page_shown(t);
        nothing_left_open();
        check_nav_reachable();
        /* Whatever the page, a wheel never changes the page shown. */
        lv_obj_t *w = page(t);
        wheel(centre(w), -3);
        wheel(centre(w), 3);
        CHECK(lv_tabview_get_tab_active(nav) == t);
        check_page_shown(t);
        /* Its scroller, if any, is reachable by a press (no invisible cover). */
        lv_obj_t *s = scroller(w);
        if (s != NULL)
            CHECK(inside(hit(inner(s)), s));
    }
}

static void test_map_wheel(void)
{
    select_tab(MESHCORE_TAB_MAP);
    lv_obj_t *w = page(MESHCORE_TAB_MAP);
    meshcore_map_snapshot_t before, after;
    (void)w;
    lv_obj_t *map = meshcore_navigation_get_map(nav);
    CHECK(map != NULL && meshcore_map_snapshot(map, &before));
    wheel(centre(map), 1);
    CHECK(meshcore_map_snapshot(map, &after) && after.zoom == before.zoom + 1);
    wheel(centre(map), -1);
    CHECK(meshcore_map_snapshot(map, &after) && after.zoom == before.zoom);
    CHECK(lv_tabview_get_tab_active(nav) == MESHCORE_TAB_MAP);
}

/* A press held still at p for ms milliseconds. */
static void hold(lv_point_t p, unsigned int ms)
{
    move(p);
    button(p, true);
    pump(ms / 10U);
    button(p, false);
    pump(8);
}

/* World pixel (at the snapshot's zoom) of a screen point of the map. */
static void world_of(lv_obj_t *map, const meshcore_map_snapshot_t *snap, lv_point_t p, double *x, double *y)
{
    lv_area_t a;
    lv_obj_get_coords(map, &a);
    meshcore_geo_to_pixel(snap->centre, snap->zoom, x, y);
    *x += p.x - (a.x1 + lv_area_get_width(&a) / 2);
    *y += p.y - (a.y1 + lv_area_get_height(&a) / 2);
}

static bool near_world(meshcore_geo_point_t g, unsigned int z, double x, double y, double tolerance)
{
    double gx, gy;
    meshcore_geo_to_pixel(g, z, &gx, &gy);
    return fabs(gx - x) <= tolerance && fabs(gy - y) <= tolerance;
}

/* Touches on the map with real SDL events: a drag pans and points nothing,
 * a tap waits for a possible second one then recentres and points the
 * position (reticle locking), a double tap zooms and points nothing, a long
 * press opens the coordinates card, COPIER puts them in the clipboard and
 * Ctrl+V pastes them into Options > Carte > POSITION as the fixed position;
 * a touch beside the card, Escape, POSITIONNER ICI, page change. */
static void test_map_touch(void)
{
    select_tab(MESHCORE_TAB_MAP);
    lv_obj_t *map = meshcore_navigation_get_map(nav);
    meshcore_map_snapshot_t snap, before;
    CHECK(map != NULL && meshcore_map_snapshot(map, &snap));
    CHECK(snap.position == MESHCORE_MAP_POSITION_NONE && !snap.card_open); /* no reticle before a position */
    lv_area_t a;
    lv_obj_update_layout(map);
    lv_obj_get_coords(map, &a);
    lv_point_t c = centre(map);
    lv_point_t p = {c.x - lv_area_get_width(&a) / 6, c.y + lv_area_get_height(&a) / 10};
    CHECK(hit(p) == map);
    double tol = zoom < 1.0f ? 3.0 : 1.5;

    /* A drag: the map moves, no position. */
    CHECK(meshcore_map_snapshot(map, &before));
    drag(p, (lv_point_t){p.x + 60, p.y + 30});
    pump(50);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.position == MESHCORE_MAP_POSITION_NONE && !snap.tap_pending);
    CHECK(fabs(snap.centre.longitude - before.centre.longitude) > 1e-6);

    /* A tap: nothing until the double tap delay is over, then the point. */
    CHECK(meshcore_map_snapshot(map, &before));
    double tx, ty;
    world_of(map, &before, p, &tx, &ty);
    hold(p, 30);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.tap_pending && snap.position == MESHCORE_MAP_POSITION_NONE);
    pump(45);
    CHECK(meshcore_map_snapshot(map, &snap) && !snap.tap_pending);
    CHECK(snap.position == MESHCORE_MAP_POSITION_POINTED && snap.reticle_locking);
    CHECK(near_world(snap.position_point, before.zoom, tx, ty, tol));
    pump(60); /* the glide */
    CHECK(meshcore_map_snapshot(map, &snap) && near_world(snap.centre, snap.zoom, tx, ty, tol));
    CHECK(strstr(snap.status, "POSITION POINTÉE") != NULL || a.x2 - a.x1 < 640);
    meshcore_geo_point_t pointed = snap.position_point;

    /* A double tap elsewhere: one zoom step, the position stays. */
    lv_point_t q = {c.x + lv_area_get_width(&a) / 8, c.y - lv_area_get_height(&a) / 12};
    CHECK(hit(q) == map && meshcore_map_snapshot(map, &before));
    hold(q, 30);
    hold(q, 30);
    pump(50);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.zoom == before.zoom + 1 && !snap.tap_pending);
    CHECK(snap.position_point.latitude == pointed.latitude && snap.position_point.longitude == pointed.longitude);

    /* Long press: the coordinates card. */
    hold(p, 800);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.card_open);
    CHECK(snap.position_point.latitude == pointed.latitude); /* a long press points nothing */
    meshcore_geo_point_t pressed = snap.card_point;
    char copied[64], expected[MESHCORE_GEO_TEXT_SIZE];
    meshcore_geo_format_copy(pressed, expected);
    CHECK(strcmp(snap.card_coordinates, expected) == 0 && strstr(expected, " N, ") != NULL);
    click(snap.card_copy);
    CHECK(meshcore_clipboard_get(copied, sizeof(copied)) > 0 && strcmp(copied, expected) == 0);
    /* A touch beside the card closes it, and does nothing else. On a short
     * screen (interface scale 150 %, 0.9.0) the card may cover q: then a
     * corner of the map. */
    CHECK(meshcore_map_snapshot(map, &before));
    if (hit(q) != map) {
        lv_point_t corners[] = {{a.x1 + 40, a.y1 + 40}, {a.x2 - 40, a.y1 + 40}, {a.x1 + 40, a.y2 - 40}, {a.x2 - 40, a.y2 - 40}};
        for (size_t i = 0; i < sizeof(corners) / sizeof(corners[0]) && hit(q) != map; ++i)
            q = corners[i];
    }
    CHECK(hit(q) == map);
    hold(q, 30);
    pump(50);
    CHECK(meshcore_map_snapshot(map, &snap) && !snap.card_open && !snap.tap_pending && snap.zoom == before.zoom);
    CHECK(snap.position_point.latitude == pointed.latitude);
    /* Escape closes it too. */
    hold(p, 800);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.card_open && meshcore_overlay_count() == 1);
    key(SDLK_ESCAPE);
    CHECK(meshcore_map_snapshot(map, &snap) && !snap.card_open);
    nothing_left_open();
    /* POSITIONNER ICI: that point becomes the position. */
    hold(q, 800);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.card_open);
    pressed = snap.card_point;
    click(snap.card_use);
    pump(10);
    CHECK(meshcore_map_snapshot(map, &snap) && !snap.card_open && snap.position == MESHCORE_MAP_POSITION_POINTED);
    CHECK(snap.position_point.latitude == pressed.latitude && snap.position_point.longitude == pressed.longitude);
    /* A page change closes an open card. */
    hold(p, 800);
    CHECK(meshcore_map_snapshot(map, &snap) && snap.card_open);
    meshcore_geo_point_t copied_point = snap.card_point;
    click(snap.card_copy);
    select_tab(MESHCORE_TAB_HOME);
    CHECK(meshcore_map_snapshot(map, &snap) && !snap.card_open);
    nothing_left_open();
    /* Pasted into Options > Position et carte > GPS as the fixed position,
     * with Ctrl+V: the section is on the page itself, no sheet opens. */
    select_tab(MESHCORE_TAB_SETTINGS);
    lv_obj_t *settings = meshcore_navigation_get_settings(nav);
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_POSITION));
    lv_obj_t *section = meshcore_settings_map(settings);
    meshcore_map_settings_snapshot_t ms;
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.open);
    CHECK(inside(ms.fixed_edit, meshcore_settings_part(settings, MESHCORE_SETTINGS_GPS)));
    pump(10);
    lv_obj_scroll_to_view_recursive(ms.fixed_edit, LV_ANIM_OFF);
    pump(5);
    click(ms.fixed_edit);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open && ms.editing_position);
    key_mod(SDLK_a, KMOD_CTRL);
    key_mod(SDLK_v, KMOD_CTRL);
    meshcore_geo_format_copy(copied_point, expected);
    CHECK(strcmp(lv_textarea_get_text(ms.field), expected) == 0);
    click(ms.editor_save);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.editor_open);
    const meshcore_map_config_t *mc = meshcore_map_config();
    CHECK(mc->fixed_set && fabs(mc->fixed.latitude - copied_point.latitude) < 1e-5 &&
          fabs(mc->fixed.longitude - copied_point.longitude) < 1e-5);
    meshcore_map_position_t mp;
    meshcore_map_position(&mp);
    CHECK(mp.source == MESHCORE_MAP_POSITION_FIXED);
    meshcore_map_config_t back = *mc; /* left as it was for the next tests */
    back.fixed_set = false;
    meshcore_map_set_config(&back);
    nothing_left_open();
}

int main(int argc, char **argv)
{
    int32_t width = 1280, height = 720;
    zoom = 1.0f;
    if (argc == 4) {
        width = atoi(argv[1]);
        height = atoi(argv[2]);
        CHECK(meshcore_simulator_parse_zoom(argv[3], &zoom));
    }
    snprintf(config, sizeof(config), "%dx%d zoom %.2f", (int)width, (int)height, (double)zoom);

    lv_init();
    lv_log_register_print_cb(capture_log);
    display = meshcore_simulator_create_sized(width, height, zoom);
    CHECK(display != NULL);
    tick = lv_tick_get();
    lv_tick_set_cb(clock_now);
    window = SDL_GetWindowID(lv_sdl_window_get_window(display));
    static meshcore_keys_memory_t memory;
    static meshcore_keys_t keys;
    meshcore_key_backend_t ram = meshcore_keys_memory_backend(&memory);
    meshcore_keys_init(&keys, &ram, true);
    meshcore_map_set_keys(&keys);
    nav = meshcore_navigation_create(lv_screen_active());
    CHECK(nav != NULL);
    CHECK(meshcore_sim_start(&sim, &model, MESHCORE_SIM_NORMAL, 3));
    CHECK(meshcore_navigation_bind_model(nav, &model));
    pump(150);
    int ww, wh;
    SDL_GetWindowSize(lv_sdl_window_get_window(display), &ww, &wh);
    CHECK(ww == (int)((float)width * zoom) && wh == (int)((float)height * zoom));

    /* Window options of the simulator. */
    int32_t pw = 0, ph = 0;
    float pz = 0.0f;
    CHECK(meshcore_simulator_parse_size("320x480", &pw, &ph) && pw == 320 && ph == 480);
    CHECK(!meshcore_simulator_parse_size("320x", &pw, &ph) && !meshcore_simulator_parse_size("x480", &pw, &ph));
    CHECK(!meshcore_simulator_parse_size("320x480px", &pw, &ph) && !meshcore_simulator_parse_size(NULL, &pw, &ph));
    CHECK(meshcore_simulator_parse_zoom("0.75", &pz) && pz == 0.75f && !meshcore_simulator_parse_zoom("2", &pz));
    CHECK(meshcore_simulator_create_sized(321, 480, 1.0f) == NULL);

    /* Tab does not walk the focus through the pages (and their buttons). */
    select_tab(MESHCORE_TAB_HOME);
    for (int i = 0; i < 12; ++i)
        key(SDLK_TAB);
    check_nav_still(MESHCORE_TAB_HOME);
    check_page_shown(MESHCORE_TAB_HOME);

    test_every_page();
    test_tiles();
    test_fields();
    test_wheel_and_drag();
    test_map_sheet();
    test_messages_and_contacts();
    test_map_wheel();
    test_map_touch();
    test_rapid_changes();

    /* The Tab5's clipboard: in RAM, never a cut piece. */
    meshcore_clipboard_set_backend(NULL);
    char out[MESHCORE_CLIPBOARD_MAX];
    CHECK(!meshcore_clipboard_has_text() && meshcore_clipboard_get(out, sizeof(out)) == 0);
    CHECK(meshcore_clipboard_set("Relais Sud") && meshcore_clipboard_has_text());
    CHECK(meshcore_clipboard_get(out, sizeof(out)) == 10 && strcmp(out, "Relais Sud") == 0);
    CHECK(meshcore_clipboard_get(out, 4) == 3 && strcmp(out, "Rel") == 0);
    static char big[MESHCORE_CLIPBOARD_MAX + 8];
    memset(big, 'x', sizeof(big) - 1);
    CHECK(!meshcore_clipboard_set(big) && meshcore_clipboard_get(out, sizeof(out)) == 10);

    CHECK(meshcore_navigation_bind_model(nav, NULL));
    lv_obj_delete(nav);
    meshcore_map_set_keys(NULL);
    meshcore_keys_deinit(&keys);
    meshcore_map_shutdown();
    meshcore_simulator_input_detach();
    CHECK(lv_mem_test() == LV_RESULT_OK);
    lv_deinit();
    SDL_Quit();
    printf("Interactions %s: wheel, drag, rail, sheets, Escape, unsaved text, page changes, fields and clipboard passed\n", config);
    return EXIT_SUCCESS;
}
