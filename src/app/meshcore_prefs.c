#include "meshcore_prefs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const unsigned int sleep_steps[] = {0, 30, 60, 120, 300, 600};
static const unsigned int lock_steps[] = {0, 60, 300, 900};
static const unsigned int screen_off_steps[] = {0, 60, 300, 600, 1800, 3600};

static const meshcore_timezone_t zones[] = {
    {"Europe/Paris", "Paris, Bruxelles, Berlin (CET/CEST)", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/London", "Londres, Dublin (GMT/BST)", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Europe/Lisbon", "Lisbonne, Canaries (WET/WEST)", "WET0WEST,M3.5.0/1,M10.5.0"},
    {"UTC", "UTC (temps universel)", "UTC0"},
    {"America/Toronto", "Montréal, New York (EST/EDT)", "EST5EDT,M3.2.0,M11.1.0"},
    {"America/Martinique", "Martinique, Guadeloupe (AST)", "AST4"},
    {"America/Cayenne", "Guyane (UTC−3)", "<-03>3"},
    {"Indian/Reunion", "La Réunion (UTC+4)", "<+04>-4"},
    {"Pacific/Noumea", "Nouméa (UTC+11)", "<+11>-11"},
    {"Pacific/Tahiti", "Tahiti (UTC−10)", "<-10>10"},
};

void meshcore_prefs_defaults(meshcore_prefs_t *p)
{
    if (p == NULL)
        return;
    memset(p, 0, sizeof(*p));
    p->theme = MESHCORE_THEME_VIOLET;
    p->sound = true;
    p->volume = 60;
    p->touch_sound = false;
    p->layout = MESHCORE_LAYOUT_AZERTY;
    p->language = MESHCORE_LANGUAGE_FR;
    p->clock_24h = true;
    p->timezone = 0;
    p->time_auto = true;
    p->backlight = 80;
    p->sleep_s = 0; /* never by default: the user chooses (tests and demos stay awake) */
    p->lock_s = 0;
    p->bluetooth = false;
    p->update_check = true;
    p->update_beta = false;
    p->dnd = false;
    p->advert_every_min = 0;
    p->advert_position = MESHCORE_ADVERT_POSITION_NONE; /* nothing given away unless asked */
    p->new_contact_alert = true;
    p->screensaver = true;
    p->screen_off_s = 600;
    p->ui_scale = 100;
}

static unsigned int step(const unsigned int *steps, size_t n, unsigned int value, int dir)
{
    size_t at = 0;
    unsigned int best = (unsigned int)-1;
    for (size_t i = 0; i < n; ++i) { /* nearest allowed value */
        unsigned int d = value > steps[i] ? value - steps[i] : steps[i] - value;
        if (d < best) {
            best = d;
            at = i;
        }
    }
    if (dir > 0 && at + 1 < n)
        ++at;
    else if (dir < 0 && at > 0)
        --at;
    return steps[at];
}

unsigned int meshcore_prefs_sleep_step(unsigned int s, int dir)
{
    return step(sleep_steps, sizeof(sleep_steps) / sizeof(sleep_steps[0]), s, dir);
}

unsigned int meshcore_prefs_lock_step(unsigned int s, int dir)
{
    return step(lock_steps, sizeof(lock_steps) / sizeof(lock_steps[0]), s, dir);
}

unsigned int meshcore_prefs_screen_off_step(unsigned int s, int dir)
{
    return step(screen_off_steps, sizeof(screen_off_steps) / sizeof(screen_off_steps[0]), s, dir);
}

void meshcore_prefs_duration_text(unsigned int s, char *out, size_t size)
{
    if (out == NULL || size == 0)
        return;
    if (s == 0)
        snprintf(out, size, "jamais");
    else if (s < 60)
        snprintf(out, size, "%u s", s);
    else
        snprintf(out, size, "%u min", s / 60);
}

void meshcore_prefs_sanitize(meshcore_prefs_t *p)
{
    if (p == NULL)
        return;
    if ((unsigned int)p->theme >= MESHCORE_THEME_COUNT)
        p->theme = MESHCORE_THEME_VIOLET;
    if ((unsigned int)p->layout >= MESHCORE_LAYOUT_COUNT)
        p->layout = MESHCORE_LAYOUT_AZERTY;
    if ((unsigned int)p->language >= MESHCORE_LANGUAGE_COUNT)
        p->language = MESHCORE_LANGUAGE_FR;
    if (p->volume > 100)
        p->volume = 100;
    p->volume = (p->volume + 5) / 10 * 10;
    if (p->timezone >= sizeof(zones) / sizeof(zones[0]))
        p->timezone = 0;
    if (p->backlight < 10)
        p->backlight = 10;
    if (p->backlight > 100)
        p->backlight = 100;
    p->backlight = (p->backlight + 2) / 5 * 5;
    p->sleep_s = meshcore_prefs_sleep_step(p->sleep_s, 0);
    p->lock_s = meshcore_prefs_lock_step(p->lock_s, 0);
    p->screen_off_s = meshcore_prefs_screen_off_step(p->screen_off_s, 0);
    if (p->ui_scale != 100 && p->ui_scale != 125)
        p->ui_scale = 100;
    p->advert_every_min = meshcore_prefs_advert_step(p->advert_every_min, 0);
    if ((unsigned int)p->advert_position >= MESHCORE_ADVERT_POSITION_COUNT)
        p->advert_position = MESHCORE_ADVERT_POSITION_NONE;
}

static const unsigned int advert_steps[] = {0, 60, 180, 360, 720, 1440};

unsigned int meshcore_prefs_advert_step(unsigned int minutes, int dir)
{
    size_t n = sizeof(advert_steps) / sizeof(advert_steps[0]), best = 0;
    for (size_t i = 0; i < n; ++i) /* nearest allowed value */
        if ((minutes > advert_steps[i] ? minutes - advert_steps[i] : advert_steps[i] - minutes) <
            (minutes > advert_steps[best] ? minutes - advert_steps[best] : advert_steps[best] - minutes))
            best = i;
    if (dir > 0 && best + 1 < n)
        ++best;
    else if (dir < 0 && best > 0)
        --best;
    return advert_steps[best];
}

size_t meshcore_prefs_timezone_count(void) { return sizeof(zones) / sizeof(zones[0]); }

const meshcore_timezone_t *meshcore_prefs_timezone(size_t i)
{
    return i < sizeof(zones) / sizeof(zones[0]) ? &zones[i] : NULL;
}

static const char *const layouts[] = {"AZERTY", "QWERTY", "QWERTZ"};
static const char *const languages[] = {"Français", "English"};
static const char *const themes[] = {"Violet", "Vision nocturne"};
static const char *const theme_ids[] = {"violet", "night"};
static const char *const language_ids[] = {"fr", "en"};
static const char *const layout_ids[] = {"azerty", "qwerty", "qwertz"};
static const char *const position_ids[] = {"none", "approx", "exact"};

const char *meshcore_prefs_layout_name(meshcore_layout_t l) { return (unsigned int)l < 3 ? layouts[l] : "?"; }
const char *meshcore_prefs_language_name(meshcore_language_t l) { return (unsigned int)l < 2 ? languages[l] : "?"; }
const char *meshcore_prefs_theme_name(meshcore_theme_t t) { return (unsigned int)t < 2 ? themes[t] : "?"; }

size_t meshcore_prefs_write(const meshcore_prefs_t *p, char *out, size_t size)
{
    if (p == NULL || out == NULL || size == 0)
        return 0;
    meshcore_prefs_t c = *p;
    meshcore_prefs_sanitize(&c);
    const meshcore_timezone_t *z = meshcore_prefs_timezone(c.timezone);
    int n = snprintf(out, size,
                     "theme=%s\nsound=%d\nvolume=%u\ntouch_sound=%d\nkeyboard=%s\nlanguage=%s\nclock_24h=%d\n"
                     "timezone=%s\ntime_auto=%d\nbacklight=%u\nsleep=%u\nlock=%u\nbluetooth=%d\nupdate_check=%d\n"
                     "update_beta=%d\ndnd=%d\nadvert_every=%u\nadvert_position=%s\nnew_contact_alert=%d\nscreensaver=%d\n"
                     "screen_off=%u\nui_scale=%u\n",
                     theme_ids[c.theme], c.sound, c.volume, c.touch_sound, layout_ids[c.layout], language_ids[c.language],
                     c.clock_24h, z->id, c.time_auto, c.backlight, c.sleep_s, c.lock_s, c.bluetooth, c.update_check,
                     c.update_beta, c.dnd, c.advert_every_min, position_ids[c.advert_position],
                     c.new_contact_alert, c.screensaver, c.screen_off_s, c.ui_scale);
    if (n < 0 || (size_t)n >= size) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

static int pick(const char *value, const char *const *ids, int count)
{
    for (int i = 0; i < count; ++i)
        if (strcmp(value, ids[i]) == 0)
            return i;
    return -1;
}

/* "0"/"1" only. */
static bool flag(const char *value, bool *out)
{
    if (strcmp(value, "0") != 0 && strcmp(value, "1") != 0)
        return false;
    *out = value[0] == '1';
    return true;
}

static bool number(const char *value, unsigned int max, unsigned int *out)
{
    if (value[0] < '0' || value[0] > '9' || strlen(value) > 6)
        return false;
    char *end = NULL;
    unsigned long v = strtoul(value, &end, 10);
    if (*end != '\0' || v > max)
        return false;
    *out = (unsigned int)v;
    return true;
}

unsigned int meshcore_prefs_read(meshcore_prefs_t *p, const char *text)
{
    if (p == NULL || text == NULL)
        return 0;
    unsigned int taken = 0;
    while (*text != '\0') {
        const char *eol = strchr(text, '\n');
        size_t len = eol ? (size_t)(eol - text) : strlen(text);
        char line[128];
        if (len < sizeof(line)) {
            memcpy(line, text, len);
            line[len] = '\0';
            if (len > 0 && line[len - 1] == '\r')
                line[len - 1] = '\0';
            char *eq = line[0] != '#' ? strchr(line, '=') : NULL;
            if (eq != NULL) {
                *eq = '\0';
                const char *k = line, *v = eq + 1;
                int i;
                unsigned int u;
                bool b, ok = true;
                if (strcmp(k, "theme") == 0 && (i = pick(v, theme_ids, 2)) >= 0)
                    p->theme = (meshcore_theme_t)i;
                else if (strcmp(k, "keyboard") == 0 && (i = pick(v, layout_ids, 3)) >= 0)
                    p->layout = (meshcore_layout_t)i;
                else if (strcmp(k, "language") == 0 && (i = pick(v, language_ids, 2)) >= 0)
                    p->language = (meshcore_language_t)i;
                else if (strcmp(k, "sound") == 0 && flag(v, &b))
                    p->sound = b;
                else if (strcmp(k, "touch_sound") == 0 && flag(v, &b))
                    p->touch_sound = b;
                else if (strcmp(k, "clock_24h") == 0 && flag(v, &b))
                    p->clock_24h = b;
                else if (strcmp(k, "time_auto") == 0 && flag(v, &b))
                    p->time_auto = b;
                else if (strcmp(k, "bluetooth") == 0 && flag(v, &b))
                    p->bluetooth = b;
                else if (strcmp(k, "update_check") == 0 && flag(v, &b))
                    p->update_check = b;
                else if (strcmp(k, "update_beta") == 0 && flag(v, &b))
                    p->update_beta = b;
                else if (strcmp(k, "dnd") == 0 && flag(v, &b))
                    p->dnd = b;
                else if (strcmp(k, "new_contact_alert") == 0 && flag(v, &b))
                    p->new_contact_alert = b;
                else if (strcmp(k, "screensaver") == 0 && flag(v, &b))
                    p->screensaver = b;
                else if (strcmp(k, "screen_off") == 0 && number(v, 3600, &u))
                    p->screen_off_s = u;
                else if (strcmp(k, "ui_scale") == 0 && number(v, 125, &u) && (u == 100 || u == 125))
                    p->ui_scale = u;
                else if (strcmp(k, "advert_every") == 0 && number(v, 1440, &u))
                    p->advert_every_min = meshcore_prefs_advert_step(u, 0);
                else if (strcmp(k, "advert_position") == 0 && (i = pick(v, position_ids, 3)) >= 0)
                    p->advert_position = (meshcore_advert_position_t)i;
                else if (strcmp(k, "volume") == 0 && number(v, 100, &u))
                    p->volume = u;
                else if (strcmp(k, "backlight") == 0 && number(v, 100, &u))
                    p->backlight = u;
                else if (strcmp(k, "sleep") == 0 && number(v, 3600, &u))
                    p->sleep_s = u;
                else if (strcmp(k, "lock") == 0 && number(v, 3600, &u))
                    p->lock_s = u;
                else if (strcmp(k, "timezone") == 0) {
                    ok = false;
                    for (size_t z = 0; z < sizeof(zones) / sizeof(zones[0]); ++z)
                        if (strcmp(v, zones[z].id) == 0) {
                            p->timezone = (unsigned int)z;
                            ok = true;
                        }
                } else
                    ok = false;
                if (ok)
                    ++taken;
            }
        }
        text += len;
        if (*text == '\n')
            ++text;
    }
    meshcore_prefs_sanitize(p);
    return taken;
}
