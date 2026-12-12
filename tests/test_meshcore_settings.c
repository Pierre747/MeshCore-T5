#define _GNU_SOURCE /* memmem */
/* Options screen: node name (CMD_SET_ADVERT_NAME through the model), its
 * sheet and keyboard, failure without radio, ANNONCER, lifetime. */
#include "ui_test_helpers.h"
#include "ui/meshcore_settings.h"
#include "ui/meshcore_device.h"
#include "ui/meshcore_field.h"
#include "ui/meshcore_map.h"
#include "ui/meshcore_map_settings.h"
#include "ui/meshcore_wifi_settings.h"
#include "ui/meshcore_connectivity.h"
#include "app/meshcore_storage.h"
#include "ui/meshcore_navigation.h"
#include "ui/meshcore_workspace.h"
#include "app/meshcore_sim.h"
#include <dirent.h>
#include <stdint.h>
#include <sys/stat.h>

static uint32_t now;
static uint32_t clock_now(void) { return now; }
static meshcore_model_t model;
static meshcore_sim_t sim;

static void run(uint32_t elapsed)
{
    for (uint32_t done = 0; done < elapsed;) {
        uint32_t step = elapsed - done < 50U ? elapsed - done : 50U;
        meshcore_sim_advance(&sim, step);
        now += step;
        done += step;
        lv_timer_handler();
    }
}

static void type(lv_obj_t *field, const char *text)
{
    lv_textarea_set_text(field, "");
    lv_textarea_add_text(field, text); /* goes through the INSERT filter */
}

static char card[64];
static const char *const SECRET = "6dc7fb95a3b246cfa0f3bcef5ce9ed9a";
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

/* Whether any file under dir contains needle. */
static bool tree_contains(const char *dir, const char *needle)
{
    DIR *d = opendir(dir);
    if (d == NULL)
        return false;
    bool found = false;
    struct dirent *e;
    while (!found && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            found = tree_contains(path, needle);
        } else if (S_ISREG(st.st_mode) && st.st_size < 1000000) {
            static char data[1000001];
            FILE *f = fopen(path, "rb");
            size_t n = f ? fread(data, 1, sizeof(data) - 1, f) : 0;
            if (f)
                fclose(f);
            data[n] = '\0';
            found = memmem(data, n, needle, strlen(needle)) != NULL;
        }
    }
    closedir(d);
    return found;
}

static void flip(lv_obj_t *sw);
static meshcore_wifi_sim_t wifi_sim;
static meshcore_wifi_memory_t wifi_memory;
static meshcore_wifi_t wifi;
static bool probe_live;
static bool probe_start(void *c)
{
    (void)c;
    probe_live = true;
    return true;
}
static meshcore_internet_t probe_result(void *c)
{
    (void)c;
    if (probe_live) {
        probe_live = false;
        return MESHCORE_INTERNET_CHECKING;
    }
    return MESHCORE_INTERNET_OK;
}

static int row_of_ssid(const meshcore_wifi_settings_snapshot_t *w, const char *ssid)
{
    for (unsigned int i = 0; i < w->rows; ++i)
        if (strcmp(w->row_ssid[i], ssid) == 0)
            return (int)i;
    return -1;
}

/* Options > Wi-Fi: switch, scan, password editor (wrong, right), Internet,
 * status bar, disconnection, open network, forgetting, switch off. */
static void test_wifi(lv_obj_t *nav, lv_obj_t *settings, lv_obj_t *workspace)
{
    lv_obj_t *section = meshcore_settings_wifi(settings);
    meshcore_wifi_settings_snapshot_t w;
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && !w.open && strcmp(w.summary, "Wi-Fi désactivé") == 0);
    CHECK(!lv_obj_has_state(w.section_switch, LV_STATE_CHECKED));
    lv_obj_send_event(w.networks_button, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && w.open && w.rows == 0);
    CHECK(strstr(w.store_note, "mémoire vive uniquement") != NULL && strstr(w.store_note, "oubliés à la fermeture") != NULL);
    flip(w.sheet_switch);
    run(1300);
    lv_obj_update_layout(nav);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && w.rows == 4 && strcmp(w.row_ssid[0], "Core5-Atelier") == 0);
    CHECK(strcmp(w.row_text[0], "sécurisé • -48 dBm") == 0 && strcmp(w.row_text[2], "ouvert • -74 dBm") == 0);
    check_inside(w.sheet, workspace);
    check_tree(w.sheet);
    CHECK(meshcore_model_device(&model)->wifi == MESHCORE_WIFI_DISCONNECTED); /* the status bar follows */
    /* Secured, not remembered: the password editor. */
    lv_obj_send_event(w.row[0], LV_EVENT_CLICKED, NULL);
    lv_obj_update_layout(nav);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && w.editor_open && !lv_obj_is_hidden(w.keyboard));
    CHECK(strcmp(w.editor_title, "MOT DE PASSE • Core5-Atelier") == 0 && lv_textarea_get_password_mode(w.field));
    check_inside(w.editor, workspace);
    check_tree(w.editor);
    lv_textarea_set_text(w.field, "court");
    lv_obj_send_event(w.editor_connect, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && w.editor_open && strcmp(w.editor_status, "Mot de passe de 8 à 63 caractères.") == 0);
    lv_textarea_set_text(w.field, "mauvais-mot-de-passe");
    lv_obj_send_event(w.editor_reveal, LV_EVENT_CLICKED, NULL);
    CHECK(!lv_textarea_get_password_mode(w.field));
    lv_obj_send_event(w.editor_connect, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && !w.editor_open && strcmp(lv_textarea_get_text(w.field), "") == 0);
    run(1800);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && strcmp(w.status, "Mot de passe refusé : Core5-Atelier") == 0);
    lv_obj_send_event(w.row[0], LV_EVENT_CLICKED, NULL);
    lv_textarea_set_text(w.field, MESHCORE_WIFI_SIM_PASSWORD);
    lv_obj_send_event(w.editor_connect, LV_EVENT_CLICKED, NULL);
    run(3000); /* join (1.5 s), then the Internet check */
    CHECK(meshcore_wifi_settings_snapshot(section, &w));
    CHECK(strncmp(w.status, "Connecté à Core5-Atelier • Internet OK", 40) == 0 && strncmp(w.summary, "Connecté à Core5", 16) == 0);
    int atelier = row_of_ssid(&w, "Core5-Atelier");
    CHECK(atelier >= 0 && strstr(w.row_text[atelier], "connu • connecté") != NULL && w.forget[atelier] != NULL);
    CHECK(meshcore_map_online() && meshcore_model_device(&model)->wifi == MESHCORE_WIFI_CONNECTED);
    CHECK(!lv_obj_is_hidden(w.disconnect));
    /* DÉCONNECTER: offline, the map knows. */
    lv_obj_send_event(w.disconnect, LV_EVENT_CLICKED, NULL);
    run(400);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && strcmp(w.status, "Non connecté") == 0 && !meshcore_map_online());
    /* Open network: joined at once. */
    lv_obj_send_event(w.row[row_of_ssid(&w, "Café du Port")], LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && !w.editor_open);
    run(3000);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && strncmp(w.status, "Connecté à Café du Port", 24) == 0);
    /* OUBLIER the first network: no longer "connu". */
    atelier = row_of_ssid(&w, "Core5-Atelier");
    lv_obj_send_event(w.forget[atelier], LV_EVENT_CLICKED, NULL);
    run(400);
    CHECK(meshcore_wifi_settings_snapshot(section, &w));
    atelier = row_of_ssid(&w, "Core5-Atelier");
    CHECK(atelier >= 0 && strstr(w.row_text[atelier], "connu") == NULL && w.forget[atelier] == NULL);
    /* Nothing written, nothing logged. */
    CHECK(!tree_contains(card, MESHCORE_WIFI_SIM_PASSWORD) && strstr(logged, MESHCORE_WIFI_SIM_PASSWORD) == NULL);
    CHECK(strstr(logged, "mauvais-mot-de-passe") == NULL);
    /* Off. */
    flip(w.sheet_switch);
    run(400);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && strcmp(w.status, "Wi-Fi désactivé") == 0 && w.rows == 0);
    CHECK(meshcore_model_device(&model)->wifi == MESHCORE_WIFI_OFF && !meshcore_map_online());
    meshcore_wifi_forget(&wifi, "Café du Port");
    meshcore_wifi_settings_dismiss(section);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && !w.open);
}

/* Options > Carte > CLÉS API: entry, masking, temporary display, simulated
 * checks, change during a check, strict offline, deletion; nothing on disk
 * nor in the log. */
static void test_keys(lv_obj_t *nav, lv_obj_t *section, lv_obj_t *workspace)
{
    meshcore_map_settings_snapshot_t ms;
    CHECK(meshcore_map_settings_open(section) && meshcore_map_settings_snapshot(section, &ms));
    CHECK(strstr(ms.keys_note, "mémoire vive uniquement") != NULL && strstr(ms.keys_note, "oubliées à la fermeture du simulateur") != NULL);
    for (int i = 0; i < 2; ++i) {
        CHECK(strcmp(ms.key_status[i], "Absente") == 0 && strcmp(ms.key_shown[i], "Aucune clé") == 0);
        CHECK(lv_obj_is_hidden(ms.key_show[i]) && lv_obj_is_hidden(ms.key_delete[i]) && lv_obj_is_hidden(ms.key_check[i]));
        CHECK(find_text(ms.key_edit[i], "SAISIR") != NULL);
    }
    CHECK(!lv_obj_is_hidden(ms.answer_row) && lv_obj_has_state(ms.answer[0], LV_STATE_CHECKED));
    /* SAISIR Geoapify: masked field, keyboard; a short key is refused. */
    lv_obj_send_event(ms.key_edit[1], LV_EVENT_CLICKED, NULL);
    lv_obj_update_layout(nav);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open && !lv_obj_is_hidden(ms.keyboard));
    CHECK(lv_textarea_get_password_mode(ms.field) && strcmp(lv_textarea_get_text(ms.field), "") == 0);
    check_inside(ms.editor, workspace);
    check_tree(ms.editor);
    lv_textarea_set_text(ms.field, "trop-court");
    lv_obj_send_event(ms.editor_save, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.editor_open);
    CHECK(strstr(ms.editor_status, "Clé trop courte") != NULL);
    lv_textarea_set_text(ms.field, SECRET);
    lv_obj_send_event(ms.editor_reveal, LV_EVENT_CLICKED, NULL); /* shown while typing */
    CHECK(!lv_textarea_get_password_mode(ms.field) && meshcore_field_revealed(ms.field)); /* open eye */
    CHECK(ms.editor_reveal == meshcore_field_eye(ms.field) && lv_obj_get_parent(ms.editor_reveal) == ms.field);
    lv_obj_send_event(ms.editor_save, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.editor_open);
    CHECK(strcmp(lv_textarea_get_text(ms.field), "") == 0 && lv_textarea_get_password_mode(ms.field));
    CHECK(strcmp(ms.key_status[1], "Renseignée • non vérifiée") == 0 && strcmp(ms.key_shown[1], "•••• ed9a") == 0);
    CHECK(find_text(ms.key_edit[1], "MODIFIER") != NULL && !lv_obj_is_hidden(ms.key_delete[1]));
    CHECK(strcmp(ms.key_status[0], "Absente") == 0);
    /* AFFICHER: whole key for 10 s, then masked again. */
    lv_obj_send_event(ms.key_show[1], LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.key_revealed[1] && strcmp(ms.key_shown[1], SECRET) == 0);
    lv_obj_update_layout(nav);
    check_tree(ms.sheet);
    run(10100);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.key_revealed[1] && strcmp(ms.key_shown[1], "•••• ed9a") == 0);
    /* VÉRIFIER with each test answer: never valid without "test simulé". */
    static const char *const expected[4] = {"Valide (test simulé)", "Invalide (test simulé)", "Quota atteint (test simulé)",
                                            "Service indisponible (test simulé)"};
    for (int k = 0; k < 4; ++k) {
        lv_obj_send_event(ms.answer[k], LV_EVENT_CLICKED, NULL);
        lv_obj_send_event(ms.key_check[1], LV_EVENT_CLICKED, NULL);
        CHECK(meshcore_map_settings_snapshot(section, &ms) && strcmp(ms.key_status[1], "Vérification…") == 0);
        CHECK(lv_obj_has_state(ms.key_check[1], LV_STATE_DISABLED));
        run(800);
        CHECK(meshcore_map_settings_snapshot(section, &ms) && strcmp(ms.key_status[1], expected[k]) == 0);
    }
    /* A key changed during a check keeps its own state. */
    lv_obj_send_event(ms.answer[0], LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(ms.key_check[1], LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(ms.key_edit[1], LV_EVENT_CLICKED, NULL);
    meshcore_map_settings_snapshot(section, &ms);
    lv_textarea_set_text(ms.field, "abcdefghijklmnop1234");
    lv_obj_send_event(ms.editor_save, LV_EVENT_CLICKED, NULL);
    run(800);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && strcmp(ms.key_status[1], "Renseignée • non vérifiée") == 0);
    CHECK(strcmp(ms.key_shown[1], "•••• 1234") == 0);
    lv_obj_send_event(ms.key_edit[1], LV_EVENT_CLICKED, NULL); /* back to the first key */
    meshcore_map_settings_snapshot(section, &ms);
    lv_textarea_set_text(ms.field, SECRET);
    lv_obj_send_event(ms.editor_save, LV_EVENT_CLICKED, NULL);
    /* Strict offline: no check at all. */
    meshcore_map_config_t c = *meshcore_map_config();
    c.offline_only = true;
    meshcore_map_set_config(&c);
    meshcore_map_settings_open(section);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && lv_obj_has_state(ms.key_check[1], LV_STATE_DISABLED));
    CHECK(strncmp(ms.check_note, "Hors ligne strict", 17) == 0);
    c.offline_only = false;
    meshcore_map_set_config(&c);
    /* CARTO too, then closing the sheet hides a revealed key. */
    lv_obj_send_event(ms.key_edit[0], LV_EVENT_CLICKED, NULL);
    meshcore_map_settings_snapshot(section, &ms);
    lv_textarea_set_text(ms.field, "carto_key-0123456789.abcd");
    lv_obj_send_event(ms.editor_save, LV_EVENT_CLICKED, NULL);
    meshcore_map_settings_open(section);
    lv_obj_send_event(ms.key_show[0], LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.key_revealed[0]);
    lv_obj_send_event(ms.close, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.key_revealed[0] && strcmp(ms.key_shown[0], "•••• abcd") == 0);
    /* Nothing written: neither the card nor the log saw a key. */
    CHECK(!tree_contains(card, SECRET) && !tree_contains(card, "carto_key-0123456789"));
    CHECK(strstr(logged, SECRET) == NULL && strstr(logged, "carto_key") == NULL);
    /* SUPPRIMER: CONFIRMER first, which expires; then erased. */
    meshcore_map_settings_open(section);
    lv_obj_send_event(ms.key_delete[1], LV_EVENT_CLICKED, NULL);
    CHECK(find_text(ms.key_delete[1], "CONFIRMER") != NULL);
    run(4100);
    CHECK(find_text(ms.key_delete[1], "SUPPRIMER") != NULL && meshcore_keys_has(meshcore_map_keys(), MESHCORE_KEY_GEOAPIFY));
    for (int i = 0; i < 2; ++i) {
        lv_obj_send_event(ms.key_delete[i], LV_EVENT_CLICKED, NULL);
        lv_obj_send_event(ms.key_delete[i], LV_EVENT_CLICKED, NULL);
    }
    CHECK(meshcore_map_settings_snapshot(section, &ms) && strcmp(ms.key_status[0], "Absente") == 0 && strcmp(ms.key_status[1], "Absente") == 0);
    CHECK(!meshcore_keys_has(meshcore_map_keys(), MESHCORE_KEY_CARTO));
    /* Leaving with a key half typed and a key shown: both dropped. */
    lv_obj_send_event(ms.key_edit[0], LV_EVENT_CLICKED, NULL);
    lv_textarea_set_text(ms.field, "half-typed-secret-0000");
    meshcore_map_settings_dismiss(section);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.open && !ms.editor_open && strcmp(lv_textarea_get_text(ms.field), "") == 0);
    CHECK(!meshcore_keys_has(meshcore_map_keys(), MESHCORE_KEY_CARTO));
}

static void flip(lv_obj_t *sw)
{
    if (lv_obj_has_state(sw, LV_STATE_CHECKED))
        lv_obj_remove_state(sw, LV_STATE_CHECKED);
    else
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
}

/* Options > Carte: summary, sheet, basemaps, what CARTO forbids, strict
 * offline, cache budget and VIDER, radius and zooms, lifetime. */
static void test_map_section(lv_obj_t *nav, lv_obj_t *settings, lv_obj_t *workspace)
{
    lv_obj_t *section = meshcore_settings_map(settings);
    meshcore_map_settings_snapshot_t ms;
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.open);
    CHECK(strstr(ms.summary, "HORS LIGNE") != NULL && strstr(ms.summary, "/ 512 Mio") != NULL);
    lv_obj_scroll_to_view_recursive(ms.configure, LV_ANIM_OFF); /* below Wi-Fi: scrolled to */
    lv_obj_update_layout(nav);
    lv_obj_scroll_to_view_recursive(ms.configure, LV_ANIM_OFF);
    lv_obj_update_layout(nav);
    check_inside(ms.configure, settings);
    char path[256];
    snprintf(path, sizeof(path), "%s/core5/cache/geoapify/dark-matter/3/1/1.png", card);
    CHECK(meshcore_storage_write_atomic(path, "0123456789", 10));
    lv_obj_send_event(ms.configure, LV_EVENT_CLICKED, NULL);
    lv_obj_update_layout(nav);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && ms.open && ms.rows == 6 && ms.permanent_rows == 1);
    CHECK(strcmp(ms.basemap, "custom/relief") == 0); /* the map with tiles on the card */
    CHECK(strcmp(ms.used, "Utilisé : 10 o. Les cartes permanentes (core5/maps) ne sont jamais effacées seules.") == 0);
    check_inside(ms.sheet, workspace);
    check_tree(ms.sheet);
    CHECK(lv_obj_has_state(ms.row[4], LV_STATE_DISABLED)); /* custom/broken: no layer.json */
    CHECK(lv_obj_has_state(ms.row[5], LV_STATE_CHECKED));
    CHECK(strcmp(ms.download_reason, "Carte locale : à préparer sur un ordinateur (docs/MAPS.md).") == 0);
    CHECK(lv_obj_has_state(ms.download, LV_STATE_DISABLED) && lv_obj_has_state(ms.pause, LV_STATE_DISABLED));
    /* CARTO: neither prefetch nor permanent zones. */
    lv_obj_send_event(ms.row[3], LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && strcmp(ms.basemap, "carto/dark_all") == 0);
    CHECK(lv_obj_has_state(ms.row[3], LV_STATE_CHECKED) && !lv_obj_has_state(ms.row[5], LV_STATE_CHECKED));
    CHECK(lv_obj_has_state(ms.prefetch, LV_STATE_DISABLED));
    CHECK(strcmp(ms.prefetch_reason, "CARTO n’autorise pas le préchargement.") == 0);
    CHECK(strcmp(ms.download_reason, "CARTO n’autorise ni le stockage permanent ni le téléchargement massif.") == 0);
    CHECK(strstr(ms.estimate, "quota") == NULL);
    /* Geoapify: prefetch allowed (off by default), the quota counted. */
    lv_obj_send_event(ms.row[0], LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && strcmp(ms.basemap, "geoapify/dark-matter") == 0);
    CHECK(!lv_obj_has_state(ms.prefetch, LV_STATE_DISABLED) && !lv_obj_has_state(ms.prefetch, LV_STATE_CHECKED));
    CHECK(strstr(ms.estimate, "quota du jour") != NULL && strstr(ms.estimate, "10 km") != NULL);
    flip(ms.prefetch);
    CHECK(meshcore_map_config()->prefetch);
    meshcore_map_settings_snapshot(section, &ms);
    CHECK(strcmp(ms.download_reason, "Pas d’accès Internet : connecte le Wi-Fi.") == 0);
    /* Strict offline: no prefetch, no download, said in the summary. */
    flip(ms.strict);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && meshcore_map_config()->offline_only);
    CHECK(lv_obj_has_state(ms.prefetch, LV_STATE_DISABLED) && strstr(ms.summary, "HORS LIGNE STRICT") != NULL);
    CHECK(strcmp(ms.download_reason, "Hors ligne strict : aucun téléchargement.") == 0);
    flip(ms.strict);
    /* Budget, radius, zooms. */
    lv_obj_send_event(ms.cache_more, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_config()->cache_mib == 1024);
    lv_obj_send_event(ms.radius[2], LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(ms.zoom_max_more, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(ms.zoom_min_less, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && strstr(ms.summary, "/ 1 Gio") != NULL);
    CHECK(meshcore_map_config()->radius_km == 25 && lv_obj_has_state(ms.radius[2], LV_STATE_CHECKED));
    CHECK(meshcore_map_config()->zoom_min == 7 && meshcore_map_config()->zoom_max == 15 && strstr(ms.estimate, "25 km") != NULL);
    /* VIDER: core5/cache only. */
    lv_obj_send_event(ms.clear, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !meshcore_storage_is_file(path));
    CHECK(strncmp(ms.used, "Utilisé : 0 o.", strlen("Utilisé : 0 o.")) == 0);
    snprintf(path, sizeof(path), "%s/core5/maps/custom/relief/layer.json", card);
    CHECK(meshcore_storage_is_file(path));
    lv_obj_update_layout(nav);
    check_tree(ms.sheet);
    lv_obj_send_event(ms.close, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.open);
    lv_obj_send_event(ms.configure, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_HOME)); /* leaving the tab closes it */
    CHECK(meshcore_map_settings_snapshot(section, &ms) && !ms.open);
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_SETTINGS));
    meshcore_map_config_t defaults;
    meshcore_map_config_defaults(&defaults);
    meshcore_map_set_config(&defaults);
    test_keys(nav, section, workspace);
}

/* Tab5 whose Wi-Fi chip has not answered: the reason instead of simulator
 * texts, a switch that retries, then a real backend's password note. */
static unsigned int retries;
static void retry_wifi(void *user)
{
    CHECK(user == &retries);
    ++retries;
    meshcore_connectivity_set_absent("Nouvel essai du Wi-Fi (ESP32-C6)…", NULL, NULL);
}

static void test_wifi_absent(void)
{
    lv_display_t *display = lv_display_create(1280, 720);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    unsigned int timers = timer_count();
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    lv_obj_t *settings = nav ? meshcore_navigation_get_settings(nav) : NULL;
    lv_obj_t *section = settings ? meshcore_settings_wifi(settings) : NULL;
    CHECK(section && meshcore_navigation_select(nav, MESHCORE_TAB_SETTINGS));
    meshcore_wifi_settings_snapshot_t w;
    CHECK(!meshcore_connectivity_retry() && !meshcore_connectivity_can_retry());

    /* Starting: its words, switch locked, no password note. */
    meshcore_connectivity_set_absent("Démarrage du Wi-Fi (ESP32-C6)…", NULL, NULL);
    CHECK(meshcore_wifi_settings_open(section) && meshcore_wifi_settings_snapshot(section, &w));
    CHECK(strcmp(w.status, "Démarrage du Wi-Fi (ESP32-C6)…") == 0 && w.store_note[0] == '\0');
    CHECK(lv_obj_has_state(w.sheet_switch, LV_STATE_DISABLED) && find_text(section, "Démarrage du Wi-Fi (ESP32-C6)…"));
    CHECK(!find_text(section, "Simulateur") && strstr(w.store_note, "fictifs") == NULL);

    /* Failed: the switch stays usable and turning it on retries once. */
    meshcore_connectivity_set_absent("Le module Wi-Fi ESP32-C6 ne répond pas.", retry_wifi, &retries);
    run(400);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && strcmp(w.status, "Wi-Fi indisponible • active-le pour réessayer") == 0);
    CHECK(!lv_obj_has_state(w.sheet_switch, LV_STATE_DISABLED) && !lv_obj_has_state(w.sheet_switch, LV_STATE_CHECKED));
    flip(w.sheet_switch);
    CHECK(retries == 1 && meshcore_wifi_settings_snapshot(section, &w));
    CHECK(strcmp(w.status, "Nouvel essai du Wi-Fi (ESP32-C6)…") == 0 && !lv_obj_has_state(w.sheet_switch, LV_STATE_CHECKED));
    CHECK(lv_obj_has_state(w.sheet_switch, LV_STATE_DISABLED) && !meshcore_connectivity_retry() && retries == 1);
    char long_reason[400];
    memset(long_reason, 'x', sizeof(long_reason) - 1U);
    long_reason[sizeof(long_reason) - 1U] = '\0';
    meshcore_connectivity_set_absent(long_reason, NULL, NULL); /* cut, never overflows */
    CHECK(strlen(meshcore_connectivity_absent_reason()) == 159U);
    meshcore_connectivity_set_absent(meshcore_connectivity_absent_reason(), NULL, NULL); /* onto itself */
    CHECK(strlen(meshcore_connectivity_absent_reason()) == 159U);

    /* The chip answered: a real backend (not "simulateur"), passwords in RAM. */
    static meshcore_wifi_sim_t chip_sim;
    static meshcore_wifi_memory_t chip_memory;
    static meshcore_wifi_t chip;
    meshcore_wifi_backend_t backend = meshcore_wifi_sim_backend(&chip_sim);
    backend.name = "esp_wifi";
    meshcore_wifi_store_t store = meshcore_wifi_memory_store(&chip_memory);
    meshcore_wifi_init(&chip, &backend, &store, NULL);
    CHECK(meshcore_wifi_enable(&chip, true));
    CHECK(meshcore_connectivity_start(&chip, NULL) && !meshcore_connectivity_can_retry());
    run(400);
    CHECK(meshcore_wifi_settings_snapshot(section, &w) && !lv_obj_has_state(w.sheet_switch, LV_STATE_DISABLED));
    CHECK(strstr(w.store_note, "à ressaisir après un redémarrage") != NULL && strstr(w.store_note, "Simulateur") == NULL);
    /* A store that keeps them (the microSD on the Tab5): its own words. */
    meshcore_connectivity_stop();
    meshcore_wifi_deinit(&chip);
    store.persistent = true;
    store.description = "carte microSD, chiffrés pour cette Tab5";
    meshcore_wifi_init(&chip, &backend, &store, NULL);
    CHECK(meshcore_wifi_enable(&chip, true) && meshcore_connectivity_start(&chip, NULL));
    run(400);
    CHECK(meshcore_wifi_settings_snapshot(section, &w));
    CHECK(strcmp(w.store_note, "Mots de passe enregistrés (carte microSD, chiffrés pour cette Tab5), jamais dans "
                               "les journaux.") == 0);
    meshcore_wifi_settings_dismiss(section);
    meshcore_wifi_settings_open(section); /* opening scans */
    CHECK(meshcore_wifi_status(&chip)->scanning);
    meshcore_wifi_settings_dismiss(section);
    meshcore_connectivity_stop();
    CHECK(meshcore_connectivity_absent_reason() == NULL);
    meshcore_wifi_deinit(&chip);
    lv_obj_delete(nav);
    CHECK(timer_count() == timers);
    lv_display_delete(display);
}

/* MeshCore options (0.8.0) against the simulated radio. */
static void test_mesh_options(lv_obj_t *nav, lv_obj_t *settings)
{
    const meshcore_mesh_options_t *o = meshcore_settings_mesh_options(settings);
    CHECK(o != NULL && o->alert != NULL);
    meshcore_prefs_t defaults;
    meshcore_prefs_defaults(&defaults);
    /* Automatic advert: off, then every hour, every 3 h; never below off. */
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_PROFILE));
    CHECK(strcmp(lv_label_get_text(o->advert_value), "désactivée") == 0 && lv_obj_has_state(o->advert_less, LV_STATE_DISABLED));
    lv_obj_send_event(o->advert_more, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(o->advert_more, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_device_prefs()->advert_every_min == 180 && strcmp(lv_label_get_text(o->advert_value), "toutes les 3 h") == 0);
    /* Position in adverts: none at first (the simulated radio shares none). */
    CHECK(lv_obj_has_state(o->position[0], LV_STATE_CHECKED) && find_text(settings, "La radio n'annonce pas de position."));
    lv_obj_send_event(o->position[1], LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_device_prefs()->advert_position == MESHCORE_ADVERT_POSITION_APPROX);
    CHECK(lv_obj_has_state(o->position[1], LV_STATE_CHECKED) && !lv_obj_has_state(o->position[0], LV_STATE_CHECKED));
    /* No GPS, no fixed position here: nothing can be sent. */
    run(2000);
    CHECK(find_text(settings, "Aucune position connue (ni GPS ni position fixe) : rien n'est envoyé."));
    meshcore_settings_snapshot_t snap;
    CHECK(meshcore_settings_open(settings, -1)); /* the tile says it too */
    CHECK(meshcore_settings_snapshot(settings, &snap) &&
          strstr(snap.tile_state[MESHCORE_OPTIONS_PROFILE], "annonce toutes les 3 h, position ~1 km") != NULL);
    /* Path identifiers: 1 byte, then 2 (the simulated radio accepts). */
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_RADIO));
    CHECK(lv_obj_has_state(o->path[0], LV_STATE_CHECKED) && !lv_obj_has_state(o->path[1], LV_STATE_DISABLED));
    lv_obj_send_event(o->path[1], LV_EVENT_CLICKED, NULL);
    run(200);
    uint8_t mode = 9;
    CHECK(meshcore_model_path_hash_mode(&model, &mode) && mode == 1 && lv_obj_has_state(o->path[1], LV_STATE_CHECKED));
    /* Radio survey: read while the page is shown. */
    lv_obj_update_layout(nav);
    run(1200);
    CHECK(meshcore_model_radio_stats(&model) != NULL);
    CHECK(strncmp(lv_label_get_text(o->noise), "Bruit de fond : -11", 19) == 0);
    CHECK(strncmp(lv_label_get_text(o->signal), "Dernier paquet reçu : RSSI -", 28) == 0);
    /* Another page: no more reads. */
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_SCREEN));
    meshcore_radio_stats_t before = *meshcore_model_radio_stats(&model);
    run(MESHCORE_MESH_OPTIONS_SURVEY_MS * 2U);
    CHECK(meshcore_model_radio_stats(&model)->time_ms == before.time_ms);
    /* New-contact alert, on by default. */
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_NOTIFICATIONS));
    CHECK(lv_obj_has_state(o->alert, LV_STATE_CHECKED));
    lv_obj_remove_state(o->alert, LV_STATE_CHECKED);
    lv_obj_send_event(o->alert, LV_EVENT_VALUE_CHANGED, NULL);
    CHECK(!meshcore_device_prefs()->new_contact_alert);
    lv_obj_update_layout(nav);
    check_tree(settings);
    meshcore_device_set_prefs(&defaults);
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_PROFILE));
}

static void test_screen(int32_t width, int32_t height)
{
    lv_display_t *display = lv_display_create(width, height);
    CHECK(display);
    lv_display_delete_refr_timer(display);
    unsigned int timers = timer_count();
    lv_obj_t *nav = meshcore_navigation_create(lv_display_get_screen_active(display));
    lv_obj_t *settings = meshcore_navigation_get_settings(nav);
    CHECK(nav && settings);
    lv_obj_t *workspace = lv_obj_get_parent(lv_obj_get_parent(settings));
    meshcore_settings_snapshot_t snap;
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.name[0] == '\0');
    CHECK(lv_obj_has_state(snap.edit, LV_STATE_DISABLED) && find_text(settings, "—")); /* no model */
    CHECK(find_text(settings, "Aucun module radio : nom indisponible."));

    CHECK(meshcore_sim_start(&sim, &model, MESHCORE_SIM_NORMAL, 3));
    CHECK(meshcore_navigation_bind_model(nav, &model));
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_SETTINGS));
    run(1400);
    lv_obj_update_layout(nav);
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.open == -1); /* the tiles first */
    check_tree(settings);
    CHECK(meshcore_settings_open(settings, MESHCORE_OPTIONS_PROFILE)); /* the name row */
    lv_obj_update_layout(nav);
    check_tree(settings);
    CHECK(meshcore_settings_snapshot(settings, &snap) && strcmp(snap.name, "T5 Démo") == 0);
    CHECK(find_text(settings, "T5 Démo") && !lv_obj_has_state(snap.edit, LV_STATE_DISABLED));
    CHECK(find_text(settings, width < 640 ? LV_SYMBOL_EDIT : "MODIFIER"));
    CHECK(lv_obj_is_hidden(snap.advertise));
    lv_obj_scroll_to_view_recursive(snap.edit, LV_ANIM_OFF);
    lv_obj_update_layout(nav);
    check_inside(snap.edit, settings);
    test_wifi(nav, settings, workspace);
    test_map_section(nav, settings, workspace);
    test_mesh_options(nav, settings);

    /* MODIFIER: the sheet with the current name and the keyboard. */
    lv_obj_send_event(snap.edit, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.editing && snap.keyboard);
    CHECK(strcmp(lv_textarea_get_text(snap.field), "T5 Démo") == 0);
    lv_obj_update_layout(nav);
    check_inside(snap.field, workspace);
    check_inside(snap.save, workspace);
    /* Empty, unchanged, too long. */
    type(snap.field, "   ");
    lv_obj_send_event(snap.save, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_settings_snapshot(settings, &snap) && strcmp(snap.error, "Donne un nom au nœud (31 octets au plus).") == 0);
    type(snap.field, "T5 Démo ");
    lv_obj_send_event(snap.save, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_settings_snapshot(settings, &snap) && strcmp(snap.error, "C’est déjà le nom de ce nœud.") == 0);
    type(snap.field, "Un nom beaucoup trop long pour la radio");
    CHECK(strlen(lv_textarea_get_text(snap.field)) <= MESHCORE_MODEL_NAME_SIZE - 1U);
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.error[0] == '\0'); /* typing clears it */
    /* A new name: sent, then the top right identity follows. */
    type(snap.field, "Poste Marmande");
    lv_obj_send_event(snap.save, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_name_state(&model) == MESHCORE_ACTION_QUEUED);
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.waiting && !snap.keyboard);
    CHECK(lv_obj_has_state(snap.save, LV_STATE_DISABLED) && find_text(workspace, "Envoi au module radio…"));
    run(MESHCORE_SIM_NAME_MS + 50U);
    CHECK(meshcore_settings_snapshot(settings, &snap) && !snap.editing && !snap.waiting && snap.renamed);
    CHECK(strcmp(snap.name, "Poste Marmande") == 0 && find_text(settings, "Poste Marmande"));
    CHECK(find_text(workspace, "Poste Marmande • MESHCORE")); /* identity, top right */
    CHECK(!lv_obj_is_hidden(snap.advertise) && find_text(settings, "Nom enregistré : les autres le verront à ta prochaine annonce."));
    lv_obj_update_layout(nav);
    check_tree(settings);
    /* ANNONCER: a zero-hop advert carrying the new name. */
    lv_obj_send_event(snap.advertise, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_model_advert_state(&model) == MESHCORE_ACTION_QUEUED);
    CHECK(meshcore_settings_snapshot(settings, &snap) && !snap.renamed && lv_obj_is_hidden(snap.advertise));
    run(MESHCORE_SIM_ADVERT_MS + 100U);

    /* Without the radio module: failure in place, the name stays. */
    CHECK(meshcore_sim_inject(&sim, MESHCORE_SIM_INJECT_LINK_LOSS));
    run(100);
    lv_obj_send_event(snap.edit, LV_EVENT_CLICKED, NULL);
    meshcore_settings_snapshot(settings, &snap);
    type(snap.field, "Poste Agen");
    lv_obj_send_event(snap.save, LV_EVENT_CLICKED, NULL);
    run(MESHCORE_SIM_NAME_MS + 50U);
    CHECK(meshcore_settings_snapshot(settings, &snap) && snap.editing && !snap.waiting);
    CHECK(strcmp(snap.error, "Échec : le module radio n’a pas enregistré le nom. Vérifie la connexion.") == 0);
    CHECK(strcmp(snap.name, "Poste Marmande") == 0);
    /* FERMER, then leaving the tab closes a reopened sheet. */
    lv_obj_send_event(snap.cancel, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_settings_snapshot(settings, &snap) && !snap.editing);
    lv_obj_send_event(snap.edit, LV_EVENT_CLICKED, NULL);
    CHECK(meshcore_navigation_select(nav, MESHCORE_TAB_HOME));
    CHECK(meshcore_settings_snapshot(settings, &snap) && !snap.editing && !snap.keyboard);

    CHECK(meshcore_navigation_bind_model(nav, NULL));
    CHECK(meshcore_settings_snapshot(settings, &snap) && lv_obj_has_state(snap.edit, LV_STATE_DISABLED));
    lv_obj_delete(nav);
    CHECK(timer_count() == timers);
    lv_display_delete(display);
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_now);
    lv_log_register_print_cb(capture_log);
    /* A card with one prepared map and one without its layer.json. */
    snprintf(card, sizeof(card), "/tmp/meshcore-options-XXXXXX");
    CHECK(mkdtemp(card) != NULL);
    char path[256];
    snprintf(path, sizeof(path), "%s/core5/maps/custom/relief/layer.json", card);
    const char *layer = "{\"name\":\"Relief Gascogne\",\"format\":\"png\",\"projection\":\"EPSG:3857\","
                        "\"minzoom\":8,\"maxzoom\":13,\"attribution\":\"© OpenStreetMap contributors\","
                        "\"license\":\"ODbL\"}";
    CHECK(meshcore_storage_write_atomic(path, layer, strlen(layer)));
    snprintf(path, sizeof(path), "%s/core5/maps/custom/relief/8", card);
    CHECK(meshcore_storage_make_dirs(path));
    snprintf(path, sizeof(path), "%s/core5/maps/custom/broken", card);
    CHECK(meshcore_storage_make_dirs(path));
    meshcore_map_set_storage(card);
    meshcore_wifi_backend_t backend = meshcore_wifi_sim_backend(&wifi_sim);
    meshcore_wifi_store_t store = meshcore_wifi_memory_store(&wifi_memory);
    meshcore_wifi_probe_t probe = {probe_start, probe_result, NULL};
    test_wifi_absent();
    meshcore_wifi_init(&wifi, &backend, &store, &probe);
    CHECK(meshcore_connectivity_start(&wifi, &model) && !meshcore_connectivity_start(&wifi, &model));
    test_screen(1280, 720);
    test_screen(320, 480);
    test_screen(1024, 576); /* smaller landscape screen (layout kept from 0.9.0) */
    meshcore_connectivity_stop();
    meshcore_wifi_deinit(&wifi);
    meshcore_map_set_storage(NULL);
    CHECK(meshcore_storage_remove_tree(card));
    CHECK(lv_mem_test() == LV_RESULT_OK);
    lv_deinit();
    puts("Options: node name sheet, CMD_SET_ADVERT_NAME, failure, ANNONCER, Carte sheet, API keys and lifetime passed");
    return EXIT_SUCCESS;
}
