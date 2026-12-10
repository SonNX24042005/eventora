#include "ui.h"

#define FEED_LIMIT 50

static gboolean hide_banner(gpointer data) {
    ui_t *ui = data;
    ui->banner_timer = 0;
    gtk_revealer_set_reveal_child(GTK_REVEALER(ui->banner), FALSE);
    return G_SOURCE_REMOVE;
}

static void dismiss(GtkWidget *button, ui_t *ui) {
    (void)button;
    if (ui->banner_timer) g_source_remove(ui->banner_timer);
    hide_banner(ui);
}

GtkWidget *ui_build_banner(ui_t *ui) {
    GtkWidget *box = ui_box(GTK_ORIENTATION_HORIZONTAL, 12, "banner");
    append(box, gtk_image_new_from_icon_name("preferences-system-notifications-symbolic"));
    ui->banner_text = ui_compact("", NULL, 75);
    gtk_widget_set_hexpand(ui->banner_text, TRUE);
    append(box, ui->banner_text);
    GtkWidget *close = ui_button(NULL, "dismiss", "link", G_CALLBACK(dismiss), ui);
    gtk_button_set_icon_name(GTK_BUTTON(close), "window-close-symbolic");
    gtk_widget_set_tooltip_text(close, "Đóng thông báo");
    append(box, close);
    ui->banner = gtk_revealer_new();
    gtk_revealer_set_child(GTK_REVEALER(ui->banner), box);
    return ui->banner;
}

GtkWidget *ui_build_feed(ui_t *ui) {
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    GtkWidget *content = ui_box(GTK_ORIENTATION_VERTICAL, 14, NULL);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), content);
    append(content, ui_label("Hoạt động gần đây trong phiên đăng nhập này", "muted"));
    ui->feed_empty = ui_label("Bạn chưa có thông báo nào.", "strong");
    gtk_widget_set_halign(ui->feed_empty, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(ui->feed_empty, 70);
    append(content, ui->feed_empty);
    ui->feed = ui_box(GTK_ORIENTATION_VERTICAL, 10, NULL);
    append(content, ui->feed);
    return scroll;
}

void ui_read_alerts(ui_t *ui) {
    ui->unread = 0;
    gtk_widget_set_visible(ui->unread_label, FALSE);
    dismiss(NULL, ui);
}

void ui_reset_alerts(ui_t *ui) {
    ui_read_alerts(ui);
    ui_clear_box(ui->feed);
    gtk_widget_set_visible(ui->feed_empty, TRUE);
    gtk_label_set_text(GTK_LABEL(ui->banner_text), "");
    gtk_widget_set_tooltip_text(ui->banner_text, NULL);
}

static void open_alert(GtkWidget *button, ui_t *ui) {
    int code = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "code"));
    const char *id = g_object_get_data(G_OBJECT(button), "event-id");
    if (code < 110) ui_navigate(ui, FRIENDS, code == 101 ? INCOMING : ALL_FRIENDS);
    else if (id) ui_event_detail(ui, id);
    else ui_navigate(ui, EVENTS, code == 110 ? 3 : code == 111 ? 1 : 0);
}

static void add_alert(ui_t *ui, int code, const char *message, const char *id, bool banner) {
    GtkWidget *button = ui_button(NULL, "open-alert", "card", G_CALLBACK(open_alert), ui);
    g_object_set_data(G_OBJECT(button), "code", GINT_TO_POINTER(code));
    g_object_set_data_full(G_OBJECT(button), "event-id", g_strdup(id), g_free);
    GtkWidget *row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
    gtk_button_set_child(GTK_BUTTON(button), row);
    GtkWidget *icon = gtk_image_new_from_icon_name(code < 110 ? "system-users-symbolic" : "x-office-calendar-symbolic");
    gtk_widget_add_css_class(icon, "state");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 22);
    append(row, icon);
    GtkWidget *label = ui_label(message, NULL);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 60);
    gtk_widget_set_hexpand(label, TRUE);
    append(row, label);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree char *when = g_date_time_format(now, "%H:%M");
    append(row, ui_label(when, "muted"));
    append(row, gtk_image_new_from_icon_name("go-next-symbolic"));
    gtk_box_prepend(GTK_BOX(ui->feed), button);
    gtk_widget_set_visible(ui->feed_empty, FALSE);
    GtkWidget *child = button;
    for (int i = 0; child && i < FEED_LIMIT; ++i) child = gtk_widget_get_next_sibling(child);
    if (child) gtk_box_remove(GTK_BOX(ui->feed), child);
    if (ui_view(ui) == ui->dashboard && ui->section == ALERTS) return;
    if (ui->unread < FEED_LIMIT) ++ui->unread;
    g_autofree char *unread = g_strdup_printf("%u", ui->unread);
    gtk_label_set_text(GTK_LABEL(ui->unread_label), unread);
    gtk_widget_set_visible(ui->unread_label, TRUE);
    if (banner) {
        gtk_label_set_text(GTK_LABEL(ui->banner_text), message);
        gtk_widget_set_tooltip_text(ui->banner_text, message);
        gtk_revealer_set_reveal_child(GTK_REVEALER(ui->banner), TRUE);
        if (ui->banner_timer) g_source_remove(ui->banner_timer);
        ui->banner_timer = g_timeout_add_seconds(6, hide_banner, ui);
    }
}

void ui_login_alerts(ui_t *ui, const eventora_frame_t *frame) {
    static const struct { const char *key, *description; int code; } counters[] = {
        {"pending_friend_requests", "lời mời kết bạn", 101},
        {"pending_event_invitations", "lời mời tham gia sự kiện", 110},
        {"pending_join_requests", "yêu cầu chờ bạn duyệt trong các sự kiện bạn tổ chức", 111}
    };
    for (size_t i = 0; i < G_N_ELEMENTS(counters); ++i) {
        const char *n = value(frame, counters[i].key);
        if (atoi(n) > 0) {
            g_autofree char *message = g_strdup_printf("Khi đăng nhập, bạn có %s %s.", n, counters[i].description);
            add_alert(ui, counters[i].code, message, NULL, false);
        }
    }
}

static char *describe(const eventora_frame_t *f) {
    const char *name = value(f, "full_name"), *title = value(f, "title"), *result = value(f, "result");
    switch (f->status_code) {
    case 101: return g_strdup_printf("%s đã gửi lời mời kết bạn.", name);
    case 102: return g_strdup_printf("%s đã chấp nhận lời mời kết bạn.", name);
    case 103: return g_strdup_printf("@%s %s.", value(f, "username"),
                        !strcmp(value(f, "status"), "ONLINE") ? "vừa trực tuyến" : "đã ngoại tuyến");
    case 104: return g_strdup_printf("%s đã hủy kết bạn.", name);
    case 110: return g_strdup_printf("%s mời bạn tham gia “%s”. %s", value(f, "inviter_name"), title,
                        !strcmp(value(f, "pre_approved"), "1") ? "Đã được duyệt trước." : "Cần người tổ chức duyệt.");
    case 111: return g_strdup_printf("%s xin tham gia “%s”.", name, title);
    case 112:
        if (*value(f, "reason")) return g_strdup_printf("Yêu cầu đã đóng vì “%s” chuyển sang riêng tư.", title);
        return g_strdup_printf("Yêu cầu tham gia “%s” %s.", title,
                               !strcmp(result, "ACCEPTED") ? "đã được duyệt" : "đã bị từ chối");
    case 113: return g_strdup_printf("%s %s “%s”.", name, !strcmp(result, "ACCEPTED") ? "đã tham gia" :
                    !strcmp(result, "DECLINED") ? "đã từ chối lời mời tham gia" : "đang chờ duyệt để tham gia", title);
    case 114: return g_strdup_printf("Lời mời tham gia “%s” đã được thu hồi.", title);
    case 120: return g_strdup_printf("Người tổ chức đã cập nhật “%s”.", title);
    case 121: return g_strdup_printf("Sự kiện “%s” đã bị hủy.", title);
    default: return NULL;
    }
}

void ui_push(ui_t *ui, const eventora_frame_t *frame) {
    int code = frame->status_code;
    const char *id = value(frame, "event_id");
    g_autofree char *message = describe(frame);
    if (!message || ui_view(ui) == ui->login) return;
    bool unavailable = code == 121 || code == 114 || (code == 112 && *value(frame, "reason"));
    add_alert(ui, code, message, *id && !unavailable ? id : NULL, true);
    bool same_event = ui->event_id && !strcmp(ui->event_id, id);
    if (ui->section == MEMBERS && same_event && unavailable && ui->pending == IDLE) {
        if (ui_view(ui) == ui->profile) ui_clear_profile(ui);
        ui_open_events(ui);
    } else if (ui_view(ui) == ui->dashboard) {
        if ((ui->section == EVENTS && code >= 110) || (ui->section == FRIENDS && code < 110) ||
            (ui->section == MEMBERS && (same_event || (code < 110 && ui->member_tab == PICKER_TAB)))) {
            if (ui->pending == IDLE) ui_show_list(ui, false);
            else ui->refresh = true;
        }
    } else if (ui_view(ui) == ui->editor && same_event && ui->pending == IDLE) {
        if (unavailable) ui_show_list(ui, false);
        else ui_send(ui, ui->owner ? COUNTS : DETAIL, "GET_EVENT_DETAIL",
                     (const char *[]){"event_id", id, NULL});
    } else if (ui_view(ui) == ui->profile && ui->profile_id && code < 110 &&
               !strcmp(ui->profile_id, value(frame, "user_id")) && ui->pending == IDLE) {
        ui_send(ui, PROFILE, "GET_PROFILE", (const char *[]){"user_id", ui->profile_id, NULL});
    }
}
