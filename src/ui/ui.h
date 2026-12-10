#ifndef EVENTORA_UI_H
#define EVENTORA_UI_H

#include "channel.h"
#include "window.h"

typedef enum {
    IDLE, LOGIN, REGISTER, LOGOUT, LIST, DETAIL, COUNTS, CREATE, UPDATE, DELETE_EVENT,
    PROFILE, SAVE_PROFILE, PASSWORD, BEFRIEND, UNFRIEND, FRIEND_ACCEPT, FRIEND_REJECT,
    INVITE, JOIN, ACCEPT_INVITE, DECLINE_INVITE, APPROVE, DENY
} action_t;

typedef enum { EVENTS, FRIENDS, MEMBERS, ALERTS } section_t;
typedef enum { ACCEPTED_TAB, PENDING_TAB, INVITED_TAB, PICKER_TAB } member_tab_t;
typedef enum { ALL_FRIENDS, ONLINE, INCOMING, OUTGOING } friend_tab_t;

typedef struct {
    ui_channel_t channel;
    action_t pending;
    int page, remaining;
    gint64 total;
    bool registering, refresh, confirm_delete, changing, owner, can_invite, ended, confirm_remove;
    section_t section, origin;
    member_tab_t member_tab;
    int origin_page;
    guint unread, banner_timer;
    GtkWidget *stack, *login, *dashboard, *editor;
    GtkWidget *username, *password, *name, *name_box, *submit, *toggle, *welcome, *login_info;
    GtkWidget *nav_events, *nav_friends, *identity, *heading, *counter, *info;
    GtkWidget *search, *scope, *finished, *previous, *next, *pager, *list, *scroll, *add;
    GtkWidget *editor_title, *title, *location, *start, *end, *description, *capacity;
    GtkWidget *privacy, *save, *remove, *editor_info, *editor_fields;
    GtkWidget *email, *email_box, *nav_profile, *nav_alerts, *unread_label, *filters, *footer, *dates, *date_toggle, *find;
    GtkWidget *lookup, *lookup_name, *add_friend, *friend_filter, *from, *until;
    GtkWidget *members_back, *tabs, *member_tabs[4], *picker, *members, *invite, *waiting_button;
    GtkWidget *summary, *event_detail, *join, *join_note, *accept, *decline;
    GtkWidget *profile, *profile_info, *profile_content, *profile_name, *profile_email, *bio;
    GtkWidget *friend_note, *old_password, *new_password, *repeat_password;
    GtkWidget *banner, *banner_text, *feed, *feed_scroll, *feed_empty;
    char *event_id, *event_title, *profile_id;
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

void ui_navigate(ui_t *ui, section_t section, guint filter);
void ui_members(ui_t *ui, member_tab_t tab);
void ui_event_summary(ui_t *ui, const eventora_frame_t *event);
void ui_event_detail(ui_t *ui, const char *id);
bool ui_parse_time(GtkWidget *input, char out[32]);
GtkWidget *ui_compact(const char *label, const char *style, int width);
GtkWidget *ui_person(ui_t *ui, const eventora_frame_t *item);
GtkWidget *ui_build_profile(ui_t *ui);
void ui_get_profile(GtkWidget *button, ui_t *ui);
void ui_profile(ui_t *ui, const eventora_frame_t *frame);
void ui_clear_profile(ui_t *ui);
void ui_reset_alerts(ui_t *ui);
void ui_read_alerts(ui_t *ui);
void ui_login_alerts(ui_t *ui, const eventora_frame_t *frame);
void ui_push(ui_t *ui, const eventora_frame_t *frame);
GtkWidget *ui_build_banner(ui_t *ui);
GtkWidget *ui_build_feed(ui_t *ui);

static inline GtkWidget *ui_view(ui_t *ui) {
    return gtk_stack_get_visible_child(GTK_STACK(ui->stack));
}

static inline void ui_clear_box(GtkWidget *box) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(box))) gtk_box_remove(GTK_BOX(box), child);
}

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
