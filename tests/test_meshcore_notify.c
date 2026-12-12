/* New message banner: shown over any page, history ignored, counts,
 * several conversations, tap opens, not while reading, hides by itself,
 * cleared data, Ne pas déranger, lifetime. */
#include "app/meshcore_seen.h"
#include "ui_test_helpers.h"
#include "ui/meshcore_device.h"
#include "ui/meshcore_messages.h"
#include "ui/meshcore_navigation.h"
#include "ui/meshcore_notify.h"
#include <string.h>

static uint32_t now;
static uint32_t clock_now(void) { return now; }

static void run(uint32_t elapsed)
{
    for (uint32_t done = 0; done < elapsed; done += 50U) {
        now += 50U;
        lv_timer_handler();
    }
}

static meshcore_model_t model;

static meshcore_sound_t last_sound = MESHCORE_SOUND_COUNT;
static unsigned int last_volume;

static bool record_sound(meshcore_sound_t sound, unsigned int volume)
{
    last_sound = sound;
    last_volume = volume;
    return true;
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_now);
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    unsigned int timers = timer_count();

    meshcore_model_init(&model);
    size_t pub = 0, ana = 0;
    CHECK(meshcore_model_add_conversation(&model, MESHCORE_CONVERSATION_CHANNEL, "Public", NULL, 0, &pub));
    uint8_t key[MESHCORE_MODEL_KEY_PREFIX] = {1, 2, 3, 4, 5, 6};
    CHECK(meshcore_model_add_conversation(&model, MESHCORE_CONVERSATION_DIRECT, "Ana", key, 0, &ana));
    CHECK(meshcore_model_receive_message(&model, pub, "Bob", "déjà là", 1, 10)); /* history */

    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav && meshcore_navigation_bind_model(nav, &model));
    lv_obj_t *notify = meshcore_navigation_get_notify(nav);
    CHECK(notify && lv_obj_get_parent(notify) == lv_display_get_layer_top(display));
    meshcore_notify_snapshot_t n;
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible); /* nothing for history */

    /* One message in a channel, seen from Options. */
    meshcore_device_set_sound_hook(record_sound);
    unsigned int sounds = meshcore_device_sounds();
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_SETTINGS));
    CHECK(meshcore_model_receive_message(&model, pub, "Bob", "Salut la compagnie", 2, 20));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.visible && n.count == 1 && n.conversation == pub);
    /* 0.9.0: its chime, at the volume of the prefs (60 by default). */
    CHECK(meshcore_device_sounds() == sounds + 1 && last_sound == MESHCORE_SOUND_MESSAGE && last_volume == 60);
    CHECK(strcmp(n.title, "Nouveau message • Public") == 0 && strcmp(n.text, "Bob : Salut la compagnie") == 0);
    /* A second one there adds up; then one from Ana mixes places. */
    CHECK(meshcore_model_receive_message(&model, pub, "Eve", "Re", 2, 30));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.count == 2 && strcmp(n.title, "2 nouveaux messages • Public") == 0);
    CHECK(meshcore_model_receive_message(&model, ana, NULL, "Tu es là ?", 0, 40));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.count == 3 && n.conversation == ana);
    CHECK(strcmp(n.title, "3 nouveaux messages • dernier : Ana") == 0 && strcmp(n.text, "Tu es là ?") == 0);
    /* Hides by itself. */
    run(MESHCORE_NOTIFY_SHOW_MS + 100U);
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible && n.count == 0);
    /* Ne pas déranger: no banner, the message waits unread. */
    meshcore_prefs_t prefs = *meshcore_device_prefs();
    prefs.dnd = true;
    meshcore_device_set_prefs(&prefs);
    sounds = meshcore_device_sounds();
    CHECK(meshcore_model_receive_message(&model, ana, NULL, "Silence ?", 0, 45));
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible && n.count == 0);
    CHECK(meshcore_device_sounds() == sounds); /* and no chime */
    CHECK(!meshcore_device_play(MESHCORE_SOUND_MESSAGE, false) && meshcore_device_play(MESHCORE_SOUND_MESSAGE, true));
    prefs.dnd = false;
    meshcore_device_set_prefs(&prefs);

    /* Tap: opens the conversation; then no banner for it while it is read. */
    CHECK(meshcore_model_receive_message(&model, ana, NULL, "Allô", 0, 50));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.visible && strcmp(n.title, "Nouveau message • Ana") == 0);
    lv_obj_send_event(notify, LV_EVENT_CLICKED, NULL);
    meshcore_messages_snapshot_t m;
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);
    CHECK(lv_tabview_get_tab_active(nav) == MESHCORE_TAB_MESSAGES);
    CHECK(meshcore_messages_snapshot(meshcore_navigation_get_messages(nav), &m) && m.open && m.conversation == ana);
    CHECK(meshcore_model_receive_message(&model, ana, NULL, "Je t'attends", 0, 60));
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);
    /* ... but a message elsewhere still shows. */
    CHECK(meshcore_model_receive_message(&model, pub, "Bob", "Et ici", 1, 70));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.visible && n.conversation == pub && n.count == 1);
    meshcore_notify_hide(notify);
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);

    /* Outgoing messages never show; cleared data starts again quietly. */
    uint32_t id = 0;
    CHECK(meshcore_model_send_message(&model, pub, "Moi", 80, &id));
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);
    CHECK(meshcore_model_clear_conversation(&model, pub) && meshcore_model_clear_conversation(&model, ana));
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);
    CHECK(meshcore_model_receive_message(&model, pub, "Bob", "Nouveau départ", 1, 90));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.visible && strcmp(n.text, "Bob : Nouveau départ") == 0);
    /* A long text stays on one line. */
    char text[MESHCORE_MODEL_TEXT_SIZE];
    memset(text, 'a', sizeof(text) - 1U);
    text[sizeof(text) - 1U] = '\0';
    CHECK(meshcore_model_receive_message(&model, pub, "Bob", text, 1, 100));
    lv_obj_update_layout(notify);
    CHECK(lv_obj_get_height(notify) < 120);

    /* New contact (0.8.0): a node heard for the first time. */
    meshcore_notify_hide(notify);
    meshcore_node_t relay = {.key = {0xC0, 1, 2, 3, 4, 5}, .name = "Relais Escassefort",
                             .type = MESHCORE_NODE_REPEATER, .last_heard_ms = 120};
    CHECK(meshcore_model_heard_node(&model, &relay) && meshcore_model_new_contact(&model, relay.key, 120));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.visible && n.contact && last_sound == MESHCORE_SOUND_CONTACT);
    CHECK(strcmp(n.title, "Nouveau contact • Relais Escassefort") == 0 &&
          strcmp(n.text, "Répéteur entendu pour la première fois") == 0);
    /* A message replaces it; a new contact never covers a message. */
    CHECK(meshcore_model_receive_message(&model, pub, "Bob", "Vu le relais ?", 1, 130));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.visible && !n.contact && n.count == 1);
    meshcore_node_t eve = {.key = {0xC1, 1, 2, 3, 4, 5}, .name = "Eve", .type = MESHCORE_NODE_CHAT,
                           .last_heard_ms = 140, .pending = true};
    CHECK(meshcore_model_heard_node(&model, &eve) && meshcore_model_new_contact(&model, eve.key, 140));
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.contact);
    /* Off, or Ne pas déranger: nothing. */
    meshcore_notify_hide(notify);
    prefs = *meshcore_device_prefs();
    prefs.new_contact_alert = false;
    meshcore_device_set_prefs(&prefs);
    eve.key[0] = 0xC2;
    CHECK(meshcore_model_heard_node(&model, &eve) && meshcore_model_new_contact(&model, eve.key, 150));
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);
    prefs.new_contact_alert = true;
    prefs.dnd = true;
    meshcore_device_set_prefs(&prefs);
    eve.key[0] = 0xC3;
    CHECK(meshcore_model_heard_node(&model, &eve) && meshcore_model_new_contact(&model, eve.key, 160));
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);
    prefs.dnd = false;
    /* Sons off, or volume 0: silent banners. */
    prefs.sound = false;
    meshcore_device_set_prefs(&prefs);
    CHECK(!meshcore_device_play(MESHCORE_SOUND_MESSAGE, false));
    prefs.sound = true;
    prefs.volume = 0;
    meshcore_device_set_prefs(&prefs);
    CHECK(!meshcore_device_play(MESHCORE_SOUND_MESSAGE, true));
    prefs.volume = 60;
    meshcore_device_set_prefs(&prefs);
    /* Tap: Contacts, on that node (a repeater: its sheet; a companion
     * would open its conversation, as a tap on its row). */
    eve.key[0] = 0xC4;
    eve.type = MESHCORE_NODE_REPEATER;
    CHECK(meshcore_model_heard_node(&model, &eve) && meshcore_model_new_contact(&model, eve.key, 170));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.visible && n.contact && strstr(n.text, "pas encore") != NULL);
    lv_obj_send_event(notify, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);
    CHECK(lv_tabview_get_tab_active(nav) == MESHCORE_TAB_CONTACTS);
    /* Once per node (0.8.2): the same node "new" again (a restart: the
     * radio does not keep it) gives no banner; the list survives on the
     * card. */
    CHECK(meshcore_seen_check_and_add(eve.key)); /* already announced */
    CHECK(meshcore_model_new_contact(&model, eve.key, 180));
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);
    meshcore_notify_hide(notify);

    /* Unbinding hides; deleting the navigation deletes the banner and its timer. */
    CHECK(meshcore_navigation_bind_model(nav, NULL));
    CHECK(meshcore_notify_snapshot(notify, &n) && !n.visible);
    CHECK(meshcore_navigation_bind_model(nav, &model));
    CHECK(meshcore_model_receive_message(&model, pub, "Bob", "Dernier", 1, 110));
    CHECK(meshcore_notify_snapshot(notify, &n) && n.visible);
    uint32_t children = lv_obj_get_child_count(lv_display_get_layer_top(display));
    lv_obj_delete(nav);
    CHECK(lv_obj_get_child_count(lv_display_get_layer_top(display)) == children - 1U);
    CHECK(timer_count() == timers);
    lv_display_delete(display);
    CHECK(lv_mem_test() == LV_RESULT_OK);
    lv_deinit();
    puts("New message banner: history, counts, places, tap, reading, timeout, clear, lifetime passed");
    return EXIT_SUCCESS;
}
