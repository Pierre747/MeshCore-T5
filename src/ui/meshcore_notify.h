#ifndef MESHCORE_NOTIFY_H
#define MESHCORE_NOTIFY_H
/* "New message" banner, shown over every screen (on the display's top
 * layer) when a conversation receives a message: conversation name, sender
 * and the start of the text, for MESHCORE_NOTIFY_SHOW_MS. Tapping it opens
 * the conversation. Nothing is shown for messages already there when the
 * model is bound (history, start-up), nor for a conversation the user is
 * reading. No animation (Tab5). UI thread.
 * Since 0.8.0 also "new contact": a node heard for the first time
 * (Options > Notifications > Alerte nouveau contact); tapping it opens the
 * node. Neither banner shows with Ne pas déranger. */
#include "lvgl/lvgl.h"
#include "app/meshcore_model.h"
#include <stdbool.h>
#include <stddef.h>

#define MESHCORE_NOTIFY_SHOW_MS 5000U

typedef struct {
    /* Opens a conversation (tap on the banner). */
    void (*open)(void *user, size_t conversation);
    /* True while this conversation is on screen: no banner for it. May be NULL. */
    bool (*reading)(void *user, size_t conversation);
    void *user;
    /* Opens a node (tap on a new-contact banner). May be NULL. */
    void (*open_node)(void *user, const uint8_t key[MESHCORE_MODEL_KEY_PREFIX]);
    /* Opens Options > À propos (tap on a new-version banner, 0.9.0). May be NULL. */
    void (*open_update)(void *user);
} meshcore_notify_ops_t;

/* The banner lives on layer (normally lv_display_get_layer_top()); hidden at
 * first. ops is copied. NULL on allocation failure. Delete it with
 * lv_obj_delete(). */
lv_obj_t *meshcore_notify_create(lv_obj_t *layer, const meshcore_notify_ops_t *ops);
/* Borrowed; messages already in it are taken as seen. NULL unbinds and hides. */
void meshcore_notify_bind_model(lv_obj_t *notify, const meshcore_model_t *model);
/* After a model change: shows the banner when messages came in. */
void meshcore_notify_update(lv_obj_t *notify);
void meshcore_notify_hide(lv_obj_t *notify);
/* "Nouvelle version disponible" (automatic check, 0.9.0): over anything but
 * a message banner, with its sound; nothing in Ne pas déranger. */
void meshcore_notify_show_update(lv_obj_t *notify, const char *version, bool beta);

typedef struct {
    bool visible;
    bool contact;          /* a new-contact banner (else messages) */
    bool update;           /* a new-version banner */
    size_t conversation;   /* of the newest message shown */
    unsigned int count;    /* messages announced by this banner */
    char title[96], text[192];
} meshcore_notify_snapshot_t;
bool meshcore_notify_snapshot(lv_obj_t *notify, meshcore_notify_snapshot_t *out);
#endif
