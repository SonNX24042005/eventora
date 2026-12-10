#include "ui.h"

static GtkWidget *target_button(ui_t *ui, const char *label, const char *name, const char *style,
                                GCallback callback, const char *id) {
    GtkWidget *button = ui_button(label, name, style, callback, ui);
    g_object_set_data_full(G_OBJECT(button), "target", g_strdup(id), g_free);
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    return button;
}

void ui_get_profile(GtkWidget *button, ui_t *ui) {
    const char *id = g_object_get_data(G_OBJECT(button), "target");
    const char *username = !id && button != ui->nav_profile ? text(ui->lookup_name) : NULL;
    ui_send(ui, PROFILE, "GET_PROFILE", (const char *[]){"user_id", id, "username", username, NULL});
}

static void respond(GtkWidget *button, ui_t *ui) {
    const char *id = g_object_get_data(G_OBJECT(button), "target");
    bool accept = !strcmp(gtk_widget_get_name(button), "accept-request");
    const char *action = accept ? "ACCEPT" : "REJECT";
    if (ui_view(ui) == ui->dashboard && ui->section == MEMBERS) {
        ui_send(ui, accept ? APPROVE : DENY, "DECIDE_JOIN_REQUEST",
                (const char *[]){"event_id", ui->event_id, "user_id", id, "action", action, NULL});
    } else {
        ui_send(ui, accept ? FRIEND_ACCEPT : FRIEND_REJECT, "RESPOND_FRIEND_REQUEST",
                (const char *[]){"request_id", id, "action", action, NULL});
    }
}

static void decisions(ui_t *ui, GtkWidget *row, const char *id, bool event) {
    append(row, target_button(ui, "Từ chối", "reject-request", NULL, G_CALLBACK(respond), id));
    append(row, target_button(ui, event ? "Duyệt" : "Chấp nhận", "accept-request",
                              "primary", G_CALLBACK(respond), id));
}

static void invite(GtkWidget *button, ui_t *ui) {
    const char *id = g_object_get_data(G_OBJECT(button), "target");
    ui_send(ui, INVITE, "INVITE_TO_EVENT", (const char *[]){"event_id", ui->event_id, "user_id", id, NULL});
}

static void avatar(GtkWidget *row, const char *name) {
    g_autofree char *first = g_utf8_substring(name, 0, 1);
    GtkWidget *image = ui_label(first, "avatar");
    gtk_label_set_xalign(GTK_LABEL(image), 0.5);
    gtk_widget_set_size_request(image, 46, 46);
    gtk_widget_set_valign(image, GTK_ALIGN_CENTER);
    append(row, image);
}

static GtkWidget *paragraph(const char *s, const char *style) {
    GtkWidget *label = ui_label(s, style);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 56);
    return label;
}

GtkWidget *ui_person(ui_t *ui, const eventora_frame_t *item) {
    GtkWidget *row = ui_box(GTK_ORIENTATION_HORIZONTAL, 12, "card");
    const char *name = value(item, "full_name");
    const char *id = value(item, "user_id");
    avatar(row, name);
    GtkWidget *info = ui_box(GTK_ORIENTATION_VERTICAL, 5, NULL);
    gtk_widget_set_hexpand(info, TRUE);
    append(row, info);
    append(info, ui_compact(name, "strong", 32));
    g_autofree char *username = g_strconcat("@", value(item, "username"), NULL);
    append(info, ui_compact(username, "muted", 32));
    if (*value(item, "message")) append(info, paragraph(value(item, "message"), "muted"));
    bool members = ui->section == MEMBERS;
    bool requesting = members ? ui->member_tab == PENDING_TAB :
                      gtk_drop_down_get_selected(GTK_DROP_DOWN(ui->friend_filter)) == INCOMING;
    if (members && *value(item, "invited_by")) {
        g_autofree char *ref = g_strdup_printf("Người mời #%s", value(item, "invited_by"));
        append(info, ui_label(ref, "caption"));
    }
    if (*value(item, "online_status")) {
        bool online = !strcmp(value(item, "online_status"), "ONLINE");
        append(row, ui_label(online ? "Trực tuyến" : "Ngoại tuyến", online ? "state" : "muted"));
    } else if (!strcmp(value(item, "role"), "ORGANIZER")) {
        append(row, ui_label("Người tổ chức", "state"));
    }
    append(row, target_button(ui, "Hồ sơ", "person", "link", G_CALLBACK(ui_get_profile), id));
    if (requesting && (!members || !ui->ended))
        decisions(ui, row, members ? id : value(item, "request_id"), members);
    if (members && ui->member_tab == PICKER_TAB)
        append(row, target_button(ui, ui->owner ? "Mời" : "Giới thiệu", "send-invite",
                                  "primary", G_CALLBACK(invite), id));
    return row;
}

static void save_profile(GtkWidget *button, ui_t *ui) {
    (void)button;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(ui->bio));
    GtkTextIter first, last;
    gtk_text_buffer_get_bounds(buffer, &first, &last);
    g_autofree char *bio = gtk_text_buffer_get_text(buffer, &first, &last, FALSE);
    if (g_utf8_strlen(bio, -1) > 255) {
        ui_notice(ui->profile_info, "Giới thiệu tối đa 255 ký tự.", true);
        return;
    }
    ui_send(ui, SAVE_PROFILE, "UPDATE_PROFILE", (const char *[]){
        "full_name", text(ui->profile_name), "email", text(ui->profile_email), "bio", bio, NULL});
}

static void clear_passwords(ui_t *ui) {
    gtk_editable_set_text(GTK_EDITABLE(ui->old_password), "");
    gtk_editable_set_text(GTK_EDITABLE(ui->new_password), "");
    gtk_editable_set_text(GTK_EDITABLE(ui->repeat_password), "");
}

static void change_password(GtkWidget *button, ui_t *ui) {
    (void)button;
    if (strcmp(text(ui->new_password), text(ui->repeat_password))) {
        ui_notice(ui->profile_info, "Mật khẩu nhập lại chưa khớp.", true);
        return;
    }
    if (!*text(ui->old_password) || g_utf8_strlen(text(ui->old_password), -1) > 64 ||
        g_utf8_strlen(text(ui->new_password), -1) < 8 || g_utf8_strlen(text(ui->new_password), -1) > 64) {
        ui_notice(ui->profile_info, "Nhập mật khẩu hiện tại và mật khẩu mới từ 8 đến 64 ký tự.", true);
        return;
    }
    ui_send(ui, PASSWORD, "CHANGE_PASSWORD", (const char *[]){
        "old_password", text(ui->old_password), "new_password", text(ui->new_password), NULL});
    if (ui->old_password) clear_passwords(ui);
}

static void befriend(GtkWidget *button, ui_t *ui) {
    (void)button;
    ui_send(ui, BEFRIEND, "SEND_FRIEND_REQUEST",
            (const char *[]){"user_id", ui->profile_id, "message", text(ui->friend_note), NULL});
}

static void unfriend(GtkButton *button, ui_t *ui) {
    if (!ui->confirm_remove) {
        ui_notice(ui->profile_info, "Hủy kết bạn sẽ thu hồi các lời mời sự kiện giữa hai bạn.", true);
        ui->confirm_remove = true;
        gtk_button_set_label(button, "Xác nhận hủy kết bạn");
        return;
    }
    ui_send(ui, UNFRIEND, "UNFRIEND", (const char *[]){"user_id", ui->profile_id, NULL});
}

static GtkWidget *password_field(GtkWidget *parent, const char *label) {
    GtkWidget *input = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(input), TRUE);
    ui_field(parent, label, input);
    return input;
}

static void edit_profile(ui_t *ui, const eventora_frame_t *frame) {
    GtkWidget *card = ui_box(GTK_ORIENTATION_VERTICAL, 9, "card");
    append(ui->profile_content, card);
    GtkWidget *row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
    gtk_box_set_homogeneous(GTK_BOX(row), TRUE);
    append(card, row);
    ui->profile_name = ui_entry("profile-name", 100);
    ui->profile_email = ui_entry("profile-email", 100);
    gtk_editable_set_text(GTK_EDITABLE(ui->profile_name), value(frame, "full_name"));
    gtk_editable_set_text(GTK_EDITABLE(ui->profile_email), value(frame, "email"));
    ui_field(row, "Họ và tên", ui->profile_name);
    ui_field(row, "Email", ui->profile_email);
    ui->bio = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(ui->bio), GTK_WRAP_WORD_CHAR);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(ui->bio)), value(frame, "bio"), -1);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_add_css_class(scroll, "description");
    gtk_widget_set_size_request(scroll, -1, 60);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), ui->bio);
    ui_field(card, "Giới thiệu (tối đa 255 ký tự)", scroll);
    GtkWidget *save = ui_button("Lưu hồ sơ", "save-profile", "primary", G_CALLBACK(save_profile), ui);
    gtk_widget_set_halign(save, GTK_ALIGN_END);
    append(card, save);
    card = ui_box(GTK_ORIENTATION_VERTICAL, 9, "card");
    append(ui->profile_content, card);
    append(card, ui_label("Đổi mật khẩu", "strong"));
    row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
    gtk_box_set_homogeneous(GTK_BOX(row), TRUE);
    append(card, row);
    ui->old_password = password_field(row, "Mật khẩu hiện tại");
    ui->new_password = password_field(row, "Mật khẩu mới (8–64 ký tự)");
    ui->repeat_password = password_field(row, "Nhập lại mật khẩu mới");
    g_signal_connect(ui->repeat_password, "activate", G_CALLBACK(change_password), ui);
    GtkWidget *change = ui_button("Đổi mật khẩu", "password-change", NULL, G_CALLBACK(change_password), ui);
    gtk_widget_set_halign(change, GTK_ALIGN_END);
    append(card, change);
}

void ui_clear_profile(ui_t *ui) {
    if (ui->old_password) clear_passwords(ui);
    ui_clear_box(ui->profile_content);
    ui->old_password = ui->new_password = ui->repeat_password = NULL;
    ui->profile_name = ui->profile_email = ui->bio = ui->friend_note = NULL;
    g_clear_pointer(&ui->profile_id, g_free);
    ui->confirm_remove = false;
}

void ui_profile(ui_t *ui, const eventora_frame_t *frame) {
    ui_clear_profile(ui);
    ui_notice(ui->profile_info, "", false);
    ui->profile_id = g_strdup(value(frame, "user_id"));
    const char *relation = value(frame, "relation");
    GtkWidget *card = ui_box(GTK_ORIENTATION_VERTICAL, 16, "card");
    append(ui->profile_content, card);
    GtkWidget *row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
    append(card, row);
    avatar(row, value(frame, "full_name"));
    GtkWidget *info = ui_box(GTK_ORIENTATION_VERTICAL, 5, NULL);
    gtk_widget_set_hexpand(info, TRUE);
    append(row, info);
    append(info, ui_compact(value(frame, "full_name"), "strong", 48));
    g_autoptr(GDateTime) date = g_date_time_new_from_unix_local(g_ascii_strtoll(value(frame, "created_at"), NULL, 10));
    g_autofree char *joined = g_date_time_format(date, "%d/%m/%Y");
    g_autofree char *account = g_strdup_printf("@%s   ·   Tham gia từ %s", value(frame, "username"), joined);
    append(info, ui_label(account, "muted"));
    if (!strcmp(relation, "SELF")) {
        edit_profile(ui, frame);
    } else {
        if (*value(frame, "bio")) append(card, paragraph(value(frame, "bio"), NULL));
        if (!strcmp(relation, "FRIEND")) {
            bool online = !strcmp(value(frame, "online_status"), "ONLINE");
            append(row, ui_label(online ? "Trực tuyến" : "Ngoại tuyến", online ? "state" : "muted"));
            if (*value(frame, "email")) append(info, paragraph(value(frame, "email"), "muted"));
            GtkWidget *remove = ui_button("Hủy kết bạn", "unfriend", "danger", G_CALLBACK(unfriend), ui);
            gtk_widget_set_halign(remove, GTK_ALIGN_END);
            append(card, remove);
        } else if (!strcmp(relation, "REQUEST_RECEIVED")) {
            append(info, ui_label("Đã gửi cho bạn lời mời kết bạn", "state"));
            decisions(ui, row, value(frame, "request_id"), false);
        } else if (!strcmp(relation, "REQUEST_SENT")) {
            append(row, ui_label("Đã gửi lời mời kết bạn", "state"));
        } else {
            ui->friend_note = ui_entry("friend-note", 200);
            gtk_entry_set_placeholder_text(GTK_ENTRY(ui->friend_note), "Lời nhắn kết bạn (không bắt buộc)");
            g_signal_connect(ui->friend_note, "activate", G_CALLBACK(befriend), ui);
            gtk_widget_set_hexpand(ui->friend_note, TRUE);
            GtkWidget *actions = ui_box(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
            append(card, actions);
            append(actions, ui->friend_note);
            append(actions, ui_button("Gửi lời mời kết bạn", "befriend", "primary", G_CALLBACK(befriend), ui));
        }
    }
    gtk_stack_set_visible_child(GTK_STACK(ui->stack), ui->profile);
}

static void back(GtkWidget *button, ui_t *ui) {
    (void)button;
    ui_clear_profile(ui);
    ui_show_list(ui, false);
}

GtkWidget *ui_build_profile(ui_t *ui) {
    GtkWidget *panel = ui_box(GTK_ORIENTATION_VERTICAL, 12, "workspace");
    gtk_widget_add_css_class(panel, "account");
    GtkWidget *top = ui_box(GTK_ORIENTATION_HORIZONTAL, 18, NULL);
    append(panel, top);
    append(top, ui_button("Quay lại", "profile-back", NULL, G_CALLBACK(back), ui));
    append(top, ui_label("Hồ sơ", "heading"));
    ui->profile_info = ui_label("", "notice");
    append(panel, ui->profile_info);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    append(panel, scroll);
    ui->profile_content = ui_box(GTK_ORIENTATION_VERTICAL, 10, NULL);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), ui->profile_content);
    return panel;
}
