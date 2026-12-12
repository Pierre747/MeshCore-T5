#ifndef MESHCORE_DEVICE_SETTINGS_H
#define MESHCORE_DEVICE_SETTINGS_H
/* Sections of Options that belong to CORE5 itself (meshcore_device.h):
 * - display: Thème, Son, Clavier, Langue, Horloge et heure, Affichage
 *   (backlight slider), Veille et verrouillage;
 * - Bluetooth: switch, search, keyboards and mice found, paired, forgotten;
 * - tools: Outils (version, memory, uptime, reset), Sauvegardes (export and
 *   restore on the microSD, nothing secret), Journaux (logbook written to
 *   the microSD, nothing secret);
 * - update: installed version, check now, automatic checks, pre-releases
 *   (the GitHub Releases channel comes with step 2: simulated here).
 * Each create() adds a holder (a transparent column) to column and returns
 * it; everything is freed with it. UI thread only. */
#include "lvgl/lvgl.h"
#include "app/meshcore_http.h"
#include "app/meshcore_model.h"

lv_obj_t *meshcore_display_settings_create(lv_obj_t *column, bool compact);
lv_obj_t *meshcore_bluetooth_settings_create(lv_obj_t *column, bool compact);
lv_obj_t *meshcore_tools_settings_create(lv_obj_t *column, bool compact);
lv_obj_t *meshcore_update_settings_create(lv_obj_t *column, bool compact);
/* Where the update check goes (copied; the same transport as the map's).
 * NULL or never set: RECHERCHER says there is no network. Once, before the
 * screens; later calls are ignored. */
void meshcore_update_settings_set_transport(const meshcore_http_transport_t *transport);
/* Automatic check (0.9.0, "Rechercher les mises à jour automatiquement"):
 * a minute after the start, then once a day; again after an hour when
 * GitHub could not answer. A newer version is announced once, through
 * notice (the navigation's banner). */
#define MESHCORE_UPDATE_AUTO_FIRST_MS 60000U
#define MESHCORE_UPDATE_AUTO_EVERY_MS (24U * 3600U * 1000U)
#define MESHCORE_UPDATE_AUTO_RETRY_MS (3600U * 1000U)
void meshcore_update_settings_set_notice(void (*notice)(void *context, const char *version, bool beta), void *context);
void meshcore_update_settings_clear_notice(void *context);
/* Tests: as at the start (never checked, nothing announced). */
void meshcore_update_settings_auto_reset(void);
/* Waits for a check in flight (end of program, tests). */
void meshcore_update_settings_shutdown(void);
/* Tools: the auto-add setting goes into backups and comes back from them. */
void meshcore_tools_settings_bind_model(lv_obj_t *tools, meshcore_model_t *model);
/* Texts again (from the settings in force, the Bluetooth state...). */
void meshcore_device_settings_update(lv_obj_t *holder);

typedef struct {
    /* display */
    lv_obj_t *theme[2], *sound, *volume, *touch_sound, *sound_test, *layout[3], *language[2], *clock_24h, *zone_less, *zone_more,
        *time_auto, *hour_less, *hour_more, *minute_less, *minute_more, *set_time, *backlight, *sleep_less, *sleep_more,
        *lock_less, *lock_more, *saver, *off_less, *off_more, *scale;
    char zone[64], time[16], backlight_text[16], sleep[24], lock[24], off[24], scale_note[160];
    /* Bluetooth */
    lv_obj_t *bt, *bt_scan, *bt_found[8], *bt_pair[8], *bt_paired[4], *bt_forget[4];
    unsigned int bt_found_rows, bt_paired_rows;
    char bt_status[128];
    /* tools */
    lv_obj_t *reset, *export_backup, *restore, *logs, *card_recover;
    char info[160], backup_status[200], logs_status[200], card_status[320];
    /* update */
    lv_obj_t *check, *auto_check, *beta;
    char update_status[160];
} meshcore_device_settings_snapshot_t;
bool meshcore_device_settings_snapshot(lv_obj_t *holder, meshcore_device_settings_snapshot_t *out);
#endif
