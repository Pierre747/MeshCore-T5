#include "ui_test_helpers.h"
#include "ui/meshcore_navigation.h"
#include "ui/meshcore_home.h"
#include "ui/meshcore_radar.h"
#include "ui/meshcore_typography.h"
#include "ui/meshcore_workspace.h"
#include "app/meshcore_model.h"

static uint32_t now;
static uint32_t clock_now(void) { return now; }
static void advance(uint32_t elapsed) { now += elapsed; lv_timer_handler(); }

static void check_navigation(int32_t width, int32_t height)
{
    static const char * const names[] = {"Accueil", "Messages", "Contacts", "Carte", "Options"};
    static const unsigned int route[] = {1, 2, 3, 4, 4, 2, 0, 4, 0};
    lv_display_t * display = lv_display_create(width, height);
    CHECK(display != NULL);
    /* No render buffer in this test: exercise timing without a display refresh. */
    lv_display_delete_refr_timer(display);
    lv_obj_t * screen = lv_display_get_screen_active(display);
    unsigned int timers = timer_count();
    for(unsigned int cycle = 0; cycle < 20; ++cycle) {
        lv_obj_t * navigation = meshcore_navigation_create(screen);
        CHECK(navigation != NULL);
        lv_obj_update_layout(navigation);
        CHECK(lv_tabview_get_tab_count(navigation) == 5);
        CHECK(lv_tabview_get_tab_bar_position(navigation) == LV_DIR_LEFT);
        CHECK(lv_tabview_get_tab_active(navigation) == MESHCORE_TAB_HOME);
        CHECK(timer_count() == timers + 19); /* + Accueil: radar plot (0.9.0); */ /* + Navigation: automatic MeshCore actions; + Carte: tiles picked up from the worker; + Messages: deferred "mark as read", channel added, QR scanner; + Contacts: animations, QR scanner; + Options: tiles, Bluetooth, tools, update */
        CHECK(!meshcore_navigation_select(navigation, MESHCORE_TAB_COUNT));
        CHECK(lv_tabview_get_tab_active(navigation) == MESHCORE_TAB_HOME);
        lv_obj_t * content = lv_tabview_get_content(navigation);
        lv_obj_t * bar = lv_tabview_get_tab_bar(navigation);
        check_inside(content, navigation);
        check_inside(bar, navigation);
        CHECK(find_text(bar, "04\nRéseau") == NULL);
        for(unsigned int i = 0; i < 5; ++i) {
            lv_obj_t * button = lv_tabview_get_tab_button(navigation, (int32_t)i);
            CHECK(button != NULL);
            lv_obj_t * label = lv_obj_get_child(button, 0);
            CHECK(label != NULL && strcmp(lv_label_get_text(label), names[i]) == 0);
            check_inside(button, bar);
            /* Landscape: visible names on large tiles; compact: icons only. */
            CHECK(lv_obj_is_hidden(label) == (width < 640));
            if(width >= 640) {
                /* 480-576 lines (interface scale, 0.9.0): shorter tiles. */
                CHECK(lv_obj_get_width(button) >= 98 && lv_obj_get_height(button) >= (height < 640 ? 58 : 78));
                check_inside(label, button);
                CHECK(lv_obj_get_style_text_font(label, 0) == meshcore_typography_navigation(height < 640 ? 320 : 1280));
            }
        }
        lv_obj_t * home = meshcore_navigation_get_home(navigation);
        lv_obj_t * radar = meshcore_home_get_radar(home);
        CHECK(radar != NULL);
        meshcore_radar_snapshot_t before, after;
        CHECK(meshcore_radar_snapshot(radar, &before) && before.running);
        advance(MESHCORE_RADAR_PERIOD_MS);
        CHECK(meshcore_radar_snapshot(radar, &after) && after.updates > before.updates);
        advance(1300); /* entrance with four Home cards ends at 1280 ms */
        lv_obj_update_layout(navigation);
        if(width==1280) {
            lv_area_t module, card;
            lv_obj_get_coords(meshcore_workspace_body(home),&module);
            CHECK(abs(module.x1-161)<=1 && abs(module.y1-305)<=1); /* under the 64 px strip */
            CHECK(abs(lv_area_get_width(&module)-1067)<=1 && abs(lv_area_get_height(&module)-407)<=1); /* 0.6.9: no footer */
            lv_obj_get_coords(lv_obj_get_parent(find_text(home,"FRÉQUENCE")),&card);
            CHECK(abs(card.x1-161)<=1 && abs(card.y1-229)<=1);
            CHECK(abs(lv_area_get_width(&card)-256)<=1 && abs(lv_area_get_height(&card)-64)<=1);
            lv_area_t rail;lv_obj_get_coords(bar,&rail);
            CHECK(rail.x1==0 && abs(rail.y1-73)<=1 && abs(lv_area_get_width(&rail)-109)<=1);
        }

        for(size_t step = 0; step < sizeof(route) / sizeof(route[0]); ++step) {
            unsigned int selected = route[step];
            lv_obj_t * button = lv_tabview_get_tab_button(navigation, (int32_t)selected);
            CHECK(lv_obj_send_event(button, LV_EVENT_CLICKED, NULL) == LV_RESULT_OK);
            lv_obj_update_layout(navigation);
            CHECK(lv_tabview_get_tab_active(navigation) == selected);
            CHECK(meshcore_radar_snapshot(radar, &before));
            CHECK(before.running == (selected == MESHCORE_TAB_HOME));
            advance(1300);
            lv_obj_update_layout(navigation);
            CHECK(meshcore_radar_snapshot(radar, &after));
            CHECK((after.updates > before.updates) == (selected == MESHCORE_TAB_HOME));
            for(unsigned int i = 0; i < 5; ++i) CHECK(lv_obj_has_state(lv_tabview_get_tab_button(navigation, (int32_t)i), LV_STATE_CHECKED) == (i == selected));
            lv_obj_t * page = lv_obj_get_child(content, (int32_t)selected);
            check_inside(page, content);
            meshcore_workspace_snapshot_t ws;
            CHECK(meshcore_workspace_snapshot(lv_obj_get_child(page,0),&ws));
            CHECK(ws.elapsed_ms >= 1284 && ws.card_count >= 3 && ws.cards[ws.card_count - 1] == 1000);
            CHECK(ws.card_count == (selected == MESHCORE_TAB_HOME ? 4U : 3U));
            check_tree(page);
            if(selected == MESHCORE_TAB_MAP) {
                CHECK(find_text(page, "CARTE") != NULL); /* the title, over the map */
                CHECK(find_text(page, "Connexion indisponible • aucune carte locale") != NULL);
            }
            if(selected == MESHCORE_TAB_SETTINGS) {
                /* 0.7.0: quick settings and twelve tiles, each a name and its state. */
                CHECK(find_text(page, width < 640 ? "Profil" : "Profil et annonces") != NULL &&
                      find_text(page, width < 640 ? "À propos" : "Mise à jour et à propos") != NULL &&
                      find_text(page, width < 640 ? "Radio" : "Radio LoRa") != NULL && find_text(page, "Ne pas déranger") != NULL);
                CHECK(find_text(page, width < 640 ? LV_SYMBOL_EDIT : "MODIFIER") != NULL && find_text(page, "Thème") != NULL);
                CHECK(find_text(page, "À venir : configuration MeshCore, paramètres LoRa, informations de connexion.") == NULL);
            }
        }
        /* Native programmatic API and very fast changes also pause synchronously. */
        for(unsigned int i = 0; i < 100; ++i) {
            lv_tabview_set_active(navigation, i % MESHCORE_TAB_COUNT, LV_ANIM_OFF);
            CHECK(meshcore_radar_snapshot(radar, &after));
            CHECK(after.running == (i % MESHCORE_TAB_COUNT == MESHCORE_TAB_HOME));
        }
        /* Scroll-driven selection (the same content events as a swipe). */
        lv_obj_scroll_to_y(content, lv_obj_get_height(content) * MESHCORE_TAB_MAP, LV_ANIM_OFF);
        CHECK(lv_tabview_get_tab_active(navigation) == MESHCORE_TAB_MAP);
        CHECK(meshcore_radar_snapshot(radar, &after) && !after.running);
        lv_obj_scroll_to_y(content, 0, LV_ANIM_OFF);
        CHECK(lv_tabview_get_tab_active(navigation) == MESHCORE_TAB_HOME);
        CHECK(meshcore_radar_snapshot(radar, &after) && after.running);
        lv_tabview_set_active(navigation, MESHCORE_TAB_MAP, LV_ANIM_ON);
        CHECK(meshcore_radar_snapshot(radar, &after) && !after.running);
        advance(2000);
        lv_tabview_set_active(navigation, MESHCORE_TAB_HOME, LV_ANIM_ON);
        CHECK(meshcore_radar_snapshot(radar, &after));
        CHECK(after.running == lv_obj_is_visible(home));
        advance(2000);
        CHECK(meshcore_radar_snapshot(radar, &after) && after.running);
        if(cycle % 2 == 0) {
            /* Delete during an unfinished page transition. */
            lv_tabview_set_active(navigation, MESHCORE_TAB_MAP, LV_ANIM_ON);
            advance(40);
        }
        lv_obj_delete(navigation);
        CHECK(timer_count() == timers);
        advance(1000); /* A freed radar must never be called again. */
        CHECK(lv_obj_get_child_count(screen) == 0);
        CHECK(lv_mem_test() == LV_RESULT_OK);
    }
    lv_obj_t * navigation = meshcore_navigation_create(screen);
    CHECK(navigation != NULL);
    /* Individual child deletion must clear borrowed pointers as well. */
    lv_obj_t * home = meshcore_navigation_get_home(navigation);
    lv_obj_t * radar = meshcore_home_get_radar(home);
    lv_obj_delete(lv_obj_get_child(radar,0));
    meshcore_radar_snapshot_t intact;
    CHECK(meshcore_radar_snapshot(radar,&intact) && intact.running);
    CHECK(meshcore_navigation_get_home(navigation)==home);
    lv_obj_delete(radar);
    CHECK(meshcore_home_get_radar(home) == NULL);
    CHECK(meshcore_navigation_select(navigation, MESHCORE_TAB_MAP));
    CHECK(meshcore_navigation_select(navigation, MESHCORE_TAB_HOME));
    lv_obj_delete(home);
    CHECK(meshcore_navigation_get_home(navigation) == NULL);
    CHECK(meshcore_navigation_select(navigation, MESHCORE_TAB_SETTINGS));
    lv_display_delete(display);
    advance(1000);
}

/* Tab5 mode: a burst of model changes costs one deferred refresh; a
 * pending refresh dies with the navigation. */
static void check_deferred(void)
{
    lv_display_t * display = lv_display_create(1280, 720);
    CHECK(display != NULL);
    lv_display_delete_refr_timer(display);
    lv_obj_t * screen = lv_display_get_screen_active(display);
    static meshcore_model_t model;
    meshcore_model_init(&model);
    for(int round = 0; round < 2; ++round) {
        lv_obj_t * navigation = meshcore_navigation_create(screen);
        CHECK(navigation != NULL);
        CHECK(meshcore_navigation_bind_model(navigation, &model));
        meshcore_navigation_set_deferred(navigation, 100);
        unsigned int timers = timer_count();
        char name[24];
        for(int i = 0; i < 50; ++i) {
            snprintf(name, sizeof(name), "Nœud %d", round * 100 + i);
            CHECK(meshcore_model_set_self_name(&model, name));
        }
        CHECK(timer_count() == timers + 1);
        if(round == 0) {
            advance(120);
            CHECK(timer_count() == timers);
            lv_obj_update_layout(navigation);
            CHECK(find_text(navigation, name) != NULL);
            CHECK(meshcore_navigation_bind_model(navigation, NULL));
        }
        lv_obj_delete(navigation); /* round 1: with its refresh pending */
        CHECK(timer_count() <= timers);
        advance(200);
    }
    lv_display_delete(display);
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_now);
    CHECK(meshcore_navigation_create(NULL) == NULL);
    CHECK(!meshcore_navigation_select(NULL, 0));
    unsigned int timers = timer_count();
    check_navigation(1280, 720);
    check_navigation(320, 480);
    check_navigation(1024, 576); /* smaller landscape screen (layout kept from 0.9.0) */
    check_deferred();
    CHECK(timer_count() == timers);
    lv_deinit();
    puts("Navigation: map/settings, bounds, rapid changes, pause/resume and timer lifetime passed");
    return EXIT_SUCCESS;
}
