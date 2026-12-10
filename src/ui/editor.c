#include "ui.h"

static void set_time(GtkWidget *input, GDateTime *time) {
    g_autofree char *formatted = g_date_time_format(time, "%d/%m/%Y %H:%M:%S");
    gtk_editable_set_text(GTK_EDITABLE(input), formatted);
}

bool ui_parse_time(GtkWidget *input, char out[32]) {
    int day, month, year, hour, minute, second = 0;
    const char *s = text(input);
    int length = 0;
    if (sscanf(s, "%2d/%2d/%4d %2d:%2d%n", &day, &month, &year, &hour, &minute, &length) != 5)
        return false;
    if (s[length]) {
        int extra = 0;
        if (sscanf(s + length, ":%2d%n", &second, &extra) != 1 || s[length + extra]) return false;
    }
    g_autoptr(GDateTime) time = g_date_time_new_local(year, month, day, hour, minute, second);
    if (!time || g_date_time_to_unix(time) < 0 || g_date_time_get_hour(time) != hour) return false;
    g_snprintf(out, 32, "%" G_GINT64_FORMAT, g_date_time_to_unix(time));
    return true;
}

static void save_event(GtkButton *button, ui_t *ui) {
    (void)button;
    char start[32], end[32], capacity[16];
    if (!ui_parse_time(ui->start, start) || !ui_parse_time(ui->end, end)) {
        ui_notice(ui->editor_info, "Nhập ngày và giờ theo mẫu 25/12/2026 18:30.", true);
        return;
    }
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(ui->description));
    if (gtk_text_buffer_get_char_count(buffer) > 2000) {
        ui_notice(ui->editor_info, "Mô tả tối đa 2.000 ký tự.", true);
        return;
    }
    GtkTextIter first, last;
    gtk_text_buffer_get_bounds(buffer, &first, &last);
    g_autofree char *description = gtk_text_buffer_get_text(buffer, &first, &last, FALSE);
    gtk_spin_button_update(GTK_SPIN_BUTTON(ui->capacity));
    g_snprintf(capacity, sizeof(capacity), "%d", gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ui->capacity)));
    bool private = gtk_check_button_get_active(GTK_CHECK_BUTTON(ui->privacy));
    const char *fields[] = {"title", text(ui->title), "location", text(ui->location),
        "start_time", start, "end_time", end, "visibility", private ? "PRIVATE" : "PUBLIC",
        "description", description, "max_participants", capacity, "event_id", ui->event_id, NULL};
    ui_send(ui, ui->event_id ? UPDATE : CREATE, ui->event_id ? "UPDATE_EVENT" : "CREATE_EVENT", fields);
}

static void delete_event(GtkButton *button, ui_t *ui) {
    if (!ui->confirm_delete) {
        ui_notice(ui->editor_info, "Xóa cả sự kiện và danh sách thành viên? Thao tác này không thể hoàn tác.", true);
        gtk_button_set_label(button, "Xác nhận xóa");
        ui->confirm_delete = true;
        return;
    }
    ui_send(ui, DELETE_EVENT, "DELETE_EVENT", (const char *[]){"event_id", ui->event_id, NULL});
}

static void back(GtkButton *button, ui_t *ui) {
    (void)button;
    ui_show_list(ui, false);
}

static void open_members(GtkWidget *button, ui_t *ui) {
    ui_members(ui, button == ui->invite ? PICKER_TAB : button == ui->waiting_button ? PENDING_TAB : ACCEPTED_TAB);
}

static void participate(GtkWidget *button, ui_t *ui) {
    if (button == ui->join) {
        ui_send(ui, JOIN, "REQUEST_JOIN_EVENT",
                (const char *[]){"event_id", ui->event_id, "message", text(ui->join_note), NULL});
        return;
    }
    bool yes = button == ui->accept;
    ui_send(ui, yes ? ACCEPT_INVITE : DECLINE_INVITE, "RESPOND_EVENT_INVITATION",
            (const char *[]){"event_id", ui->event_id, "action", yes ? "ACCEPT" : "REJECT", NULL});
}

static GtkWidget *detail_text(const char *text, const char *style) {
    GtkWidget *label = ui_label(text, style);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 70);
    return label;
}

void ui_event_summary(ui_t *ui, const eventora_frame_t *event) {
    const char *count = value(event, "participant_count");
    const char *max = value(event, "max_participants");
    g_autofree char *seats = atoi(max) ? g_strdup_printf("%s/%s người tham gia", count, max) :
                                         g_strdup_printf("%s người tham gia", count);
    g_autofree char *summary = g_strdup_printf("%s tổ chức   ·   %s   ·   %s",
        ui->owner ? "Bạn" : value(event, "creator_name"),
        !strcmp(value(event, "visibility"), "PUBLIC") ? "Công khai" : "Riêng tư", seats);
    gtk_label_set_text(GTK_LABEL(ui->summary), summary);
    gtk_widget_set_tooltip_text(ui->summary, summary);
    if (ui->owner) {
        g_autofree char *waiting = g_strdup_printf("Chờ duyệt (%s)", value(event, "pending_request_count"));
        gtk_button_set_label(GTK_BUTTON(ui->waiting_button), waiting);
    }
}

static void show_participation(ui_t *ui, const eventora_frame_t *event) {
    const char *relation = value(event, "my_relation");
    bool public = !strcmp(value(event, "visibility"), "PUBLIC");
    bool member = !strcmp(relation, "ACCEPTED");
    bool invited = !strcmp(relation, "INVITED");
    bool waiting = !strcmp(relation, "REQUEST_PENDING");
    bool denied = !strcmp(relation, "REJECTED");
    int max = atoi(value(event, "max_participants"));
    bool full = max > 0 && atoi(value(event, "participant_count")) >= max;
    bool join = public && !ui->ended && (!strcmp(relation, "NONE") || !strcmp(relation, "DECLINED"));
    ui->can_invite = !ui->ended && (ui->owner || (public && member));
    gtk_widget_set_visible(ui->invite, ui->can_invite);
    gtk_button_set_label(GTK_BUTTON(ui->invite), ui->owner ? "Mời bạn bè" : "Giới thiệu bạn");
    gtk_widget_set_visible(ui->waiting_button, ui->owner);
    gtk_widget_set_visible(ui->join, join);
    gtk_widget_set_visible(ui->join_note, join && !full);
    gtk_widget_set_sensitive(ui->join, !full);
    gtk_widget_set_visible(ui->accept, invited && !ui->ended);
    gtk_widget_set_sensitive(ui->accept, !full);
    gtk_widget_set_visible(ui->decline, invited && !ui->ended);
    ui_event_summary(ui, event);
    if (ui->owner) return;
    ui_clear_box(ui->event_detail);
    append(ui->event_detail, detail_text(ui->event_title, "heading"));
    g_autofree char *times = g_strdup_printf("%s  –  %s", text(ui->start), text(ui->end));
    append(ui->event_detail, detail_text(times, "state"));
    append(ui->event_detail, detail_text(value(event, "location"), "strong"));
    if (*value(event, "description")) {
        append(ui->event_detail, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
        append(ui->event_detail, detail_text(value(event, "description"), NULL));
    }
    const char *state = ui->ended ? "Sự kiện đã kết thúc." :
        member ? "Bạn đã tham gia sự kiện này." :
        waiting ? "Đã gửi yêu cầu. Bạn đang chờ người tổ chức duyệt." :
        denied ? "Yêu cầu đã bị từ chối. Người tổ chức có thể mời bạn lại." :
        full ? "Sự kiện đã đủ chỗ." :
        invited && !public ? "Người tổ chức đã mời bạn. Bạn có thể tham gia ngay khi đồng ý." :
        invited ? "Bạn được mời. Nếu bạn bè giới thiệu, người tổ chức sẽ duyệt sau khi bạn đồng ý." :
        "Bạn có thể gửi lời nhắn cùng yêu cầu tham gia.";
    ui_notice(ui->editor_info, state, false);
}

GtkWidget *ui_build_editor(ui_t *ui) {
    GtkWidget *panel = ui_box(GTK_ORIENTATION_VERTICAL, 14, "workspace");
    GtkWidget *top = ui_box(GTK_ORIENTATION_HORIZONTAL, 18, NULL);
    append(panel, top);
    append(top, ui_button("Quay lại", "back", NULL, G_CALLBACK(back), ui));
    ui->editor_title = ui_label("", "heading");
    append(top, ui->editor_title);
    gtk_widget_set_hexpand(ui->editor_title, TRUE);
    ui->members = ui_button("Thành viên", "members", NULL, G_CALLBACK(open_members), ui);
    ui->waiting_button = ui_button("Chờ duyệt", "pending", NULL, G_CALLBACK(open_members), ui);
    ui->invite = ui_button("Mời bạn bè", "invite", "primary", G_CALLBACK(open_members), ui);
    append(top, ui->members);
    append(top, ui->waiting_button);
    append(top, ui->invite);
    ui->summary = ui_compact("", "muted", 83);
    append(panel, ui->summary);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    append(panel, scroll);
    ui->editor_fields = ui_box(GTK_ORIENTATION_VERTICAL, 11, "card");
    GtkWidget *event_form = ui_box(GTK_ORIENTATION_VERTICAL, 0, NULL);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), event_form);
    append(event_form, ui->editor_fields);
    ui->event_detail = ui_box(GTK_ORIENTATION_VERTICAL, 18, "card");
    append(event_form, ui->event_detail);
    GtkWidget *row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
    gtk_box_set_homogeneous(GTK_BOX(row), TRUE);
    append(ui->editor_fields, row);
    ui->title = ui_entry("event-title", 150);
    ui->location = ui_entry("location", 255);
    ui_field(row, "Tên sự kiện", ui->title);
    ui_field(row, "Địa điểm", ui->location);
    row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
    gtk_box_set_homogeneous(GTK_BOX(row), TRUE);
    append(ui->editor_fields, row);
    ui->start = ui_entry("start", 19);
    ui->end = ui_entry("end", 19);
    ui_field(row, "Bắt đầu (ngày/tháng/năm giờ:phút)", ui->start);
    ui_field(row, "Kết thúc (giờ địa phương)", ui->end);
    ui->description = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(ui->description), GTK_WRAP_WORD_CHAR);
    GtkWidget *notes = gtk_scrolled_window_new();
    gtk_widget_add_css_class(notes, "description");
    gtk_widget_set_size_request(notes, -1, 82);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(notes), ui->description);
    ui_field(ui->editor_fields, "Mô tả", notes);
    row = ui_box(GTK_ORIENTATION_HORIZONTAL, 20, NULL);
    append(ui->editor_fields, row);
    ui->capacity = gtk_spin_button_new_with_range(0, 10000, 1);
    ui_field(row, "Số chỗ (0 là không giới hạn)", ui->capacity);
    ui->privacy = gtk_check_button_new_with_label("Sự kiện riêng tư");
    append(row, ui->privacy);
    ui->editor_info = ui_label("", "notice");
    gtk_label_set_wrap(GTK_LABEL(ui->editor_info), TRUE);
    append(panel, ui->editor_info);
    row = ui_box(GTK_ORIENTATION_HORIZONTAL, 14, NULL);
    append(panel, row);
    ui->remove = ui_button("Xóa sự kiện", "remove", "danger", G_CALLBACK(delete_event), ui);
    append(row, ui->remove);
    ui->join_note = ui_entry("join-note", 200);
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui->join_note), "Lời nhắn cho người tổ chức (không bắt buộc)");
    gtk_widget_set_hexpand(ui->join_note, TRUE);
    append(row, ui->join_note);
    GtkWidget *gap = ui_label("", NULL);
    gtk_widget_set_hexpand(gap, TRUE);
    append(row, gap);
    ui->save = ui_button("", "save", "primary", G_CALLBACK(save_event), ui);
    append(row, ui->save);
    ui->join = ui_button("Xin tham gia", "join", "primary", G_CALLBACK(participate), ui);
    ui->accept = ui_button("Chấp nhận lời mời", "accept-invite", "primary", G_CALLBACK(participate), ui);
    ui->decline = ui_button("Từ chối", "decline-invite", NULL, G_CALLBACK(participate), ui);
    append(row, ui->join);
    append(row, ui->decline);
    append(row, ui->accept);
    return panel;
}

void ui_edit(ui_t *ui, const eventora_frame_t *event) {
    bool owner = !event || !strcmp(value(event, "my_relation"), "OWNER");
    ui->owner = owner;
    ui->ended = event && g_ascii_strtoll(value(event, "end_time"), NULL, 10) <= g_get_real_time() / G_USEC_PER_SEC;
    g_clear_pointer(&ui->event_title, g_free);
    if (event) ui->event_title = g_strdup(value(event, "title"));
    gtk_widget_set_visible(ui->members, event != NULL);
    gtk_widget_set_visible(ui->summary, event != NULL);
    gtk_widget_set_visible(ui->editor_fields, owner);
    gtk_widget_set_visible(ui->event_detail, !owner);
    if (!event || ui_view(ui) != ui->editor || g_strcmp0(ui->event_id, value(event, "event_id")))
        gtk_editable_set_text(GTK_EDITABLE(ui->join_note), "");
    g_clear_pointer(&ui->event_id, g_free);
    if (event) ui->event_id = g_strdup(value(event, "event_id"));
    gtk_label_set_text(GTK_LABEL(ui->editor_title), event ? "Chi tiết sự kiện" : "Tạo sự kiện");
    gtk_editable_set_text(GTK_EDITABLE(ui->title), event ? value(event, "title") : "");
    gtk_editable_set_text(GTK_EDITABLE(ui->location), event ? value(event, "location") : "");
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(ui->description)),
                             event ? value(event, "description") : "", -1);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autoptr(GDateTime) start = event ?
        g_date_time_new_from_unix_local(g_ascii_strtoll(value(event, "start_time"), NULL, 10)) :
        g_date_time_add_hours(now, 1);
    g_autoptr(GDateTime) end = event ?
        g_date_time_new_from_unix_local(g_ascii_strtoll(value(event, "end_time"), NULL, 10)) :
        g_date_time_add_hours(now, 2);
    set_time(ui->start, start);
    set_time(ui->end, end);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui->capacity),
                              event ? atoi(value(event, "max_participants")) : 0);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->privacy), event && !strcmp(value(event, "visibility"), "PRIVATE"));
    gtk_widget_set_sensitive(ui->editor_fields, owner && !ui->ended);
    gtk_widget_set_visible(ui->save, owner && !ui->ended);
    gtk_widget_set_visible(ui->remove, owner && event);
    gtk_button_set_label(GTK_BUTTON(ui->save), event ? "Lưu thay đổi" : "Tạo sự kiện");
    gtk_button_set_label(GTK_BUTTON(ui->remove), "Xóa sự kiện");
    ui->confirm_delete = false;
    ui_notice(ui->editor_info, ui->ended ? "Sự kiện đã kết thúc." : "Thời lượng từ 15 phút đến 30 ngày.", false);
    if (event) show_participation(ui, event);
    else {
        gtk_widget_set_visible(ui->invite, FALSE);
        gtk_widget_set_visible(ui->waiting_button, FALSE);
        gtk_widget_set_visible(ui->join_note, FALSE);
        gtk_widget_set_visible(ui->join, FALSE);
        gtk_widget_set_visible(ui->accept, FALSE);
        gtk_widget_set_visible(ui->decline, FALSE);
    }
    gtk_root_set_focus(gtk_widget_get_root(ui->stack), NULL);
    gtk_stack_set_visible_child(GTK_STACK(ui->stack), ui->editor);
}
