#ifndef MESHCORE_MAP_SETTINGS_H
#define MESHCORE_MAP_SETTINGS_H
/* Options > Carte: a section of the Options screen (basemap shown, where
 * its tiles come from, cache used) and RÉGLER, which opens the map sheet:
 *
 * - FOND DE CARTE: the basemaps of meshcore_map_basemaps(); a refused
 *   layer.json is listed, disabled, with its reason.
 * - CONNEXION: indicator; "hors ligne strict" forbids every Internet request.
 * - CLÉS API (CARTO, Geoapify): SAISIR / MODIFIER opens an editor (masked
 *   field, AFFICHER while typing, CORE5 keyboard); a saved key shows its
 *   last four characters, AFFICHER shows it whole for 10 s, SUPPRIMER asks
 *   CONFIRMER. States: absente, renseignée, vérification, valide, invalide,
 *   quota atteint, service indisponible (meshcore_keys.h). VÉRIFIER asks
 *   the provider (phase 2); in the simulator a test double answers with the
 *   "Réponse de test" chosen, and the state says "test simulé". Keys live in
 *   meshcore_map_keys(): RAM in the simulator (forgotten when it closes),
 *   encrypted NVS on the Tab5; never on the card, never in a log.
 * - CACHE TEMPORAIRE: keep the tiles seen, size budget (512 Mio by
 *   default), space used, VIDER (core5/cache only).
 * - PRÉCHARGEMENT ET ZONES: GPS prefetch (off by default), radius 5 / 10 /
 *   25 / 50 km, zooms, estimate (tiles, size, share of the daily quota),
 *   zone download with its progress, pause, resume, cancel.
 * - CARTES PERMANENTES: what the card keeps under core5/maps.
 * What the provider of the basemap does not allow is disabled, with the
 * reason in plain words. Network parts wait for phase 2 and say so.
 *
 * UI thread only. Settings go through meshcore_map_set_config(). */
#include "lvgl/lvgl.h"
#include "app/meshcore_keys.h"

/* Adds the section at the end of column (the Options screen) and its sheet
 * over workspace. Returns the section or NULL. */
lv_obj_t *meshcore_map_settings_create(lv_obj_t *column, lv_obj_t *workspace);
/* Summary of the section (basemap, indicator, cache). */
void meshcore_map_settings_update(lv_obj_t *section);
bool meshcore_map_settings_open(lv_obj_t *section);
/* The GPS section of Options > Système, in column (once): GPS on or off,
 * fixed position typed or pasted as coordinates (no connection needed),
 * what the map does with a touch and a long press. Its editor is the
 * sheet's. Returns the section or NULL. */
lv_obj_t *meshcore_map_settings_gps(lv_obj_t *section, lv_obj_t *column);
void meshcore_map_settings_dismiss(lv_obj_t *section);

#define MESHCORE_MAP_SETTINGS_ROWS 16
typedef struct {
    bool open;
    char basemap[48];       /* selected id */
    char summary[160];      /* section line */
    char estimate[160];
    char download_reason[160];
    char prefetch_reason[160];
    char used[160];
    unsigned int rows, permanent_rows;
    lv_obj_t *configure, *close, *strict, *keep, *prefetch, *cache_less, *cache_more, *clear, *download,
        *pause, *resume, *cancel, *zoom_min_less, *zoom_min_more, *zoom_max_less, *zoom_max_more, *progress;
    lv_obj_t *radius[4];
    lv_obj_t *row[MESHCORE_MAP_SETTINGS_ROWS];
    lv_obj_t *sheet, *content; /* for layout checks */
    /* API keys */
    char key_status[MESHCORE_KEY_COUNT][96], key_shown[MESHCORE_KEY_COUNT][300], keys_note[256], check_note[256],
        editor_status[160];
    bool key_revealed[MESHCORE_KEY_COUNT], editor_open;
    lv_obj_t *key_show[MESHCORE_KEY_COUNT], *key_edit[MESHCORE_KEY_COUNT], *key_delete[MESHCORE_KEY_COUNT],
        *key_check[MESHCORE_KEY_COUNT], *answer[4], *answer_row;
    lv_obj_t *editor, *field, *editor_save, *editor_cancel, *editor_reveal, *keyboard;
    char editor_title[48];
    /* Position */
    bool editing_position;
    char gps_note[256], fixed_text[200];
    char gps_sats[64]; /* "Satellites connectés : 9 (22 visibles)" */
    lv_obj_t *gps, *fixed_edit, *fixed_clear;
    lv_obj_t *ip; /* approximate position from the Internet address (0.9.2) */
    char ip_note[256];
} meshcore_map_settings_snapshot_t;
bool meshcore_map_settings_snapshot(lv_obj_t *section, meshcore_map_settings_snapshot_t *output);
#endif
