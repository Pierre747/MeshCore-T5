#include "meshcore_notify.h"
#include "app/meshcore_seen.h"
#include "meshcore_device.h"
#include "meshcore_typography.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    meshcore_notify_ops_t ops;
    const meshcore_model_t *model;
    lv_obj_t *banner, *title, *text;
    lv_timer_t *hide_timer;
    uint32_t last_id;      /* newest received message already announced or seen */
    size_t conversation;
    unsigned int count;
    bool mixed;            /* the banner covers several conversations */
    uint32_t contacts_seen; /* new-contact count already announced or seen */
    bool contact;          /* the banner shows a new contact */
    bool update;           /* the banner shows a new version */
    uint8_t node[MESHCORE_MODEL_KEY_PREFIX];
} notify_t;

static notify_t *state(lv_obj_t *notify) { return notify ? lv_obj_get_user_data(notify) : NULL; }

static void hide(notify_t *n)
{
    if (n->hide_timer != NULL)
        lv_timer_delete(n->hide_timer);
    n->hide_timer = NULL;
    n->count = 0;
    n->mixed = false;
    n->contact = false;
    n->update = false;
    lv_obj_set_hidden(n->banner, true);
}

static void hide_due(lv_timer_t *t)
{
    notify_t *n = lv_timer_get_user_data(t);
    n->hide_timer = NULL; /* one-shot: LVGL deletes it after this call */
    hide(n);
}

static void clicked(lv_event_t *e)
{
    notify_t *n = lv_event_get_user_data(e);
    size_t conversation = n->conversation;
    bool contact = n->contact, update = n->update;
    uint8_t node[MESHCORE_MODEL_KEY_PREFIX];
    memcpy(node, n->node, sizeof(node));
    hide(n);
    if (update) {
        if (n->ops.open_update != NULL)
            n->ops.open_update(n->ops.user);
    } else if (contact) {
        if (n->ops.open_node != NULL)
            n->ops.open_node(n->ops.user, node);
    } else if (n->ops.open != NULL) {
        n->ops.open(n->ops.user, conversation);
    }
}

static void deleted(lv_event_t *e)
{
    notify_t *n = lv_event_get_user_data(e);
    if (n->hide_timer != NULL)
        lv_timer_delete(n->hide_timer);
    lv_obj_set_user_data(n->banner, NULL);
    lv_free(n);
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int32_t width)
{
    lv_obj_t *l = lv_label_create(parent);
    if (l == NULL)
        return NULL;
    lv_label_set_text(l, "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(l, width, lv_font_get_line_height(font)); /* one line, cut with "…" */
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

lv_obj_t *meshcore_notify_create(lv_obj_t *layer, const meshcore_notify_ops_t *ops)
{
    if (layer == NULL)
        return NULL;
    notify_t *n = lv_malloc_zeroed(sizeof(*n));
    if (n == NULL)
        return NULL;
    if (ops != NULL)
        n->ops = *ops;
    lv_display_t *display = lv_obj_get_display(layer);
    bool compact = display != NULL && lv_display_get_horizontal_resolution(display) < 640;
    int32_t width = compact ? 300 : 620, pad = compact ? 8 : 14;
    lv_obj_t *b = lv_obj_create(layer);
    if (b == NULL) {
        lv_free(n);
        return NULL;
    }
    n->banner = b;
    lv_obj_set_user_data(b, n);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, width, LV_SIZE_CONTENT);
    lv_obj_align(b, LV_ALIGN_TOP_MID, 0, compact ? 6 : 60);
    lv_obj_set_style_pad_all(b, pad, 0);
    lv_obj_set_style_pad_row(b, compact ? 2 : 4, 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1B1230), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x3B2368), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xC99AFF), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(b, false);
    lv_obj_set_clickable(b, true);
    lv_obj_set_hidden(b, true);
    int32_t inner = width - 2 * pad - 4;
    n->title = label(b, compact ? meshcore_typography_micro() : meshcore_typography_controls(), 0xE2CCFF, inner);
    n->text = n->title ? label(b, compact ? meshcore_typography_micro() : meshcore_typography_message(), 0xB7A3CF, inner)
                       : NULL;
    if (n->text == NULL || lv_obj_add_event_cb(b, clicked, LV_EVENT_CLICKED, n) == NULL ||
        lv_obj_add_event_cb(b, deleted, LV_EVENT_DELETE, n) == NULL) {
        lv_obj_set_user_data(b, NULL);
        lv_obj_delete(b); /* the delete callback may not be attached: free here */
        lv_free(n);
        return NULL;
    }
    return b;
}

/* Newest received message id over the model (0 when none). */
static uint32_t newest_received(const meshcore_model_t *model)
{
    uint32_t newest = 0;
    size_t conversations = meshcore_model_conversation_count(model);
    for (size_t c = 0; c < conversations; ++c) {
        const meshcore_conversation_t *conv = meshcore_model_conversation(model, c);
        for (size_t i = 0; conv != NULL && i < conv->count; ++i) {
            const meshcore_message_t *m = meshcore_model_message(model, c, i);
            if (m != NULL && m->status == MESHCORE_MESSAGE_RECEIVED && m->id > newest)
                newest = m->id;
        }
    }
    return newest;
}

void meshcore_notify_bind_model(lv_obj_t *notify, const meshcore_model_t *model)
{
    notify_t *n = state(notify);
    if (n == NULL)
        return;
    n->model = model;
    n->last_id = model != NULL ? newest_received(model) : 0;
    n->contacts_seen = meshcore_model_new_contact_count(model);
    hide(n);
}

void meshcore_notify_hide(lv_obj_t *notify)
{
    notify_t *n = state(notify);
    if (n != NULL)
        hide(n);
}

static void show(notify_t *n)
{
    lv_obj_set_hidden(n->banner, false);
    lv_obj_move_foreground(n->banner);
    if (n->hide_timer != NULL)
        lv_timer_reset(n->hide_timer);
    else {
        n->hide_timer = lv_timer_create(hide_due, MESHCORE_NOTIFY_SHOW_MS, n);
        if (n->hide_timer != NULL)
            lv_timer_set_repeat_count(n->hide_timer, 1);
    }
}

static const char *kind_text(meshcore_node_type_t t)
{
    switch (t) {
    case MESHCORE_NODE_CHAT: return "Compagnon";
    case MESHCORE_NODE_REPEATER: return "Répéteur";
    case MESHCORE_NODE_ROOM: return "Room";
    case MESHCORE_NODE_SENSOR: return "Capteur";
    default: return "Nœud";
    }
}

/* A node heard for the first time (0.8.0). Messages win: a message banner
 * on screen is not replaced. */
static void new_contact(notify_t *n)
{
    uint32_t count = meshcore_model_new_contact_count(n->model);
    if (count < n->contacts_seen) /* data cleared: start again from here */
        n->contacts_seen = count;
    if (count == n->contacts_seen)
        return;
    n->contacts_seen = count;
    const meshcore_prefs_t *p = meshcore_device_prefs();
    const uint8_t *key = meshcore_model_last_new_contact(n->model);
    const meshcore_node_t *node = key ? meshcore_model_find_node(n->model, key) : NULL;
    /* Announced once per node, restarts included (0.8.2): a node the radio
     * does not keep (not added) comes back as "new" after each start. */
    if (node == NULL || meshcore_seen_check_and_add(node->key))
        return;
    if (!p->new_contact_alert || p->dnd || (!lv_obj_is_hidden(n->banner) && !n->contact && !n->update))
        return;
    char title[96], text[96];
    snprintf(title, sizeof(title), "Nouveau contact • %s", node->name[0] ? node->name : "sans nom");
    snprintf(text, sizeof(text), "%s entendu pour la première fois%s", kind_text(node->type),
             node->pending ? " (pas encore dans les contacts de la radio)" : "");
    lv_label_set_text(n->title, title);
    lv_label_set_text(n->text, text);
    n->contact = true;
    n->update = false;
    n->count = 0;
    memcpy(n->node, node->key, sizeof(n->node));
    show(n);
    meshcore_device_play(MESHCORE_SOUND_CONTACT, false); /* 0.9.0: heard with its banner */
}

void meshcore_notify_update(lv_obj_t *notify)
{
    notify_t *n = state(notify);
    if (n == NULL || n->model == NULL)
        return;
    new_contact(n);
    const meshcore_model_t *model = n->model;
    uint32_t newest = newest_received(model);
    if (newest < n->last_id) /* data cleared or reloaded: start again from here */
        n->last_id = newest;
    if (newest == n->last_id)
        return;
    /* What came in since the last look: how many, where, the newest one. */
    unsigned int fresh = 0;
    bool one_place = true;
    size_t where = 0, first_place = 0;
    const meshcore_message_t *latest = NULL;
    size_t conversations = meshcore_model_conversation_count(model);
    for (size_t c = 0; c < conversations; ++c) {
        const meshcore_conversation_t *conv = meshcore_model_conversation(model, c);
        for (size_t i = 0; conv != NULL && i < conv->count; ++i) {
            const meshcore_message_t *m = meshcore_model_message(model, c, i);
            if (m == NULL || m->status != MESHCORE_MESSAGE_RECEIVED || m->id <= n->last_id)
                continue;
            if (fresh == 0)
                first_place = c;
            else if (c != first_place)
                one_place = false;
            if (latest == NULL || m->id > latest->id) {
                latest = m;
                where = c;
            }
            ++fresh;
        }
    }
    n->last_id = newest;
    if (latest == NULL)
        return;
    if (n->ops.reading != NULL && n->ops.reading(n->ops.user, where))
        return; /* the user is reading it */
    if (meshcore_device_prefs()->dnd)
        return; /* Ne pas déranger: the messages wait in Messages, unread */
    /* Messages still on a banner shown for the same place add up. */
    bool same = !lv_obj_is_hidden(n->banner) && !n->contact && !n->update;
    unsigned int total = fresh + (same ? n->count : 0);
    bool together = one_place && !(same && (n->mixed || n->conversation != where));
    const meshcore_conversation_t *conv = meshcore_model_conversation(model, where);
    char title[96], text[MESHCORE_MODEL_NAME_SIZE + MESHCORE_MODEL_TEXT_SIZE + 4];
    if (total == 1)
        snprintf(title, sizeof(title), "Nouveau message • %s", conv->name);
    else if (together)
        snprintf(title, sizeof(title), "%u nouveaux messages • %s", total, conv->name);
    else
        snprintf(title, sizeof(title), "%u nouveaux messages • dernier : %s", total, conv->name);
    if (conv->type != MESHCORE_CONVERSATION_DIRECT && latest->sender[0] != '\0')
        snprintf(text, sizeof(text), "%s : %s", latest->sender, latest->text);
    else
        snprintf(text, sizeof(text), "%s", latest->text);
    for (char *p = text; *p != '\0'; ++p) /* one line: no line breaks */
        if (*p == '\n' || *p == '\r' || *p == '\t')
            *p = ' ';
    lv_label_set_text(n->title, title);
    lv_label_set_text(n->text, text);
    n->conversation = where;
    n->count = total;
    n->mixed = !together;
    n->contact = false;
    n->update = false;
    show(n);
    meshcore_device_play(MESHCORE_SOUND_MESSAGE, false); /* 0.9.0: one chime per banner update */
}

void meshcore_notify_show_update(lv_obj_t *notify, const char *version, bool beta)
{
    notify_t *n = state(notify);
    if (n == NULL || version == NULL || meshcore_device_prefs()->dnd ||
        (!lv_obj_is_hidden(n->banner) && !n->contact && !n->update))
        return; /* Ne pas déranger, or a message banner on screen */
    char title[96];
    snprintf(title, sizeof(title), "Nouvelle version disponible • CORE5 %s%s", version, beta ? " (bêta)" : "");
    lv_label_set_text(n->title, title);
    lv_label_set_text(n->text, "Touche pour les détails ; elle s’installe par USB avec le paquet de flash.");
    n->contact = false;
    n->update = true;
    n->count = 0;
    show(n);
    meshcore_device_play(MESHCORE_SOUND_UPDATE, false);
}

bool meshcore_notify_snapshot(lv_obj_t *notify, meshcore_notify_snapshot_t *out)
{
    notify_t *n = state(notify);
    if (n == NULL || out == NULL)
        return false;
    memset(out, 0, sizeof(*out));
    out->visible = !lv_obj_is_hidden(n->banner);
    out->contact = n->contact;
    out->update = n->update;
    out->conversation = n->conversation;
    out->count = n->count;
    snprintf(out->title, sizeof(out->title), "%s", lv_label_get_text(n->title));
    snprintf(out->text, sizeof(out->text), "%s", lv_label_get_text(n->text));
    return true;
}
