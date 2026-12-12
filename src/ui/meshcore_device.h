#ifndef MESHCORE_DEVICE_H
#define MESHCORE_DEVICE_H
/* CORE5 device settings in force (meshcore_prefs) and what they do on the
 * screen, whatever page is shown:
 * - theme: Vision nocturne puts a red multiply filter over the whole
 *   screen (system layer), dark-adapted eyes keep their night vision;
 * - backlight: the platform hook (Tab5 PWM); without one (simulator) a
 *   black veil of the same strength;
 * - sleep: after the delay untouched, the screensaver (time, date, a
 *   summary; meshcore_screensaver) at a 10 % backlight, then after
 *   screen_off_s more the screen off (hook at 0 %); without the
 *   screensaver, off at once. The first touch only wakes it;
 * - lock: after the delay untouched, a lock screen (time, date); a double
 *   touch unlocks it;
 * - keyboard letters (meshcore_keyboard_set_letters), clock format
 *   (meshcore_statusbar_set_24h), time and time zone (platform hook);
 * - Bluetooth: the shared meshcore_bt_t, advanced by the module's timer.
 * Settings are kept in core5/config/prefs.txt on the microSD when there is
 * one (nothing secret in it).
 *
 * UI thread only. */
#include "lvgl/lvgl.h"
#include "app/meshcore_bt.h"
#include "app/meshcore_prefs.h"
#include "app/meshcore_sound.h"
#include "meshcore_screensaver.h"

/* Microsd root (copied, NULL none): prefs read from core5/config/prefs.txt
 * now and written there at each change. */
void meshcore_device_set_storage(const char *root);
const char *meshcore_device_storage(void); /* "" none */
const meshcore_prefs_t *meshcore_device_prefs(void);
/* Sanitized, applied, saved. */
void meshcore_device_set_prefs(const meshcore_prefs_t *prefs);

/* Overlays and timer on that display (once; again after the display
 * changes). */
bool meshcore_device_attach(lv_display_t *display);
void meshcore_device_detach(void);

/* Platform hooks: backlight 0..100 % (NULL: veil); time: automatic (zone
 * POSIX string) or set by hand (hour, minute). */
void meshcore_device_set_backlight_hook(void (*hook)(unsigned int percent));
void meshcore_device_set_time_hook(void (*hook)(bool automatic, const char *posix_zone, int hour, int minute));
/* Interface scale the display was made with (0.9.0; 100 unless the
 * platform says otherwise, the Tab5 at its start). */
void meshcore_device_set_ui_scale(unsigned int percent);
unsigned int meshcore_device_ui_scale(void);
/* Speaker (0.9.0): plays a sound at a volume 0..100; NULL (simulator): mute. */
void meshcore_device_set_sound_hook(bool (*hook)(meshcore_sound_t sound, unsigned int volume));
/* A notification sound, when Sons is on, the volume above 0 and Ne pas
 * déranger off; true when it was handed to the speaker. The test of
 * Options (ESSAYER) passes force: heard even in Ne pas déranger. */
bool meshcore_device_play(meshcore_sound_t sound, bool force);
/* Sounds asked of the speaker since the start (tests). */
unsigned int meshcore_device_sounds(void);
/* Secrets on the microSD (Tab5: map API keys and Wi-Fi passwords, sealed
 * for this Tab5): what the card holds, and reading it again (Options >
 * Outils > Données de la microSD). Without hooks (simulator): nothing. */
typedef struct {
    bool card;              /* the files are used (a card, and a key to seal them) */
    unsigned int keys;      /* map API keys in core5/keys.bin */
    bool keys_readable;     /* by this Tab5's key */
    bool wifi_known;        /* the Wi-Fi file is in use (Wi-Fi started) */
    unsigned int wifi_networks;
    bool wifi_readable;
} meshcore_card_secrets_t;
void meshcore_device_set_card_secrets_hooks(bool (*describe)(meshcore_card_secrets_t *out),
                                            bool (*recover)(meshcore_card_secrets_t *out));
/* False when there is no hook or nothing on the card; out is filled anyway. */
bool meshcore_device_card_secrets(meshcore_card_secrets_t *out);
bool meshcore_device_card_recover(meshcore_card_secrets_t *out);
bool meshcore_device_card_secrets_available(void);

/* A time set by hand (Options > Horloge et heure). */
void meshcore_device_set_time(int hour, int minute);

/* Shared Bluetooth state (simulated unless meshcore_device_set_bt_simulated(false)). */
meshcore_bt_t *meshcore_device_bt(void);

typedef struct {
    bool night;           /* red filter shown */
    unsigned int veil;    /* opacity of the backlight veil, 0 none */
    bool asleep, locked;
    bool dark;              /* asleep with the screen off */
    lv_obj_t *sleep, *lock; /* for tests: touch them to wake / unlock */
    lv_obj_t *saver;        /* the screensaver while shown, else NULL */
} meshcore_device_snapshot_t;
bool meshcore_device_snapshot(meshcore_device_snapshot_t *out);
/* What the screensaver summarizes (the navigation, which has the model);
 * false: unknown. Cleared only by the same context. */
void meshcore_device_set_saver_source(bool (*source)(meshcore_screensaver_info_t *out, void *context), void *context);
void meshcore_device_clear_saver_source(void *context);
/* Tests: go to sleep or lock now. */
void meshcore_device_sleep_now(void);
void meshcore_device_lock_now(void);
#endif
