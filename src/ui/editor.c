#include "ui.h"

static void set_time(GtkWidget *input, GDateTime *time) {
    g_autofree char *formatted = g_date_time_format(time, "%d/%m/%Y %H:%M:%S");
    gtk_editable_set_text(GTK_EDITABLE(input), formatted);
}

static bool parse_time(GtkWidget *input, char out[32]) {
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
    if (!parse_time(ui->start, start) || !parse_time(ui->end, end)) {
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

GtkWidget *ui_build_editor(ui_t *ui) {
    GtkWidget *panel = ui_box(GTK_ORIENTATION_VERTICAL, 14, "workspace");
    GtkWidget *top = ui_box(GTK_ORIENTATION_HORIZONTAL, 18, NULL);
    append(panel, top);
    append(top, ui_button("Quay lại", "back", NULL, G_CALLBACK(back), ui));
    ui->editor_title = ui_label("", "heading");
    append(top, ui->editor_title);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    append(panel, scroll);
    ui->editor_fields = ui_box(GTK_ORIENTATION_VERTICAL, 14, "card");
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), ui->editor_fields);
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
    gtk_widget_set_size_request(notes, -1, 96);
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
    GtkWidget *gap = ui_label("", NULL);
    gtk_widget_set_hexpand(gap, TRUE);
    append(row, gap);
    ui->save = ui_button("", "save", "primary", G_CALLBACK(save_event), ui);
    append(row, ui->save);
    return panel;
}

void ui_edit(ui_t *ui, const eventora_frame_t *event) {
    bool owner = !event || !strcmp(value(event, "my_relation"), "OWNER");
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
    gtk_widget_set_sensitive(ui->editor_fields, owner);
    gtk_widget_set_visible(ui->save, owner);
    gtk_widget_set_visible(ui->remove, owner && event);
    gtk_button_set_label(GTK_BUTTON(ui->save), event ? "Lưu thay đổi" : "Tạo sự kiện");
    gtk_button_set_label(GTK_BUTTON(ui->remove), "Xóa sự kiện");
    ui->confirm_delete = false;
    ui_notice(ui->editor_info, owner ? "Thời lượng từ 15 phút đến 30 ngày." :
                                     "Chỉ người tổ chức mới có thể sửa hoặc xóa sự kiện.", false);
    gtk_root_set_focus(gtk_widget_get_root(ui->stack), NULL);
    gtk_stack_set_visible_child(GTK_STACK(ui->stack), ui->editor);
}
