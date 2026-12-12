/* Contacts screen: DISCOVER and ADVERTISE (animated), node list, advert
 * scope menu, Home ANNONCER shortcut, failure without radio, lifetime. */
#include "ui_test_helpers.h"
#include "ui/meshcore_contacts.h"
#include "ui/meshcore_scanner.h"
#include "ui/meshcore_node_sheet.h"
#include "ui/meshcore_messages.h"
#include "ui/meshcore_navigation.h"
#include "ui/meshcore_home.h"
#include "ui/meshcore_workspace.h"
#include "app/meshcore_channel.h"
#include "app/meshcore_sim.h"
#include <stdint.h>

static uint32_t now;
static uint32_t clock_now(void) { return now; }
static meshcore_model_t model;
static meshcore_sim_t sim;

static void run(uint32_t elapsed)
{
    /* Small steps so LVGL timers see the time pass. */
    for (uint32_t done = 0; done < elapsed;) {
        uint32_t step = elapsed - done < 50U ? elapsed - done : 50U;
        meshcore_sim_advance(&sim, step);
        now += step;
        done += step;
        lv_timer_handler();
    }
}

/* First object of that class, hidden branches skipped. */
static lv_obj_t *find_class(lv_obj_t *root, const lv_obj_class_t *cls)
{
    if (lv_obj_is_hidden(root))
        return NULL;
    if (lv_obj_check_type(root, cls))
        return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = find_class(lv_obj_get_child(root, (int32_t)i), cls);
        if (found)
            return found;
    }
    return NULL;
}

/* Label showing text, whole or cut with dots. */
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

static lv_obj_t *button_of(lv_obj_t *root, const char *label)
{
    lv_obj_t *l = find_text(root, label);
    return l ? lv_obj_get_parent(l) : NULL;
}

static void test_texts(void)
{
    char out[MESHCORE_CONTACTS_TEXT_SIZE];
    meshcore_model_init(&model);
    meshcore_contacts_discovery_text(&model, out);
    CHECK(strcmp(out, "Discover : cherche les nœuds à portée directe") == 0);
    meshcore_contacts_advert_text(&model, out);
    CHECK(strcmp(out, "Advertise : annonce ce nœud (appui long : flood)") == 0);
    CHECK(meshcore_model_set_time(&model, 600000));
    CHECK(meshcore_model_request_discovery(&model) && meshcore_model_take_discovery(&model, 600000));
    uint8_t a[MESHCORE_MODEL_KEY_PREFIX] = {1};
    CHECK(meshcore_model_discovery_reply(&model, a, "Relais", MESHCORE_NODE_REPEATER, 40, 600100));
    meshcore_contacts_discovery_text(&model, out);
    CHECK(strcmp(out, "Découverte en cours… 1 réponse") == 0);
    CHECK(meshcore_model_end_discovery(&model, true, 603000) && meshcore_model_set_time(&model, 600000 + 120000));
    meshcore_contacts_discovery_text(&model, out);
    CHECK(strcmp(out, "1 nœud à portée directe • il y a 2 min") == 0);
    CHECK(meshcore_model_request_discovery(&model) && meshcore_model_take_discovery(&model, 720000));
    CHECK(meshcore_model_end_discovery(&model, false, 720000));
    meshcore_contacts_discovery_text(&model, out);
    CHECK(strcmp(out, "Découverte impossible : vérifie le module radio") == 0);
    meshcore_advert_scope_t scope;
    CHECK(meshcore_model_request_advert(&model, MESHCORE_ADVERT_FLOOD) && meshcore_model_take_advert(&model, &scope));
    meshcore_contacts_advert_text(&model, out);
    CHECK(strcmp(out, "Annonce en cours…") == 0);
    CHECK(meshcore_model_advert_result(&model, true, 720000));
    meshcore_contacts_advert_text(&model, out);
    CHECK(strcmp(out, "Dernière annonce à l'instant • flood") == 0);
    CHECK(meshcore_model_request_advert(&model, MESHCORE_ADVERT_ZERO_HOP) && meshcore_model_take_advert(&model, &scope));
    CHECK(meshcore_model_advert_result(&model, false, 730000));
    meshcore_contacts_advert_text(&model, out);
    CHECK(strcmp(out, "Annonce impossible : vérifie le module radio") == 0);
    char rows[4][MESHCORE_HOME_TEXT_SIZE];
    meshcore_home_network_texts(&model, rows);
    CHECK(strcmp(rows[3], "échec") == 0);
}

static void test_screen(int32_t width, int32_t height)
{
    lv_display_t *display = lv_display_create(width, height);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    unsigned int timers = timer_count();
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    lv_obj_t *contacts = meshcore_navigation_get_contacts(nav);
    CHECK(nav && contacts);
    lv_obj_t *workspace = lv_obj_get_parent(lv_obj_get_parent(contacts)); /* contacts: body: workspace */
    lv_obj_t *discover = button_of(workspace, "DISCOVER"), *advertise = button_of(workspace, "ADVERTISE");
    CHECK(discover && advertise && lv_obj_has_state(discover, LV_STATE_DISABLED)); /* no model yet */
    meshcore_contacts_snapshot_t snap;
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.rows == 0 && !snap.animating);

    CHECK(meshcore_sim_start(&sim, &model, MESHCORE_SIM_NORMAL, 5));
    CHECK(meshcore_navigation_bind_model(nav, &model));
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_CONTACTS));
    lv_obj_update_layout(nav);
    run(1300); /* past the entrance: the header slides 9 px while it fades in */
    CHECK(!lv_obj_has_state(discover, LV_STATE_DISABLED) && !lv_obj_has_state(advertise, LV_STATE_DISABLED));
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.rows == meshcore_model_node_count(&model) && snap.in_range == 0);
    CHECK(find_shown(contacts, "Discover : requête 0 saut, seuls les nœuds à portée directe répondent • données fictives"));
    lv_obj_t *bar = lv_obj_get_parent(discover);
    check_inside(discover, bar);
    check_inside(advertise, bar);
    /* Compact layout: icon-only buttons (the labels would not fit). */
    CHECK(lv_obj_is_hidden(find_text(discover, "DISCOVER")) == (width < 1000)); /* 852: icons (0.9.0) */
    CHECK(lv_obj_is_hidden(find_text(advertise, "ADVERTISE")) == (width < 1000));
    if (width >= 1000)
        check_inside(find_text(discover, "DISCOVER"), discover);
    /* Buttons in the header: right of the title, left of the module state
     * (compact: the state sits under the title, the buttons end the line). */
    CHECK(bar == meshcore_workspace_header(workspace) && !lv_obj_is_hidden(bar));
    check_inside(bar, workspace);
    lv_area_t header_area, title_area, state_area;
    lv_obj_get_coords(bar, &header_area);
    lv_obj_get_coords(find_text(workspace, "CONTACTS"), &title_area);
    lv_obj_get_coords(lv_obj_get_parent(find_text(workspace, "MODULE CONNECTÉ")), &state_area);
    if (title_area.x2 >= header_area.x1)
        fprintf(stderr, "title %d-%d, buttons %d-%d, state %d-%d (width %d)\n", (int)title_area.x1, (int)title_area.x2,
                (int)header_area.x1, (int)header_area.x2, (int)state_area.x1, (int)state_area.x2, (int)width);
    CHECK(title_area.x2 < header_area.x1);
    if (width >= 640)
        CHECK(header_area.x2 < state_area.x1 && header_area.y1 < state_area.y2 && state_area.y1 < header_area.y2);
    else
        CHECK(header_area.y2 <= state_area.y1 || header_area.x2 < state_area.x1);
    /* Messages has its own header actions (TOUT LU, + CANAL); Home has none. */
    lv_obj_t *messages_page = lv_obj_get_child(lv_obj_get_child(lv_tabview_get_content(nav), MESHCORE_TAB_MESSAGES), 0);
    CHECK(meshcore_workspace_header(messages_page) != bar && lv_obj_get_child_count(meshcore_workspace_header(messages_page)) == 2);

    /* Cards: node types, as filters. */
    size_t types[3] = {0, 0, 0};
    for (size_t i = 0; i < meshcore_model_node_count(&model); ++i) {
        meshcore_node_type_t t = meshcore_model_node(&model, i)->type;
        types[0] += t == MESHCORE_NODE_CHAT;
        types[1] += t == MESHCORE_NODE_REPEATER;
        types[2] += t == MESHCORE_NODE_ROOM;
    }
    CHECK(types[0] > 0 && types[1] > 0 && types[2] > 0);
    static const char *const card_labels[] = {"CLIENTS", "RÉPÉTEURS", "ROOMS"};
    for (unsigned int i = 0; i < 3; ++i) {
        lv_obj_t *card = lv_obj_get_child(lv_obj_get_child(meshcore_workspace_card(workspace, i), 0), 0);
        char count[8];
        snprintf(count, sizeof(count), "%u", (unsigned int)types[i]);
        CHECK(strcmp(lv_label_get_text(lv_obj_get_child(card, 0)), card_labels[i]) == 0);
        CHECK(strcmp(lv_label_get_text(lv_obj_get_child(card, 1)), count) == 0);
    }
    lv_obj_send_event(meshcore_workspace_card(workspace, 1), LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.filter == MESHCORE_NODE_REPEATER && snap.rows == types[1]);
    CHECK(meshcore_workspace_card_selected(workspace) == 1);
    CHECK(find_shown(contacts, "Répéteurs : relaient les paquets du réseau • Discover : requête 0 saut, seuls les "
                               "nœuds à portée directe répondent • données fictives"));
    lv_obj_send_event(meshcore_workspace_card(workspace, 2), LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.filter == MESHCORE_NODE_ROOM && snap.rows == types[2]);
    lv_obj_send_event(meshcore_workspace_card(workspace, 2), LV_EVENT_CLICKED, NULL); /* again: everyone */
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.filter == MESHCORE_NODE_UNKNOWN &&
          snap.rows == meshcore_model_node_count(&model) && meshcore_workspace_card_selected(workspace) == -1);

    /* DISCOVER: sonar while listening, replies first in the list, a flash at the end. */
    lv_obj_send_event(discover, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_discovery_state(&model) == MESHCORE_ACTION_QUEUED);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.animating);
    run(MESHCORE_SIM_REPLY_MS + 100U);
    CHECK(meshcore_model_discovery_state(&model) == MESHCORE_ACTION_RUNNING);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.in_range == 1);
    /* Progress inside the button: 90 % at 3 s, here 450 ms in. */
    CHECK(snap.progress[0] >= 120 && snap.progress[0] <= 150 && !snap.progress_failed[0] && snap.progress[1] == 0);
    CHECK(lv_obj_get_child_count(discover) == 1U); /* the word only (hidden in compact): no figure */
    CHECK(find_text(lv_obj_get_child(lv_obj_get_child(contacts, 1), 0), "À PORTÉE")); /* first row */
    CHECK(find_shown(contacts, "Découverte en cours… 1 réponse"));
    /* Always usable: a tap during the discovery starts it over. */
    lv_obj_send_event(discover, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_discovery_state(&model) == MESHCORE_ACTION_QUEUED && meshcore_model_discovered_count(&model) == 0);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.progress[0] < 20); /* the bar too */
    run(MESHCORE_SIM_DISCOVERY_MS + 300U); /* the new one ends, its bar completes */
    size_t replies = meshcore_model_discovered_count(&model);
    CHECK(meshcore_model_discovery_state(&model) == MESHCORE_ACTION_IDLE && replies > 1);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.in_range == replies && snap.animating); /* flashing */
    CHECK(snap.progress[0] == 1000); /* done: completed at once */
    char expected[MESHCORE_CONTACTS_TEXT_SIZE];
    meshcore_contacts_discovery_text(&model, expected);
    CHECK(strstr(expected, "nœuds à portée directe") && find_shown(contacts, expected));
    run(1000);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && !snap.animating && snap.progress[0] == 0);
    /* Auto-add: the repeater nobody had heard joins the list, unnamed (a
     * reply carries no name), then its advert names it. */
    CHECK(snap.rows == meshcore_model_node_count(&model));
    CHECK(find_shown(contacts, "Répéteur C0F07F") && find_shown(contacts, "RÉPÉTEUR • nom à la prochaine annonce • à l'instant"));
    run(MESHCORE_SIM_STRANGER_ADVERT_MS);
    CHECK(find_shown(contacts, "Relais Moulin") && !find_shown(contacts, "Répéteur C0F07F"));

    /* MON QR: this node's contact link, as the MeshCore app reads it. */
    CHECK(snap.qr_button != NULL && !lv_obj_has_state(snap.qr_button, LV_STATE_DISABLED));
    lv_obj_update_layout(nav);
    check_inside(snap.qr_button, contacts);
    lv_obj_send_event(snap.qr_button, LV_EVENT_CLICKED, NULL);
    char url[MESHCORE_SHARE_URL_SIZE];
    CHECK(meshcore_contact_share_url("T5 Démo", meshcore_model_self_key(&model), MESHCORE_NODE_CHAT, url, sizeof(url)));
    CHECK(strncmp(url, "meshcore://contact/add?name=T5+D%C3%A9mo&public_key=", 52) == 0 && strstr(url, "&type=1"));
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.share && strcmp(snap.share_url, url) == 0);
    lv_obj_t *qr = find_class(workspace, &lv_qrcode_class);
    lv_obj_update_layout(nav);
    CHECK(qr && lv_qrcode_is_render_valid(qr));
    check_tree(lv_obj_get_parent(qr));
    check_inside(lv_obj_get_parent(qr), workspace);
    meshcore_contacts_dismiss(contacts); /* leaving the tab hides it */
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && !snap.share);

    /* SCANNER: the camera hands decoded texts to the viewfinder. */
    meshcore_scanner_snapshot_t scan;
    CHECK(snap.scan_button && snap.scanner && !lv_obj_has_state(snap.scan_button, LV_STATE_DISABLED));
    check_inside(snap.scan_button, contacts);
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_HIDDEN);
    CHECK(!meshcore_scanner_feed(snap.scanner, url) && meshcore_scanner_active() == NULL); /* not shown */
    lv_obj_send_event(snap.scan_button, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_scanner_active() == snap.scanner);
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_AIMING);
    CHECK(find_shown(snap.scanner, "Caméra non disponible : pilote Tab5 à venir."));
    lv_obj_update_layout(nav);
    check_tree(snap.scanner);
    check_inside(lv_obj_get_child(snap.scanner, 0), workspace);
    run(200); /* the scan line moves */
    CHECK(!meshcore_scanner_feed(snap.scanner, "https://example.com"));
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_AIMING);
    CHECK(strcmp(scan.error, "Ce QR code n’est pas un lien MeshCore.") == 0);
    CHECK(!meshcore_scanner_feed(snap.scanner, url)); /* our own code */
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && strcmp(scan.error, "C’est ton propre QR code.") == 0);
    /* A new contact: AJOUTER, the radio stores it, the card closes. */
    uint8_t friend_key[MESHCORE_PUBLIC_KEY_SIZE];
    for (size_t i = 0; i < sizeof(friend_key); ++i)
        friend_key[i] = (uint8_t)(0xA0 + i);
    char friend_url[MESHCORE_SHARE_URL_SIZE];
    CHECK(meshcore_contact_share_url("Portable Delta", friend_key, MESHCORE_NODE_CHAT, friend_url, sizeof(friend_url)));
    CHECK(meshcore_scanner_feed(snap.scanner, friend_url));
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_FOUND && !scan.known);
    CHECK(scan.link.kind == MESHCORE_SHARE_CONTACT && strcmp(scan.link.name, "Portable Delta") == 0 && scan.error[0] == 0);
    CHECK(find_shown(snap.scanner, "AJOUTER") && find_shown(snap.scanner, "CONTACT • CLIENT"));
    CHECK(!meshcore_scanner_feed(snap.scanner, friend_url)); /* frozen on the code */
    lv_obj_update_layout(nav);
    check_tree(snap.scanner);
    check_inside(scan.confirm, workspace);
    lv_obj_send_event(scan.confirm, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_contact_state(&model) == MESHCORE_ACTION_QUEUED);
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_SENDING);
    run(MESHCORE_SIM_CONTACT_MS + 50U);
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_DONE);
    const meshcore_node_t *added = meshcore_model_find_node(&model, friend_key);
    CHECK(added && !added->pending && find_shown(contacts, "Portable Delta"));
    run(1200);
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_HIDDEN);
    CHECK(meshcore_scanner_active() == NULL);
    /* The same code again: an update; ANNULER aims again. */
    lv_obj_send_event(snap.scan_button, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_scanner_feed(snap.scanner, friend_url));
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.known && find_shown(snap.scanner, "METTRE À JOUR"));
    lv_obj_send_event(scan.cancel, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_AIMING);
    CHECK(scan.link.kind == MESHCORE_SHARE_NONE);
    /* A #hashtag channel: REJOINDRE, then it is in Messages. */
    uint8_t tag[MESHCORE_CHANNEL_SECRET_SIZE];
    char tag_url[MESHCORE_SHARE_URL_SIZE];
    CHECK(meshcore_channel_hashtag_secret("#marmande", tag));
    CHECK(meshcore_channel_share_url("#marmande", tag, tag_url, sizeof(tag_url)));
    CHECK(meshcore_scanner_feed(snap.scanner, tag_url) && find_shown(snap.scanner, "CANAL • #HASHTAG"));
    CHECK(find_shown(snap.scanner, "REJOINDRE"));
    meshcore_scanner_snapshot(snap.scanner, &scan);
    lv_obj_send_event(scan.confirm, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_channel_state(&model) == MESHCORE_ACTION_QUEUED);
    run(MESHCORE_SIM_CHANNEL_MS + 50U);
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_DONE);
    CHECK(meshcore_model_find_channel(&model, tag, NULL));
    run(1200);
    lv_obj_send_event(snap.scan_button, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_scanner_feed(snap.scanner, tag_url)); /* shown, but already joined */
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && strcmp(scan.error, "Ce canal est déjà dans ta liste.") == 0);
    lv_obj_send_event(scan.confirm, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_channel_state(&model) == MESHCORE_ACTION_IDLE); /* nothing sent */
    meshcore_contacts_dismiss(contacts);
    CHECK(meshcore_scanner_snapshot(snap.scanner, &scan) && scan.phase == MESHCORE_SCANNER_HIDDEN);

    /* A repeater touched: its sheet, then its status on request. */
    lv_obj_t *crete = find_shown(contacts, "Relais Crête");
    CHECK(crete != NULL && lv_obj_is_clickable(lv_obj_get_parent(crete)));
    lv_obj_send_event(lv_obj_get_parent(crete), LV_EVENT_CLICKED, NULL);
    run(20); /* opened outside the row's event */
    meshcore_node_sheet_snapshot_t ns;
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && ns.shown && strcmp(ns.title, "Relais Crête") == 0);
    CHECK(strncmp(ns.facts, "RÉPÉTEUR • clé ", strlen("RÉPÉTEUR • clé ")) == 0 && strstr(ns.facts, "\nSignal "));
    CHECK(!ns.answered && !lv_obj_is_hidden(ns.request) && find_shown(snap.node_sheet, width < 640 ? "STATUT" : "DEMANDER LE STATUT"));
    lv_obj_update_layout(nav);
    check_tree(snap.node_sheet);
    check_inside(ns.request, workspace);
    lv_obj_send_event(ns.request, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && ns.waiting && lv_obj_has_state(ns.request, LV_STATE_DISABLED));
    run(MESHCORE_SIM_STATUS_MS + 50U);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && !ns.waiting && ns.answered);
    CHECK(strncmp(ns.answer, "Batterie 4,08 V • en service depuis 3 j ", strlen("Batterie 4,08 V • en service depuis 3 j ")) == 0);
    CHECK(strstr(ns.answer, "\nPaquets reçus ") != NULL && strstr(ns.answer, " • bruit -118 dBm") != NULL);
    lv_obj_update_layout(nav);
    check_tree(snap.node_sheet);
    /* Favourite (0.8.0): marked, then shown in the list and spared by the
     * clean-up; unmarked again. */
    const meshcore_node_t *crete_node = meshcore_model_find_node(&model, ns.key);
    CHECK(crete_node != NULL && !crete_node->favourite && !lv_obj_has_state(ns.favourite, LV_STATE_DISABLED));
    CHECK(find_shown(snap.node_sheet, width < 640 ? "FAVORI +" : "AJOUTER AUX FAVORIS"));
    check_inside(ns.favourite, workspace);
    lv_obj_send_event(ns.favourite, LV_EVENT_CLICKED, NULL);
    run(100);
    CHECK(meshcore_model_find_node(&model, ns.key)->favourite && lv_obj_has_state(ns.favourite, LV_STATE_CHECKED));
    CHECK(find_shown(snap.node_sheet, width < 640 ? "FAVORI −" : "RETIRER DES FAVORIS"));
    lv_obj_send_event(ns.close, LV_EVENT_CLICKED, NULL);
    run(1200);
    lv_obj_t *crete_info = NULL;
    for (lv_obj_t *row = lv_obj_get_parent(find_shown(contacts, "Relais Crête")); row != NULL && crete_info == NULL;
         row = NULL)
        for (uint32_t k = 0; k < lv_obj_get_child_count(row); ++k) {
            lv_obj_t *c = lv_obj_get_child(row, (int32_t)k);
            if (lv_obj_check_type(c, &lv_label_class) && strncmp(lv_label_get_text(c), "FAVORI • ", 11) == 0)
                crete_info = c;
        }
    CHECK(crete_info != NULL);
    /* A long press on its row: the sheet (not a conversation); unmark. */
    lv_obj_send_event(lv_obj_get_parent(find_shown(contacts, "Relais Crête")), LV_EVENT_LONG_PRESSED, NULL);
    run(20);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && ns.shown && strcmp(ns.title, "Relais Crête") == 0);
    lv_obj_send_event(ns.favourite, LV_EVENT_CLICKED, NULL);
    run(100);
    CHECK(!meshcore_model_find_node(&model, ns.key)->favourite);
    lv_obj_send_event(ns.close, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && !ns.shown);
    /* A sensor: its measures. */
    lv_obj_send_event(lv_obj_get_parent(find_shown(contacts, "Capteur Rivière")), LV_EVENT_CLICKED, NULL);
    run(20);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && ns.shown && find_shown(snap.node_sheet, width < 640 ? "MESURES" : "DEMANDER LES MESURES"));
    lv_obj_send_event(ns.request, LV_EVENT_CLICKED, NULL);
    run(MESHCORE_SIM_STATUS_MS + 50U);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && strncmp(ns.answer, "Température ", 13) == 0);
    CHECK(strstr(ns.answer, "\nHumidité 86,4 %\nTension 3,71 V") != NULL);
    /* A repeater the radio does not keep (auto-add off for its type, 0.8.2):
     * AJOUTER AUX CONTACTS instead of the favourite; then a contact. */
    meshcore_node_t roof = {.key = {0xF5, 0x94, 0x60, 7, 7, 7}, .name = "Relais Toit", .type = MESHCORE_NODE_REPEATER,
                            .pending = true};
    CHECK(meshcore_model_now(&model, &roof.last_heard_ms) && meshcore_model_heard_node(&model, &roof));
    run(20);
    CHECK(meshcore_contacts_show_node(contacts, roof.key));
    run(20);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && ns.shown && ns.add_contact && !ns.adding);
    CHECK(strstr(ns.facts, "\nPas dans les contacts de la radio : oublié au redémarrage") != NULL);
    CHECK(find_shown(snap.node_sheet, width < 640 ? "AJOUTER" : "AJOUTER AUX CONTACTS"));
    CHECK(!lv_obj_has_state(ns.favourite, LV_STATE_DISABLED) && !lv_obj_has_state(ns.favourite, LV_STATE_CHECKED));
    lv_obj_update_layout(nav);
    check_tree(snap.node_sheet);
    check_inside(ns.favourite, workspace);
    lv_obj_send_event(ns.favourite, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && ns.adding && lv_obj_has_state(ns.favourite, LV_STATE_DISABLED));
    CHECK(strcmp(ns.status, "Ajout aux contacts de la radio…") == 0);
    run(MESHCORE_SIM_CONTACT_MS + 50U);
    CHECK(!meshcore_model_find_node(&model, roof.key)->pending);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && !ns.add_contact && !ns.adding && ns.error[0] == '\0');
    CHECK(strstr(ns.facts, "Pas dans les contacts") == NULL);
    CHECK(strncmp(ns.status, "Ajouté aux contacts de la radio", strlen("Ajouté aux contacts de la radio")) == 0);
    CHECK(find_shown(snap.node_sheet, width < 640 ? "FAVORI +" : "AJOUTER AUX FAVORIS"));
    meshcore_contacts_dismiss(contacts);
    CHECK(meshcore_node_sheet_snapshot(snap.node_sheet, &ns) && !ns.shown);
    /* A client touched: Messages opens its conversation, added when missing. */
    size_t before_conv = meshcore_model_conversation_count(&model);
    lv_obj_t *bravo = find_shown(contacts, "Portable Bravo");
    CHECK(bravo != NULL);
    lv_obj_send_event(lv_obj_get_parent(bravo), LV_EVENT_CLICKED, NULL);
    run(20);
    CHECK(meshcore_model_conversation_count(&model) == before_conv + 1U);
    meshcore_messages_snapshot_t ms;
    CHECK(lv_tabview_get_tab_active(nav) == MESHCORE_TAB_MESSAGES);
    CHECK(meshcore_messages_snapshot(meshcore_navigation_get_messages(nav), &ms) && ms.open);
    CHECK(strcmp(meshcore_model_conversation(&model, ms.conversation)->name, "Portable Bravo") == 0 && !ms.login);
    meshcore_messages_close(meshcore_navigation_get_messages(nav));
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_CONTACTS));
    run(300);
    lv_obj_send_event(lv_obj_get_parent(find_shown(contacts, "Portable Bravo")), LV_EVENT_CLICKED, NULL);
    run(20);
    CHECK(meshcore_model_conversation_count(&model) == before_conv + 1U); /* found again, not added */
    meshcore_messages_close(meshcore_navigation_get_messages(nav));
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_CONTACTS));
    run(300);

    /* ADVERTISE: a tap is zero-hop. */
    lv_obj_send_event(advertise, LV_EVENT_SHORT_CLICKED, NULL);
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_QUEUED);
    run(150);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.progress[1] > 55 && snap.progress[1] < 95); /* 1.8 s shown */
    run(MESHCORE_SIM_ADVERT_MS + 100U - 150U);
    /* On air already (a real radio takes a few ms), still shown running: the
     * animation is seen as a discovery's is. */
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_IDLE);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.animating && snap.progress[1] > 170 && snap.progress[1] < 230);
    run(1500); /* 1.9 s: the hold is over, the bar completes */
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.progress[1] > 850);
    run(300);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.progress[1] == 1000);
    meshcore_advert_scope_t scope = MESHCORE_ADVERT_FLOOD;
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_IDLE);
    CHECK(meshcore_model_self_advert_scope(&model, &scope) && scope == MESHCORE_ADVERT_ZERO_HOP);
    CHECK(find_shown(contacts, "Dernière annonce à l'instant • 0 saut"));
    /* Long press: the scope menu; the release after it sends nothing. */
    lv_obj_send_event(advertise, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(advertise, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.advert_menu);
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_IDLE);
    lv_obj_t *flood = button_of(workspace, LV_SYMBOL_SHUFFLE "  Tout le réseau • flood");
    lv_obj_t *zero = button_of(workspace, LV_SYMBOL_WIFI "  À proximité • 0 saut");
    CHECK(flood && zero && find_text(workspace, "Le flood est relayé par les répéteurs et occupe davantage le canal."));
    lv_obj_update_layout(nav);
    lv_obj_t *menu = lv_obj_get_parent(flood);
    check_inside(menu, workspace);
    lv_area_t menu_area, advertise_area;
    lv_obj_get_coords(menu, &menu_area);
    lv_obj_get_coords(advertise, &advertise_area);
    CHECK(menu_area.y1 > advertise_area.y2); /* under the button */
    lv_obj_t *scrim = lv_obj_get_child(workspace, (int32_t)lv_obj_get_index(menu) - 1);
    lv_obj_send_event(scrim, LV_EVENT_PRESSED, NULL); /* tap outside */
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && !snap.advert_menu);
    lv_obj_send_event(advertise, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_send_event(flood, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && !snap.advert_menu);
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_QUEUED);
    lv_obj_send_event(advertise, LV_EVENT_SHORT_CLICKED, NULL); /* busy: ignored */
    run(MESHCORE_SIM_ADVERT_MS + 100U);
    CHECK(meshcore_model_self_advert_scope(&model, &scope) && scope == MESHCORE_ADVERT_FLOOD);
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_IDLE);
    CHECK(find_shown(contacts, "Dernière annonce à l'instant • flood"));
    /* Leaving the tab closes the menu. */
    lv_obj_send_event(advertise, LV_EVENT_LONG_PRESSED, NULL);
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_HOME));
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && !snap.advert_menu);

    /* Home: ANNONCER on the last advert row, zero-hop. */
    lv_obj_t *home = meshcore_navigation_get_home(nav);
    /* Compact layout: the antenna icon alone. */
    lv_obj_t *shortcut = button_of(home, width < 1200 ? LV_SYMBOL_WIFI : LV_SYMBOL_WIFI " ANNONCER");
    CHECK(shortcut && !lv_obj_has_state(shortcut, LV_STATE_DISABLED) && !lv_obj_is_hidden(shortcut));
    lv_obj_update_layout(nav);
    check_inside(shortcut, lv_obj_get_parent(lv_obj_get_parent(shortcut)));
    lv_obj_send_event(shortcut, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_QUEUED);
    CHECK(find_text(home, "en cours…") && (width < 1200 || find_text(home, LV_SYMBOL_WIFI " EN COURS…")));
    run(MESHCORE_SIM_ADVERT_MS + 100U);
    /* Sent, but the button stays lit with its waves for 1.8 s, then flashes. */
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_IDLE);
    CHECK(width < 1200 || find_text(home, LV_SYMBOL_WIFI " EN COURS…"));
    lv_refr_now(display); /* drawn mid-animation without trouble */
    run(1600);
    lv_refr_now(display); /* and flashing */
    CHECK(meshcore_model_self_advert_scope(&model, &scope) && scope == MESHCORE_ADVERT_ZERO_HOP);
    /* Below 1200 px wide (compact, interface scale): the icon, the age alone. */
    CHECK(find_text(home, width < 1200 ? "< 1 min" : "< 1 min · 0 saut") &&
          find_text(home, width < 1200 ? LV_SYMBOL_WIFI : LV_SYMBOL_WIFI " ANNONCER"));
    /* The longest value and the shortcut stay clear of the row name. */
    CHECK(meshcore_model_request_advert(&model, MESHCORE_ADVERT_FLOOD));
    run(MESHCORE_SIM_ADVERT_MS + 100U);
    CHECK(find_text(home, width < 1200 ? "< 1 min" : "< 1 min · flood"));
    lv_obj_update_layout(nav);
    lv_obj_t *advert_row = lv_obj_get_parent(find_text(home, width >= 640 && width < 1200 ? "ANNONCE" : "DERNIÈRE ANNONCE"));
    lv_area_t name_area, holder_area;
    lv_obj_get_coords(lv_obj_get_child(advert_row, 0), &name_area);
    lv_obj_get_coords(lv_obj_get_child(advert_row, 1), &holder_area);
    CHECK(name_area.x2 < holder_area.x1);
    check_inside(lv_obj_get_child(advert_row, 1), advert_row);

    /* Without a radio module both actions fail, and say so. */
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_CONTACTS));
    CHECK(meshcore_sim_inject(&sim, MESHCORE_SIM_INJECT_LINK_LOSS));
    lv_obj_send_event(discover, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(advertise, LV_EVENT_SHORT_CLICKED, NULL);
    run(MESHCORE_SIM_ADVERT_MS + 100U);
    CHECK(meshcore_model_discovery_state(&model) == MESHCORE_ACTION_FAILED);
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_FAILED);
    CHECK(find_shown(contacts, "Découverte impossible : vérifie le module radio") &&
          find_shown(contacts, "Annonce impossible : vérifie le module radio"));
    CHECK(lv_color_eq(lv_obj_get_style_border_color(discover, 0), lv_color_hex(0xFF9AA6)));
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.progress_failed[0] && snap.progress_failed[1]);
    run(1000);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && !snap.animating); /* a failure does not flash */
    CHECK(snap.progress[0] == 0 && snap.progress[1] == 0 && !snap.progress_failed[0]);

    /* A long discovery: the bar is full at 7 s and waits for the end. */
    static meshcore_model_t slow;
    meshcore_model_init(&slow);
    CHECK(meshcore_navigation_bind_model(nav, &slow));
    run(50);
    /* No radio module connected: nothing goes on air, the buttons say so. */
    CHECK(lv_obj_has_state(discover, LV_STATE_DISABLED) && lv_obj_has_state(advertise, LV_STATE_DISABLED));
    CHECK(meshcore_model_set_link(&slow, MESHCORE_LINK_CONNECTED, 0));
    run(50);
    CHECK(!lv_obj_has_state(discover, LV_STATE_DISABLED) && !lv_obj_has_state(advertise, LV_STATE_DISABLED));
    lv_obj_send_event(discover, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_take_discovery(&slow, 0));
    run(5000);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.progress[0] > 900 && snap.progress[0] < 1000);
    run(2500);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.progress[0] == 1000 && snap.animating);
    CHECK(meshcore_model_end_discovery(&slow, true, 7600));
    run(600);
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.progress[0] == 0);
    CHECK(meshcore_navigation_bind_model(nav, &model));

    /* Unbinding disables the buttons; everything goes with the navigation. */
    CHECK(meshcore_navigation_bind_model(nav, NULL));
    CHECK(lv_obj_has_state(discover, LV_STATE_DISABLED) && lv_obj_has_state(shortcut, LV_STATE_DISABLED));
    CHECK(meshcore_contacts_snapshot(contacts, &snap) && snap.rows == 0);
    lv_obj_delete(nav);
    CHECK(timer_count() == timers);
    lv_display_delete(display);
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_now);
    test_texts();
    test_screen(1280, 720);
    test_screen(320, 480);
    test_screen(1024, 576); /* smaller landscape screen (layout kept from 0.9.0) */
    CHECK(lv_mem_test() == LV_RESULT_OK);
    lv_deinit();
    puts("Contacts: DISCOVER, ADVERTISE, scope menu, Home shortcut, failures and lifetime passed");
    return EXIT_SUCCESS;
}
