#include "ui/meshcore_keyboard.h"
/* Messages screen: filters, conversation view, MeshCore byte limits,
 * keyboard, send, acknowledgement, resend by long press, lifetime. */
#include "ui_test_helpers.h"
#include "ui/meshcore_channel_sheet.h"
#include "ui/meshcore_messages.h"
#include "ui/meshcore_scanner.h"
#include "app/meshcore_channel.h"
#include "ui/meshcore_navigation.h"
#include "ui/meshcore_workspace.h"
#include "app/meshcore_sim.h"
#include <stdint.h>

static uint32_t now;
static uint32_t clock_now(void) { return now; }
static meshcore_model_t model;
static meshcore_sim_t sim;

static void run(uint32_t elapsed)
{
    meshcore_sim_advance(&sim, elapsed);
    now += elapsed;
    lv_timer_handler();
}

/* Label showing text, whole or cut with dots (one-line rows): LVGL rewrites
 * the end of a cut label as "...". */
static lv_obj_t *find_shown(lv_obj_t *root, const char *text)
{
    if (lv_obj_check_type(root, &lv_label_class)) {
        const char *shown = lv_label_get_text(root);
        size_t n = strlen(shown);
        if (strcmp(shown, text) == 0 ||
            (n > 3 && strcmp(shown + n - 3, "...") == 0 && strncmp(shown, text, n - 3) == 0))
            return root;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = find_shown(lv_obj_get_child(root, (int32_t)i), text);
        if (found)
            return found;
    }
    return NULL;
}

static lv_obj_t *find_class(lv_obj_t *root, const lv_obj_class_t *cls)
{
    if (lv_obj_check_type(root, cls))
        return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = find_class(lv_obj_get_child(root, (int32_t)i), cls);
        if (found)
            return found;
    }
    return NULL;
}

/* First object of that class outside hidden branches. */
static lv_obj_t *find_visible_class(lv_obj_t *root, const lv_obj_class_t *cls)
{
    if (lv_obj_is_hidden(root))
        return NULL;
    if (lv_obj_check_type(root, cls))
        return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = find_visible_class(lv_obj_get_child(root, (int32_t)i), cls);
        if (found)
            return found;
    }
    return NULL;
}

/* The clickable bubble carrying a message id (failed own messages only). */
static lv_obj_t *find_bubble(lv_obj_t *root, uint32_t id)
{
    if (lv_obj_is_clickable(root) && (uint32_t)(uintptr_t)lv_obj_get_user_data(root) == id &&
        lv_obj_get_child_count(root) == 1 && lv_obj_check_type(lv_obj_get_child(root, 0), &lv_label_class))
        return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = find_bubble(lv_obj_get_child(root, (int32_t)i), id);
        if (found)
            return found;
    }
    return NULL;
}

/* List row of a conversation (rows keep their index as user data). */
static lv_obj_t *row_of(lv_obj_t *list, size_t conversation)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(list); ++i) {
        lv_obj_t *row = lv_obj_get_child(list, (int32_t)i);
        if (lv_obj_is_clickable(row) && (size_t)(uintptr_t)lv_obj_get_user_data(row) == conversation)
            return row;
    }
    return NULL;
}

static size_t conversation_named(const char *name)
{
    for (size_t i = 0; i < meshcore_model_conversation_count(&model); ++i)
        if (strcmp(meshcore_model_conversation(&model, i)->name, name) == 0)
            return i;
    return SIZE_MAX;
}

static const meshcore_message_t *last_of(size_t conversation)
{
    const meshcore_conversation_t *c = meshcore_model_conversation(&model, conversation);
    return meshcore_model_message(&model, conversation, c->count - 1U);
}

static const char *card_value(lv_obj_t *workspace, unsigned int index)
{
    lv_obj_t *slot = meshcore_workspace_card(workspace, index);
    lv_obj_t *card = lv_obj_get_child(lv_obj_get_child(slot, 0), 0);
    return lv_label_get_text(lv_obj_get_child(card, 1));
}

static void press_key(lv_obj_t *keyboard, const char *key)
{
    const char *const *map = lv_keyboard_get_map_array(keyboard);
    uint32_t id = 0;
    for (size_t i = 0; map[i][0] != '\0'; ++i) {
        if (strcmp(map[i], "\n") == 0)
            continue;
        if (strcmp(map[i], key) == 0) {
            lv_buttonmatrix_set_selected_button(keyboard, id);
            lv_obj_send_event(keyboard, LV_EVENT_VALUE_CHANGED, NULL);
            return;
        }
        ++id;
    }
    fprintf(stderr, "Key not found: %s\n", key);
    CHECK(false);
}

static void test_status_texts(void)
{
    meshcore_model_init(&model);
    uint8_t key[MESHCORE_MODEL_KEY_PREFIX] = {9};
    size_t pub = 0, dm = 0, room = 0;
    char out[MESHCORE_MESSAGES_STATUS_SIZE];
    CHECK(meshcore_model_add_conversation(&model, MESHCORE_CONVERSATION_CHANNEL, "Public", NULL, 0, &pub));
    CHECK(meshcore_model_add_conversation(&model, MESHCORE_CONVERSATION_DIRECT, "Alpha", key, 0, &dm));
    key[0] = 10;
    CHECK(meshcore_model_add_conversation(&model, MESHCORE_CONVERSATION_ROOM, "Salon", key, 0, &room));
    meshcore_device_status_t d;
    memset(&d, 0, sizeof(d));
    d.has_clock = true;
    d.hour = 14;
    d.minute = 30;
    CHECK(meshcore_model_set_device(&model, &d) && meshcore_model_set_time(&model, 600000));
    CHECK(meshcore_model_receive_message(&model, pub, "Bravo", "a", 0, 600000));
    meshcore_messages_status_text(&model, pub, last_of(pub), out);
    CHECK(strcmp(out, "14:30 • direct") == 0);
    CHECK(meshcore_model_receive_message(&model, pub, "Bravo", "b", 1, 600000 - 120000));
    meshcore_messages_status_text(&model, pub, last_of(pub), out);
    CHECK(strcmp(out, "14:28 • 1 saut") == 0);
    CHECK(meshcore_model_receive_message(&model, room, "Bravo", "c", 3, 600000));
    meshcore_messages_status_text(&model, room, last_of(room), out);
    CHECK(strcmp(out, "14:30 • 3 sauts") == 0);
    CHECK(meshcore_model_receive_message(&model, room, "Bravo", "d", -1, 600000));
    meshcore_messages_status_text(&model, room, last_of(room), out);
    CHECK(strcmp(out, "14:30") == 0);
    uint32_t id = 0;
    CHECK(meshcore_model_send_message(&model, room, "e", 600000, &id));
    meshcore_messages_status_text(&model, room, last_of(room), out);
    CHECK(strcmp(out, "14:30 • envoi…") == 0);
    CHECK(meshcore_model_take_outgoing(&model, &id) && meshcore_model_message_result(&model, id, MESHCORE_MESSAGE_SENT, 1));
    meshcore_messages_status_text(&model, room, last_of(room), out);
    CHECK(strcmp(out, "14:30 • envoyé au salon " LV_SYMBOL_OK) == 0);
    CHECK(meshcore_model_send_message(&model, pub, "f", 600000, &id) && meshcore_model_take_outgoing(&model, &id));
    CHECK(meshcore_model_message_result(&model, id, MESHCORE_MESSAGE_SENT, 1));
    meshcore_messages_status_text(&model, pub, last_of(pub), out);
    CHECK(strcmp(out, "14:30 • diffusé " LV_SYMBOL_OK) == 0);
    CHECK(meshcore_model_send_message(&model, dm, "g", 600000, &id) && meshcore_model_take_outgoing(&model, &id));
    CHECK(meshcore_model_message_result(&model, id, MESHCORE_MESSAGE_SENT, 1));
    meshcore_messages_status_text(&model, dm, last_of(dm), out);
    CHECK(strcmp(out, "14:30 • envoyé " LV_SYMBOL_OK) == 0); /* transmitted, ack awaited */
    CHECK(meshcore_model_message_result(&model, id, MESHCORE_MESSAGE_FAILED, 1));
    meshcore_messages_status_text(&model, dm, last_of(dm), out);
    CHECK(strcmp(out, "14:30 • non reçu • appui long pour renvoyer") == 0);
    CHECK(meshcore_model_resend_message(&model, id, 600000) && meshcore_model_take_outgoing(&model, &id));
    CHECK(meshcore_model_message_result(&model, id, MESHCORE_MESSAGE_DELIVERED, 1));
    meshcore_messages_status_text(&model, dm, last_of(dm), out);
    CHECK(strcmp(out, "14:30 • reçu " LV_SYMBOL_OK LV_SYMBOL_OK " • 2 essais") == 0);
    /* Without a device clock: an age. */
    d.has_clock = false;
    CHECK(meshcore_model_set_device(&model, &d) && meshcore_model_set_time(&model, 600000 + 5U * 60000U));
    meshcore_messages_status_text(&model, dm, last_of(dm), out);
    CHECK(strncmp(out, "il y a 5 min", 12) == 0);
}

static void test_screen(int32_t width, int32_t height)
{
    lv_display_t *display = lv_display_create(width, height);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    unsigned int timers = timer_count();
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    CHECK(nav);
    lv_obj_t *messages = meshcore_navigation_get_messages(nav);
    lv_obj_t *workspace = lv_obj_get_child(lv_obj_get_child(lv_tabview_get_content(nav), MESHCORE_TAB_MESSAGES), 0);
    CHECK(messages && workspace);
    meshcore_messages_snapshot_t snap;
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.open && snap.rows == 0 &&
          snap.filter == MESHCORE_CONVERSATION_DIRECT);
    CHECK(find_text(messages, "Aucune conversation • Messages directs : accusé de réception à la livraison"));

    CHECK(meshcore_sim_start(&sim, &model, MESHCORE_SIM_NORMAL, 5));
    CHECK(meshcore_navigation_bind_model(nav, &model));
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_MESSAGES));
    lv_obj_update_layout(nav);
    run(10);
    bool compact = width < 640;
    /* DM filter at start: newest first, unread badge, two unread DMs. */
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.rows == 2);
    CHECK(strcmp(card_value(workspace, 1), "2") == 0 && strcmp(card_value(workspace, 0), "2") == 0 &&
          strcmp(card_value(workspace, 2), "1") == 0);
    CHECK(meshcore_workspace_card_selected(workspace) == 1);
    lv_obj_t *first = lv_obj_get_child(messages, 0);
    CHECK(find_text(first, "Portable Alpha") && find_shown(first, "Je te préviens quand je redescends.") &&
          find_text(first, "2"));
    CHECK(find_shown(lv_obj_get_child(messages, 1), "Vous : Merci, je vérifie la télémétrie."));
    CHECK(find_text(messages, "Messages directs : accusé de réception à la livraison • données fictives"));
    /* Cards are filters. */
    lv_obj_send_event(meshcore_workspace_card(workspace, 0), LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.filter == MESHCORE_CONVERSATION_CHANNEL && snap.rows == 2);
    CHECK(meshcore_workspace_card_selected(workspace) == 0 && find_text(messages, "Bravo : Ici aussi, signal faible mais lisible.") == NULL);
    CHECK(find_shown(messages, "Portable Bravo : Ici aussi, signal faible mais lisible."));
    meshcore_messages_set_filter(messages, MESHCORE_CONVERSATION_ROOM);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.rows == 1 && meshcore_workspace_card_selected(workspace) == 2);
    /* A model change that the list does not show rebuilds nothing. */
    lv_obj_t *row = lv_obj_get_child(messages, 0);
    run(11000); /* clock step notification */
    CHECK(lv_obj_get_child(messages, 0) == row);
    meshcore_messages_set_filter(messages, MESHCORE_CONVERSATION_DIRECT);

    /* Opening a conversation covers the page and reads it. */
    /* Long press on a row: "Supprimer l'historique", confirmed, this device only. */
    lv_obj_t *body = lv_obj_get_parent(messages), *scrim_list = lv_obj_get_child(body, 1);
    meshcore_messages_set_filter(messages, MESHCORE_CONVERSATION_CHANNEL);
    size_t team = conversation_named("Équipe secours");
    lv_obj_t *team_row = row_of(messages, team);
    CHECK(team_row != NULL && meshcore_model_conversation(&model, team)->count == 2);
    lv_obj_send_event(team_row, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(team_row, LV_EVENT_CLICKED, NULL); /* release after a long press: no opening */
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.list_menu && !snap.list_confirm && !snap.open &&
          snap.list_menu_conversation == team && lv_obj_has_state(team_row, LV_STATE_CHECKED));
    lv_obj_t *hint = find_text(body, "Sur cet appareil uniquement : les autres membres gardent leurs messages.");
    CHECK(hint != NULL);
    lv_obj_t *sheet = lv_obj_get_parent(lv_obj_get_parent(hint));
    lv_obj_update_layout(nav);
    check_inside(sheet, body);
    lv_obj_send_event(scrim_list, LV_EVENT_PRESSED, NULL); /* tap outside cancels */
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.list_menu && !lv_obj_has_state(team_row, LV_STATE_CHECKED));
    CHECK(meshcore_model_conversation(&model, team)->count == 2);
    lv_obj_t *clear = lv_obj_get_parent(find_text(body, LV_SYMBOL_TRASH "  Supprimer l’historique"));
    lv_obj_t *cancel = lv_obj_get_parent(find_text(body, "Annuler"));
    lv_obj_t *erase = lv_obj_get_parent(find_text(body, LV_SYMBOL_TRASH "  Effacer"));
    CHECK(clear && cancel && erase);
    lv_obj_send_event(team_row, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(clear, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.list_menu && snap.list_confirm);
    CHECK(find_text(body, "« Équipe secours » : 2 messages effacés de cet appareil.\n"
                          "Sur cet appareil uniquement : les autres membres gardent leurs messages."));
    lv_obj_update_layout(nav);
    check_inside(sheet, body);
    lv_obj_send_event(cancel, LV_EVENT_CLICKED, NULL); /* Annuler keeps everything */
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.list_menu);
    CHECK(meshcore_model_conversation(&model, team)->count == 2);
    lv_obj_send_event(team_row, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(clear, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(erase, LV_EVENT_CLICKED, NULL); /* Effacer */
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.list_menu && snap.rows == 2);
    CHECK(meshcore_model_conversation(&model, team)->count == 0 && find_text(row_of(messages, team), "Aucun message"));
    CHECK(meshcore_model_conversation(&model, conversation_named("Public"))->count == 3); /* others untouched */
    lv_obj_send_event(row_of(messages, team), LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(clear, LV_EVENT_CLICKED, NULL);
    CHECK(find_text(body, "« Équipe secours » ne contient aucun message.\n"
                          "Sur cet appareil uniquement : les autres membres gardent leurs messages."));
    meshcore_messages_set_filter(messages, MESHCORE_CONVERSATION_ROOM); /* changing filter dismisses */
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.list_menu);
    lv_obj_send_event(row_of(messages, conversation_named("Salon Atelier")), LV_EVENT_LONG_PRESSED, NULL);
    CHECK(find_text(body, "Sur cet appareil uniquement : le serveur du salon garde son historique."));
    meshcore_messages_close(messages); /* leaving the tab dismisses too */
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.list_menu);

    /* Deleting a conversation: the room leaves the radio's contacts once
     * confirmed; Annuler keeps it. */
    meshcore_messages_set_filter(messages, MESHCORE_CONVERSATION_ROOM);
    size_t salon = conversation_named("Salon Atelier"), total = meshcore_model_conversation_count(&model);
    lv_obj_send_event(row_of(messages, salon), LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_t *remove = lv_obj_get_parent(find_text(body, LV_SYMBOL_CLOSE "  Retirer la room"));
    CHECK(remove != NULL && !lv_obj_is_hidden(remove));
    lv_obj_update_layout(nav);
    check_inside(sheet, body);
    lv_obj_send_event(remove, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.list_confirm && snap.list_remove);
    CHECK(find_text(body, "Retirer la room ?") && find_text(body, LV_SYMBOL_CLOSE "  Retirer"));
    lv_obj_update_layout(nav);
    check_inside(sheet, body);
    lv_obj_send_event(cancel, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_remove_state(&model) == MESHCORE_ACTION_IDLE && meshcore_model_conversation_count(&model) == total);
    lv_obj_send_event(row_of(messages, salon), LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(remove, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(erase, LV_EVENT_CLICKED, NULL); /* the action button, now "Retirer" */
    CHECK(meshcore_model_remove_state(&model) == MESHCORE_ACTION_QUEUED && meshcore_model_conversation_count(&model) == total);
    run(MESHCORE_SIM_REMOVE_MS + 20U);
    run(10);
    CHECK(meshcore_model_conversation_count(&model) == total - 1U && conversation_named("Salon Atelier") == SIZE_MAX);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.rows == 0);
    /* The history confirmation gets its own words back. */
    meshcore_messages_set_filter(messages, MESHCORE_CONVERSATION_CHANNEL);
    lv_obj_send_event(row_of(messages, conversation_named("Public")), LV_EVENT_LONG_PRESSED, NULL);
    CHECK(find_text(body, LV_SYMBOL_CLOSE "  Supprimer le canal"));
    lv_obj_send_event(clear, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.list_confirm && !snap.list_remove);
    CHECK(find_text(body, "Supprimer l’historique ?") && find_text(body, LV_SYMBOL_TRASH "  Effacer"));
    meshcore_messages_close(messages);
    meshcore_messages_set_filter(messages, MESHCORE_CONVERSATION_DIRECT);
    lv_obj_send_event(row_of(messages, conversation_named("Base Atelier")), LV_EVENT_LONG_PRESSED, NULL);
    CHECK(find_text(body, "Sur cet appareil uniquement : Base Atelier garde ses messages."));
    lv_obj_send_event(scrim_list, LV_EVENT_PRESSED, NULL);

    size_t alpha = conversation_named("Portable Alpha");
    lv_obj_send_event(lv_obj_get_child(messages, 0), LV_EVENT_CLICKED, NULL); /* not a tap: nothing */
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.open);
    lv_obj_send_event(lv_obj_get_child(messages, 0), LV_EVENT_SHORT_CLICKED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.open && snap.conversation == alpha && snap.bubbles == 3);
    CHECK(meshcore_workspace_is_staged(workspace) && meshcore_model_unread(&model) == 0);
    CHECK(strcmp(card_value(workspace, 1), "0") == 0);
    lv_obj_t *stage = meshcore_workspace_stage(workspace);
    lv_obj_update_layout(nav);
    check_inside(stage, workspace);
    CHECK(find_text(stage, "Portable Alpha") && find_text(stage, "Oui, j’y reste jusqu’à 16 h."));
    CHECK(snap.text_limit == MESHCORE_MODEL_DIRECT_TEXT_MAX);

    /* Input: MeshCore counts bytes; an insertion past the limit is refused. */
    lv_obj_t *input = find_class(stage, &lv_textarea_class), *keyboard = meshcore_keyboard_find(stage);
    CHECK(input && keyboard && lv_obj_is_hidden(keyboard));
    char text[200];
    memset(text, 'a', 150);
    text[150] = '\0';
    lv_textarea_add_text(input, text);
    lv_textarea_add_text(input, "bbbbbbbbbb");
    CHECK(strlen(lv_textarea_get_text(input)) == 150);
    lv_textarea_add_text(input, "cccccccc");
    CHECK(strlen(lv_textarea_get_text(input)) == 158 && find_text(stage, "158/158"));
    lv_textarea_add_text(input, "d");
    CHECK(strlen(lv_textarea_get_text(input)) == 158);
    lv_textarea_set_text(input, "");
    for (int i = 0; i < 80; ++i)
        lv_textarea_add_text(input, "é");
    CHECK(strlen(lv_textarea_get_text(input)) == 158); /* 79 two-byte letters */
    lv_textarea_set_text(input, "");
    CHECK(find_text(stage, "0/158"));

    /* Keyboard: one capital, letters, send. */
    lv_obj_send_event(input, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.keyboard && !lv_obj_is_hidden(keyboard));
    if(width >= 640) {
        /* Docked across the whole bottom of the screen, keys finger-sized;
         * the input stays above it. */
        lv_obj_update_layout(lv_obj_get_screen(keyboard));
        lv_area_t kb, in;
        lv_obj_get_coords(keyboard, &kb);
        lv_obj_get_coords(input, &in);
        CHECK(meshcore_keyboard_docked(keyboard) && lv_obj_get_parent(keyboard) == lv_obj_get_screen(stage));
        CHECK(kb.x1 == 0 && kb.x2 == width - 1 && kb.y2 == height - 1);
        CHECK(lv_area_get_height(&kb) == meshcore_keyboard_docked_height(lv_display_get_vertical_resolution(display)) && in.y2 < kb.y1);
    } else {
        CHECK(!meshcore_keyboard_docked(keyboard));
    }
    press_key(keyboard, LV_SYMBOL_UP);
    press_key(keyboard, "O");
    press_key(keyboard, "k");
    press_key(keyboard, "espace");
    press_key(keyboard, "?123");
    press_key(keyboard, "à");
    press_key(keyboard, "abc");
    press_key(keyboard, "x");
    press_key(keyboard, LV_SYMBOL_BACKSPACE);
    CHECK(strcmp(lv_textarea_get_text(input), "Ok à") == 0);
    press_key(keyboard, LV_SYMBOL_NEW_LINE);
    CHECK(strcmp(lv_textarea_get_text(input), "") == 0);
    const meshcore_message_t *sent = last_of(alpha);
    uint32_t id = sent->id;
    CHECK(strcmp(sent->text, "Ok à") == 0 && sent->status == MESHCORE_MESSAGE_PENDING);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.bubbles == 4);
    run(MESHCORE_SIM_TX_MS + 50U);
    CHECK(meshcore_model_find_message(&model, id, NULL)->status == MESHCORE_MESSAGE_SENT);
    CHECK(find_text(stage, "Ok à") && strstr(lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(
                                                                    find_text(stage, "Ok à"))), 1)),
                                             "envoyé " LV_SYMBOL_OK));
    run(MESHCORE_SIM_ACK_MS - MESHCORE_SIM_TX_MS);
    CHECK(meshcore_model_find_message(&model, id, NULL)->status == MESHCORE_MESSAGE_DELIVERED);
    /* The open conversation follows the model. */
    char status[MESHCORE_MESSAGES_STATUS_SIZE];
    meshcore_messages_status_text(&model, alpha, meshcore_model_find_message(&model, id, NULL), status);
    CHECK(strstr(status, "reçu") && find_text(stage, status));
    press_key(keyboard, LV_SYMBOL_DOWN);
    CHECK(lv_obj_is_hidden(keyboard));

    /* Lost acknowledgement, then resend from the long-press menu. */
    meshcore_sim_set_ack_loss(&sim, true);
    lv_textarea_set_text(input, "Tu me reçois ?");
    lv_obj_t *send = lv_obj_get_parent(find_text(stage, "ENVOYER"));
    CHECK(send && !lv_obj_has_state(send, LV_STATE_DISABLED));
    lv_obj_send_event(send, LV_EVENT_CLICKED, NULL);
    id = last_of(alpha)->id;
    CHECK(lv_obj_has_state(send, LV_STATE_DISABLED)); /* input cleared */
    run(MESHCORE_SIM_ACK_MS + 100U);
    CHECK(last_of(alpha)->status == MESHCORE_MESSAGE_FAILED);
    lv_obj_t *bubble = find_bubble(stage, id);
    CHECK(bubble != NULL);
    lv_obj_send_event(bubble, LV_EVENT_LONG_PRESSED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.menu && snap.menu_message == id);
    lv_obj_t *resend = lv_obj_get_parent(find_text(stage, LV_SYMBOL_REFRESH "  Renvoyer"));
    CHECK(resend && !lv_obj_is_hidden(lv_obj_get_parent(resend)));
    lv_obj_update_layout(nav);
    check_inside(lv_obj_get_parent(resend), stage);
    /* Tap outside closes the menu; nothing is resent. */
    lv_obj_t *scrim = lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(resend)),
                                       (int32_t)lv_obj_get_index(lv_obj_get_parent(resend)) - 1);
    lv_obj_send_event(scrim, LV_EVENT_PRESSED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.menu && last_of(alpha)->status == MESHCORE_MESSAGE_FAILED);
    meshcore_sim_set_ack_loss(&sim, false);
    lv_obj_send_event(bubble, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(resend, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.menu);
    CHECK(last_of(alpha)->status == MESHCORE_MESSAGE_PENDING && last_of(alpha)->id == id);
    run(MESHCORE_SIM_ACK_MS + 100U);
    CHECK(last_of(alpha)->status == MESHCORE_MESSAGE_DELIVERED && last_of(alpha)->attempts == 2);
    meshcore_messages_status_text(&model, alpha, last_of(alpha), status);
    CHECK(find_text(stage, status) && strstr(status, "2 essais"));
    /* 0.6.9: delivered, its menu has Supprimer only; two touches delete it. */
    bubble = find_bubble(stage, id);
    CHECK(bubble != NULL);
    lv_obj_send_event(bubble, LV_EVENT_LONG_PRESSED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.menu && snap.menu_resend == NULL && snap.menu_delete);
    size_t before = meshcore_model_conversation(&model, alpha)->count;
    lv_obj_send_event(snap.menu_delete, LV_EVENT_CLICKED, NULL); /* first touch: Confirmer */
    CHECK(find_text(snap.menu_delete, LV_SYMBOL_TRASH "  Confirmer") != NULL);
    CHECK(meshcore_model_conversation(&model, alpha)->count == before);
    lv_obj_send_event(snap.menu_delete, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.menu);
    CHECK(meshcore_model_conversation(&model, alpha)->count == before - 1);
    CHECK(meshcore_model_find_message(&model, id, NULL) == NULL && find_bubble(stage, id) == NULL);
    /* A received message has the menu too. */
    const meshcore_message_t *got = meshcore_model_message(&model, alpha, 0);
    CHECK(got != NULL);
    bubble = find_bubble(stage, got->id);
    CHECK(bubble != NULL);
    lv_obj_send_event(bubble, LV_EVENT_LONG_PRESSED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.menu && snap.menu_message == got->id && !snap.menu_resend);
    lv_obj_send_event(scrim, LV_EVENT_PRESSED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.menu);

    /* A message arriving in the open conversation is read, later. */
    CHECK(meshcore_model_receive_message(&model, alpha, NULL, "Je redescends.", 1, meshcore_sim_clock(&sim)));
    CHECK(meshcore_model_unread(&model) == 1 && find_text(stage, "Je redescends."));
    run(5);
    CHECK(meshcore_model_unread(&model) == 0);

    /* Back, then leaving the tab, return to the list. */
    lv_obj_send_event(lv_obj_get_parent(find_text(stage, LV_SYMBOL_LEFT "  Retour")), LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.open && snap.rows == 2 && !snap.keyboard);
    CHECK(!meshcore_workspace_is_staged(workspace) && lv_obj_is_hidden(stage));
    CHECK(find_text(lv_obj_get_child(messages, 0), "Je redescends."));
    CHECK(meshcore_messages_open(messages, conversation_named("Public")));
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.text_limit == 150); /* "T5 Démo: " */
    CHECK(find_text(stage, "Relais Crête") && find_text(stage, "Test de portée depuis la crête, quelqu’un me reçoit ?"));
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_HOME));
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.open && !meshcore_workspace_is_staged(workspace));
    CHECK(!meshcore_messages_open(messages, 99));

    /* Unbinding empties the list; the screen goes away with the navigation. */
    CHECK(meshcore_navigation_bind_model(nav, NULL));
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.rows == 0);
    (void)compact;
    lv_obj_delete(nav);
    CHECK(timer_count() == timers);
    lv_display_delete(display);
}

static void click(lv_obj_t *obj)
{
    CHECK(obj != NULL);
    lv_obj_send_event(obj, LV_EVENT_CLICKED, NULL);
}

/* Clickable ancestor of the label showing text. */
static lv_obj_t *button_of(lv_obj_t *root, const char *text)
{
    lv_obj_t *label = find_text(root, text);
    CHECK(label != NULL);
    lv_obj_t *b = lv_obj_get_parent(label);
    while (b != NULL && !lv_obj_is_clickable(b))
        b = lv_obj_get_parent(b);
    return b;
}

/* Visible text areas under root, in tree order. */
static void collect_fields(lv_obj_t *root, lv_obj_t **out, int *count)
{
    if (lv_obj_is_hidden(root))
        return;
    if (lv_obj_check_type(root, &lv_textarea_class)) {
        if (*count < 4)
            out[(*count)++] = root;
        return;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i)
        collect_fields(lv_obj_get_child(root, (int32_t)i), out, count);
}

static lv_obj_t *field_of(lv_obj_t *root, int index)
{
    lv_obj_t *fields[4] = {NULL};
    int count = 0;
    collect_fields(root, fields, &count);
    return index < count ? fields[index] : NULL;
}

static void test_channels_and_sharing(int32_t width, int32_t height)
{
    lv_display_t *display = lv_display_create(width, height);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    unsigned int timers = timer_count();
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    lv_obj_t *messages = meshcore_navigation_get_messages(nav);
    lv_obj_t *workspace = lv_obj_get_child(lv_obj_get_child(lv_tabview_get_content(nav), MESHCORE_TAB_MESSAGES), 0);
    CHECK(nav && messages && workspace);
    CHECK(meshcore_sim_start(&sim, &model, MESHCORE_SIM_NORMAL, 5));
    CHECK(meshcore_navigation_bind_model(nav, &model));
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_MESSAGES));
    run(1300); /* past the entrance animation */
    lv_obj_update_layout(nav);
    meshcore_messages_snapshot_t snap;

    /* TOUT LU: shown while something is unread, gone once all is read. */
    lv_obj_t *read_all = meshcore_messages_header_button(messages, false);
    lv_obj_t *add = meshcore_messages_header_button(messages, true);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.read_all && meshcore_model_unread(&model) == 2);
    check_inside(read_all, workspace);
    check_inside(add, workspace);
    click(read_all);
    run(10);
    CHECK(meshcore_model_unread(&model) == 0 && meshcore_messages_snapshot(messages, &snap) && !snap.read_all);
    CHECK(lv_obj_is_hidden(read_all) && !lv_obj_is_hidden(add));
    lv_obj_update_layout(nav);
    check_inside(add, workspace);

    /* + CANAL: the four ways; Public is already there. */
    lv_obj_t *sheet = meshcore_messages_channel_sheet(messages);
    meshcore_channel_sheet_snapshot_t cs;
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && !cs.shown);
    click(add);
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && cs.shown && cs.step == MESHCORE_CHANNEL_SHEET_CHOOSE);
    CHECK(!cs.public_offered && find_text(sheet, "Déjà dans ta liste"));
    lv_obj_update_layout(nav);
    check_inside(sheet, workspace);
    check_tree(sheet);

    /* #hashtag: invalid name refused in place, then a valid one joined. */
    click(button_of(sheet, "#hashtag"));
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && cs.step == MESHCORE_CHANNEL_SHEET_HASHTAG && !cs.keyboard);
    lv_obj_t *name = field_of(sheet, 0);
    CHECK(name != NULL && field_of(sheet, 1) == NULL); /* no key field */
    click(name);
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && cs.keyboard);
    lv_obj_t *keyboard = meshcore_keyboard_find(sheet);
    lv_obj_update_layout(nav);
    check_tree(sheet); /* the form stays above the keyboard */
    lv_area_t panel_area, keyboard_area;
    lv_obj_get_coords(lv_obj_get_child(sheet, 0), &panel_area);
    lv_obj_get_coords(keyboard, &keyboard_area);
    CHECK(panel_area.y2 <= keyboard_area.y1 + (width < 640 ? 40 : 0));
    press_key(keyboard, "m");
    press_key(keyboard, "a");
    press_key(keyboard, "espace");
    press_key(keyboard, "x");
    press_key(keyboard, LV_SYMBOL_NEW_LINE); /* enter: submit */
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && !cs.waiting && cs.error[0] != '\0');
    lv_textarea_set_text(name, "Marmande-47");
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && cs.error[0] == '\0'); /* fixing clears it */
    click(button_of(sheet, "REJOINDRE"));
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && cs.waiting && !cs.keyboard);
    run(MESHCORE_SIM_CHANNEL_MS + 20U);
    run(10);
    uint8_t secret[MESHCORE_CHANNEL_SECRET_SIZE];
    size_t index = SIZE_MAX;
    CHECK(meshcore_channel_hashtag_secret("#marmande-47", secret) && meshcore_model_find_channel(&model, secret, &index));
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && !cs.shown);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.open && snap.conversation == index && !snap.share);
    CHECK(snap.filter == MESHCORE_CONVERSATION_CHANNEL && find_text(meshcore_workspace_stage(workspace), "#marmande-47"));
    meshcore_messages_close(messages);

    /* Create a private channel: its QR code is shown at once. */
    click(add);
    click(button_of(sheet, "Créer un canal privé"));
    lv_textarea_set_text(field_of(sheet, 0), "Rando du dimanche");
    click(button_of(sheet, "CRÉER"));
    run(MESHCORE_SIM_CHANNEL_MS + 20U);
    run(10);
    index = conversation_named("Rando du dimanche");
    const meshcore_conversation_t *c = meshcore_model_conversation(&model, index);
    CHECK(c != NULL && c->has_secret && meshcore_channel_kind(c->name, c->secret) == MESHCORE_CHANNEL_PRIVATE);
    char url[MESHCORE_SHARE_URL_SIZE];
    CHECK(meshcore_channel_share_url(c->name, c->secret, url, sizeof(url)));
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.open && snap.share && strcmp(snap.share_url, url) == 0);
    CHECK(strncmp(url, "meshcore://channel/add?name=Rando+du+dimanche&secret=", 52) == 0);
    lv_obj_update_layout(nav);
    lv_obj_t *qr = find_visible_class(workspace, &lv_qrcode_class);
    CHECK(qr != NULL && lv_qrcode_is_render_valid(qr));
    check_inside(qr, workspace);
    click(button_of(lv_obj_get_parent(qr), "FERMER") /* the card, not the hidden scanner */);
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.share);
    meshcore_messages_close(messages);

    /* PARTAGER in the head of a channel conversation shows the same code. */
    CHECK(meshcore_messages_open(messages, index));
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.chat_share != NULL);
    lv_obj_update_layout(nav);
    check_inside(snap.chat_share, workspace);
    click(snap.chat_share);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.share && strcmp(snap.share_url, url) == 0);
    meshcore_messages_close(messages);
    for (size_t i = 0; i < meshcore_model_conversation_count(&model); ++i)
        if (meshcore_model_conversation(&model, i)->type == MESHCORE_CONVERSATION_DIRECT) {
            CHECK(meshcore_messages_open(messages, i)); /* a DM: nothing to share */
            CHECK(meshcore_messages_snapshot(messages, &snap) && snap.chat_share == NULL);
            meshcore_messages_close(messages);
            break;
        }

    /* "Scanner un QR code", first choice: the camera viewfinder joins a channel. */
    click(add);
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && cs.shown && cs.scan_choice != NULL);
    lv_obj_update_layout(nav);
    check_inside(cs.scan_choice, workspace);
    click(cs.scan_choice);
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && !cs.shown);
    meshcore_scanner_snapshot_t scan;
    CHECK(meshcore_messages_snapshot(messages, &snap) && meshcore_scanner_snapshot(snap.scanner, &scan));
    CHECK(scan.phase == MESHCORE_SCANNER_AIMING && meshcore_scanner_active() == snap.scanner);
    uint8_t agen[MESHCORE_CHANNEL_SECRET_SIZE];
    char agen_url[MESHCORE_SHARE_URL_SIZE];
    CHECK(meshcore_channel_hashtag_secret("#agen", agen) && meshcore_channel_share_url("#agen", agen, agen_url, sizeof(agen_url)));
    CHECK(meshcore_scanner_feed(snap.scanner, agen_url));
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.link.kind == MESHCORE_SHARE_CHANNEL);
    click(scan.confirm);
    run(MESHCORE_SIM_CHANNEL_MS + 20U);
    run(10);
    CHECK(conversation_named("#agen") != SIZE_MAX);
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_DONE);
    meshcore_messages_close(messages); /* leaving closes the scanner */
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_HIDDEN);

    /* Join a private channel: bad key, a key already used, a good one. */
    click(add);
    click(button_of(sheet, "Rejoindre un canal privé"));
    name = field_of(sheet, 0);
    lv_obj_t *key = field_of(sheet, 1);
    CHECK(name && key && name != key);
    lv_textarea_set_text(name, "Club");
    click(name);
    press_key(meshcore_keyboard_find(sheet), LV_SYMBOL_NEW_LINE); /* enter: next field, hex keys */
    CHECK(lv_obj_has_state(key, LV_STATE_FOCUSED) && meshcore_channel_sheet_snapshot(sheet, &cs) && cs.keyboard);
    press_key(keyboard, "a");
    press_key(keyboard, "f");
    CHECK(strcmp(lv_textarea_get_text(key), "af") == 0);
    click(button_of(sheet, "REJOINDRE"));
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && !cs.waiting && strstr(cs.error, "Clé invalide"));
    lv_textarea_set_text(key, "8B3387E9C5CDEA6AC9E5EDBAA115CD72"); /* the public key */
    click(button_of(sheet, "REJOINDRE"));
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && strstr(cs.error, "déjà dans ta liste"));
    lv_textarea_set_text(key, "00112233445566778899aabbccddeeff");
    click(button_of(sheet, "REJOINDRE"));
    run(MESHCORE_SIM_CHANNEL_MS + 20U);
    run(10);
    CHECK(meshcore_channel_parse_secret("00112233445566778899aabbccddeeff", secret));
    CHECK(meshcore_model_find_channel(&model, secret, &index) && strcmp(meshcore_model_conversation(&model, index)->name, "Club") == 0);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.open && !snap.share); /* joined: nothing to share */
    meshcore_messages_close(messages);

    /* Long press on a channel: share it by QR code. */
    lv_obj_t *row = row_of(messages, index);
    CHECK(row != NULL);
    lv_obj_send_event(row, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_t *body = meshcore_workspace_body(workspace);
    lv_obj_t *share_item = button_of(body, LV_SYMBOL_EYE_OPEN "  Partager le canal (QR)");
    CHECK(!lv_obj_is_hidden(share_item));
    click(share_item);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.share && !snap.list_menu);
    CHECK(strcmp(snap.share_url, "meshcore://channel/add?name=Club&secret=00112233445566778899aabbccddeeff") == 0);
    lv_obj_update_layout(nav);
    check_tree(lv_obj_get_parent(qr));
    meshcore_messages_close(messages); /* leaving hides the card */
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.share);

    /* Without the radio module: the failure shows in the sheet. */
    CHECK(meshcore_sim_inject(&sim, MESHCORE_SIM_INJECT_LINK_LOSS));
    click(add);
    click(button_of(sheet, "#hashtag"));
    lv_textarea_set_text(field_of(sheet, 0), "secours47");
    click(button_of(sheet, "REJOINDRE"));
    run(MESHCORE_SIM_CHANNEL_MS + 20U);
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && cs.shown && !cs.waiting && strstr(cs.error, "Échec"));
    click(button_of(sheet, "RETOUR"));
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && cs.step == MESHCORE_CHANNEL_SHEET_CHOOSE && cs.error[0] == '\0');
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_HOME)); /* leaving the tab closes it */
    CHECK(meshcore_channel_sheet_snapshot(sheet, &cs) && !cs.shown);

    /* A room not logged in: the composer asks its password first. */
    CHECK(meshcore_sim_inject(&sim, MESHCORE_SIM_INJECT_LINK_RESTORE));
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_MESSAGES));
    run(3000); /* the radio is back */
    uint8_t club_key[MESHCORE_MODEL_KEY_PREFIX] = {0xC1, 0x0B, 0x00, 0x01, 0x02, 0x03};
    size_t club = 0;
    CHECK(meshcore_model_add_conversation(&model, MESHCORE_CONVERSATION_ROOM, "Salon Club", club_key, 0, &club));
    CHECK(meshcore_messages_open(messages, club));
    lv_obj_t *stage = meshcore_workspace_stage(workspace);
    lv_obj_t *input = find_class(stage, &lv_textarea_class);
    lv_obj_t *login_button = lv_obj_get_parent(find_text(stage, "CONNEXION"));
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.login && !snap.logging && login_button != NULL);
    CHECK(strncmp(snap.login_note, "Ce salon demande une connexion", 30) == 0);
    CHECK(lv_textarea_get_password_mode(input) && !lv_obj_has_state(login_button, LV_STATE_DISABLED)); /* empty: guest */
    lv_obj_update_layout(nav);
    check_tree(stage);
    lv_textarea_add_text(input, "un mot de passe bien trop long");
    CHECK(strlen(lv_textarea_get_text(input)) == 0); /* past 15 bytes, as MeshCore: refused */
    lv_textarea_set_text(input, "atelier");
    click(login_button);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.logging && strcmp(snap.login_note, "Connexion au salon…") == 0);
    CHECK(meshcore_model_login_state(&model) == MESHCORE_ACTION_QUEUED && lv_obj_has_state(login_button, LV_STATE_DISABLED));
    run(MESHCORE_SIM_LOGIN_MS + 20U);
    run(10);
    CHECK(meshcore_model_conversation(&model, club)->logged_in);
    CHECK(meshcore_messages_snapshot(messages, &snap) && !snap.login && !snap.logging && find_text(stage, "ENVOYER"));
    CHECK(!lv_textarea_get_password_mode(input) && strcmp(lv_textarea_get_text(input), "") == 0);
    meshcore_messages_close(messages);
    /* Refused (no radio): said in place, the password field stays. */
    CHECK(meshcore_model_set_logged_in(&model, club, false));
    CHECK(meshcore_sim_inject(&sim, MESHCORE_SIM_INJECT_LINK_LOSS));
    run(50);
    CHECK(meshcore_messages_open(messages, club));
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.login);
    click(lv_obj_get_parent(find_text(stage, "CONNEXION")));
    run(MESHCORE_SIM_LOGIN_MS + 20U);
    run(10);
    CHECK(meshcore_messages_snapshot(messages, &snap) && snap.login && !snap.logging);
    CHECK(strcmp(snap.login_note, "Connexion refusée : mot de passe incorrect ou salon injoignable.") == 0);
    meshcore_messages_close(messages);

    CHECK(meshcore_navigation_bind_model(nav, NULL));
    lv_obj_delete(nav);
    CHECK(timer_count() == timers);
    lv_display_delete(display);
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_now);
    test_status_texts();
    test_screen(1280, 720);
    test_screen(320, 480);
    test_screen(1024, 576); /* smaller landscape screen (layout kept from 0.9.0) */
    test_channels_and_sharing(1280, 720);
    test_channels_and_sharing(320, 480);
    CHECK(lv_mem_test() == LV_RESULT_OK);
    lv_deinit();
    puts("Messages: filters, conversation, byte limits, keyboard, send, resend and lifetime passed");
    return EXIT_SUCCESS;
}
