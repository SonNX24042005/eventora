#ifndef EVENTORA_UI_H
#define EVENTORA_UI_H

#include "channel.h"
#include "window.h"

typedef enum { IDLE, LOGIN, REGISTER, LOGOUT, LIST, DETAIL, CREATE, UPDATE, DELETE_EVENT } action_t;

typedef struct {
    ui_channel_t channel;
    action_t pending;
    int page, remaining;
    gint64 total;
    bool registering, friends, refresh, confirm_delete;
    GtkWidget *stack, *login, *dashboard, *editor;
    GtkWidget *username, *password, *name, *name_box, *submit, *toggle, *welcome, *login_info;
    GtkWidget *nav_events, *nav_friends, *identity, *heading, *counter, *info;
    GtkWidget *search, *scope, *finished, *previous, *next, *pager, *list, *scroll, *add;
    GtkWidget *editor_title, *title, *location, *start, *end, *description, *capacity;
    GtkWidget *privacy, *save, *remove, *editor_info, *editor_fields;
    char *event_id;
} ui_t;

GtkWidget *ui_box(GtkOrientation orientation, int spacing, const char *style);
GtkWidget *ui_label(const char *text, const char *style);
GtkWidget *ui_button(const char *text, const char *name, const char *style, GCallback cb, ui_t *ui);
GtkWidget *ui_entry(const char *name, int max);
GtkWidget *ui_field(GtkWidget *box, const char *name, GtkWidget *input);
void ui_notice(GtkWidget *label, const char *text, bool error);
void ui_send(ui_t *ui, action_t action, const char *command, const char *const fields[]);
void ui_open_events(ui_t *ui);
void ui_show_list(ui_t *ui, bool reset);
GtkWidget *ui_build_dashboard(ui_t *ui);
void ui_list_header(ui_t *ui, const eventora_frame_t *frame);
void ui_list_item(ui_t *ui, const eventora_frame_t *frame);
void ui_clear_list(ui_t *ui);
GtkWidget *ui_build_editor(ui_t *ui);
void ui_edit(ui_t *ui, const eventora_frame_t *event);

static inline const char *value(const eventora_frame_t *frame, const char *key) {
    const eventora_field_t *field = eventora_frame_find_field(frame, key);
    return field ? field->value : "";
}

static inline void append(GtkWidget *parent, GtkWidget *child) {
    gtk_box_append(GTK_BOX(parent), child);
}

static inline const char *text(GtkWidget *widget) {
    return gtk_editable_get_text(GTK_EDITABLE(widget));
}

#endif
