#ifndef MESHCORE_PREFS_H
#define MESHCORE_PREFS_H
/* Device preferences of Options (Affichage et verrouillage, Système, Mise
 * à jour) that belong to CORE5 itself, not to the radio: theme, sound,
 * on-screen keyboard, language, clock, backlight, sleep and lock,
 * Bluetooth, update checks. No LVGL.
 *
 * Kept as "key=value" lines (meshcore_prefs_write / _read): the file of the
 * microSD (core5/config/prefs.txt) and the backups use the same text.
 * Nothing secret is ever in it. Unknown keys and bad values are ignored,
 * so an older or newer file never breaks anything. */
#include <stdbool.h>
#include <stddef.h>

typedef enum { MESHCORE_THEME_VIOLET = 0, MESHCORE_THEME_NIGHT, MESHCORE_THEME_COUNT } meshcore_theme_t;
typedef enum {
    MESHCORE_LAYOUT_AZERTY = 0,
    MESHCORE_LAYOUT_QWERTY,
    MESHCORE_LAYOUT_QWERTZ,
    MESHCORE_LAYOUT_COUNT
} meshcore_layout_t;
typedef enum { MESHCORE_LANGUAGE_FR = 0, MESHCORE_LANGUAGE_EN, MESHCORE_LANGUAGE_COUNT } meshcore_language_t;

/* Position put in this node's adverts: none, rounded to 0.01 degree
 * (about 1 km), or as the GPS / the fixed position gives it. */
typedef enum {
    MESHCORE_ADVERT_POSITION_NONE,
    MESHCORE_ADVERT_POSITION_APPROX,
    MESHCORE_ADVERT_POSITION_EXACT,
    MESHCORE_ADVERT_POSITION_COUNT
} meshcore_advert_position_t;

typedef struct {
    meshcore_theme_t theme;
    bool sound;              /* sounds on */
    unsigned int volume;     /* 0..100 in steps of 10 */
    bool touch_sound;        /* a click on each touch */
    meshcore_layout_t layout; /* CORE5 keyboard and Bluetooth keyboards */
    meshcore_language_t language;
    bool clock_24h;
    unsigned int timezone;   /* index in meshcore_prefs_timezone() */
    bool time_auto;          /* time from the network (NTP) or the mesh */
    unsigned int backlight;  /* 10..100 % in steps of 5 */
    unsigned int sleep_s;    /* screen off after that long untouched, 0 never */
    unsigned int lock_s;     /* lock screen after that long untouched, 0 never */
    bool bluetooth;
    bool update_check;       /* look for new versions (GitHub Releases) */
    bool update_beta;        /* pre-releases too */
    bool dnd;                /* Ne pas déranger: no new-message banner (0.7.0) */
    /* MeshCore options (0.8.0) */
    unsigned int advert_every_min; /* automatic advert (flood), 0 off: 0, 60, 180, 360, 720, 1440 */
    meshcore_advert_position_t advert_position; /* position in adverts */
    bool new_contact_alert;  /* banner when a node is heard for the first time */
    /* Screensaver (0.8.2): asleep, the time, the date and a summary at a
     * low backlight, then the screen off after screen_off_s more (0 never);
     * without it, asleep is the screen off at once. */
    bool screensaver;
    /* Interface scale (0.9.0): 100, or 125 % (the Tab5 draws 1024 x 576
     * and its PPA enlarges it); applied at the next start. */
    unsigned int ui_scale;
    unsigned int screen_off_s; /* 0, 60, 300, 600, 1800, 3600 */
} meshcore_prefs_t;

/* Allowed automatic advert periods, value -> next one (as sleep_step). */
unsigned int meshcore_prefs_advert_step(unsigned int minutes, int dir);

void meshcore_prefs_defaults(meshcore_prefs_t *prefs);
/* Every field back to an allowed value. */
void meshcore_prefs_sanitize(meshcore_prefs_t *prefs);

/* Allowed steps; value -> next one in direction dir (−1, +1), the same at
 * a limit; dir 0 snaps to the nearest allowed value. */
unsigned int meshcore_prefs_sleep_step(unsigned int seconds, int dir); /* 0, 30, 60, 120, 300, 600 */
unsigned int meshcore_prefs_lock_step(unsigned int seconds, int dir);  /* 0, 60, 300, 900 */
unsigned int meshcore_prefs_screen_off_step(unsigned int seconds, int dir); /* 0, 60, 300, 600, 1800, 3600 */
/* "jamais", "30 s", "2 min". */
void meshcore_prefs_duration_text(unsigned int seconds, char *out, size_t size);

typedef struct {
    const char *id;    /* "Europe/Paris" */
    const char *label; /* "Paris, Bruxelles (CET/CEST)" */
    const char *posix; /* TZ string for setenv("TZ") */
} meshcore_timezone_t;
size_t meshcore_prefs_timezone_count(void);
const meshcore_timezone_t *meshcore_prefs_timezone(size_t index);
/* "AZERTY", "QWERTY", "QWERTZ"; "Français", "English"; "Violet", "Vision nocturne". */
const char *meshcore_prefs_layout_name(meshcore_layout_t layout);
const char *meshcore_prefs_language_name(meshcore_language_t language);
const char *meshcore_prefs_theme_name(meshcore_theme_t theme);

/* "theme=violet\n..." into out; the length, or 0 when it does not fit. */
size_t meshcore_prefs_write(const meshcore_prefs_t *prefs, char *out, size_t size);
/* Applies the lines of text it knows over prefs (sanitized after); the
 * number of lines taken. */
unsigned int meshcore_prefs_read(meshcore_prefs_t *prefs, const char *text);
#endif
