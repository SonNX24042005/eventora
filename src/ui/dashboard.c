#include "ui.h"

#define PER_PAGE 12
static const char *const scopes[] = {"ALL", "MINE", "JOINED", "INVITED", "REQUESTED"};

void ui_clear_list(ui_t *ui) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(ui->list))) gtk_box_remove(GTK_BOX(ui->list), child);
}

void ui_show_list(ui_t *ui, bool reset) {
    if (ui->pending != IDLE) return;
    if (reset) ui->page = 1;
    ui->refresh = false;
    gtk_stack_set_visible_child(GTK_STACK(ui->stack), ui->dashboard);
    char page[32];
    g_snprintf(page, sizeof(page), "%d", ui->page);
    const char *keyword = text(ui->search);
    guint index = gtk_drop_down_get_selected(GTK_DROP_DOWN(ui->scope));
    const char *scope = index < G_N_ELEMENTS(scopes) ? scopes[index] : scopes[0];
    bool finished = gtk_check_button_get_active(GTK_CHECK_BUTTON(ui->finished));
    const char *fields[] = {"page", page, "page_size", G_STRINGIFY(PER_PAGE),
                            "keyword", *keyword ? keyword : NULL, "scope", ui->friends ? NULL : scope,
                            "include_finished", finished && !ui->friends ? "1" : NULL, NULL};
    ui_send(ui, LIST, ui->friends ? "GET_FRIENDS" : "GET_EVENTS", fields);
}

static void navigate(GtkWidget *button, ui_t *ui) {
    bool friends = button == ui->nav_friends;
    if (ui->friends != friends) {
        ui_clear_list(ui);
        gtk_editable_set_text(GTK_EDITABLE(ui->search), "");
        gtk_label_set_text(GTK_LABEL(ui->counter), "");
    }
    ui->friends = friends;
    gtk_widget_remove_css_class(friends ? ui->nav_events : ui->nav_friends, "active");
    gtk_widget_add_css_class(button, "active");
    gtk_label_set_text(GTK_LABEL(ui->heading), friends ? "Bạn bè" : "Sự kiện");
    gtk_widget_set_visible(ui->scope, !friends);
    gtk_widget_set_visible(ui->finished, !friends);
    gtk_widget_set_visible(ui->add, !friends);
    gtk_entry_set_max_length(GTK_ENTRY(ui->search), friends ? 50 : 100);
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui->search), friends ?
                                   "Tên hoặc tài khoản bạn bè" : "Tên hoặc mô tả sự kiện");
    ui_show_list(ui, true);
}

void ui_open_events(ui_t *ui) {
    navigate(ui->nav_events, ui);
}

static void refresh(GtkWidget *button, ui_t *ui) {
    if (button == ui->next) ++ui->page;
    else if (button == ui->previous && ui->page > 1) --ui->page;
    ui_show_list(ui, button != ui->next && button != ui->previous);
}

static void scope_changed(GObject *obj, GParamSpec *property, ui_t *ui) {
    (void)obj;
    (void)property;
    if (gtk_stack_get_visible_child(GTK_STACK(ui->stack)) == ui->dashboard) ui_show_list(ui, true);
}

static void new_event(GtkButton *button, ui_t *ui) {
    (void)button;
    ui_edit(ui, NULL);
}

static void detail(GtkButton *button, ui_t *ui) {
    const char *id = g_object_get_data(G_OBJECT(button), "event-id");
    ui_send(ui, DETAIL, "GET_EVENT_DETAIL", (const char *[]){"event_id", id, NULL});
}

static void logout(GtkButton *button, ui_t *ui) {
    (void)button;
    ui_send(ui, LOGOUT, "LOGOUT", NULL);
}

static GtkWidget *compact(const char *label, const char *style, int width) {
    GtkWidget *widget = ui_label(label, style);
    gtk_label_set_ellipsize(GTK_LABEL(widget), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(widget), width);
    gtk_widget_set_tooltip_text(widget, label);
    return widget;
}

static GtkWidget *badge(const char *label, bool quiet) {
    GtkWidget *tag = ui_label(label, "badge");
    gtk_widget_set_valign(tag, GTK_ALIGN_CENTER);
    if (quiet) gtk_widget_add_css_class(tag, "quiet");
    return tag;
}

static GtkWidget *friend_card(const eventora_frame_t *item) {
    GtkWidget *row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, "card");
    const char *name = value(item, "full_name");
    g_autofree char *first = g_utf8_substring(name, 0, 1);
    GtkWidget *avatar = ui_label(first, "avatar");
    gtk_label_set_xalign(GTK_LABEL(avatar), 0.5);
    gtk_widget_set_size_request(avatar, 46, 46);
    append(row, avatar);
    GtkWidget *info = ui_box(GTK_ORIENTATION_VERTICAL, 5, NULL);
    gtk_widget_set_hexpand(info, TRUE);
    append(row, info);
    append(info, compact(name, "strong", 48));
    g_autofree char *username = g_strconcat("@", value(item, "username"), NULL);
    append(info, ui_label(username, "muted"));
    bool online = !strcmp(value(item, "online_status"), "ONLINE");
    append(row, badge(online ? "Trực tuyến" : "Ngoại tuyến", !online));
    return row;
}

static GtkWidget *event_card(ui_t *ui, const eventora_frame_t *item) {
    GtkWidget *button = ui_button(NULL, "event", "card", G_CALLBACK(detail), ui);
    g_object_set_data_full(G_OBJECT(button), "event-id", g_strdup(value(item, "event_id")), g_free);
    GtkWidget *row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
    gtk_button_set_child(GTK_BUTTON(button), row);
    g_autoptr(GDateTime) time = g_date_time_new_from_unix_local(g_ascii_strtoll(value(item, "start_time"), NULL, 10));
    g_autofree char *day = g_date_time_format(time, "%d");
    g_autofree char *month = g_date_time_format(time, "Thg %m");
    g_autofree char *hour = g_date_time_format(time, "%H:%M");
    GtkWidget *tile = ui_box(GTK_ORIENTATION_VERTICAL, 0, "tile");
    GtkWidget *date = ui_label(day, "day");
    gtk_label_set_xalign(GTK_LABEL(date), 0.5);
    append(tile, date);
    append(tile, ui_label(month, "month"));
    append(row, tile);
    GtkWidget *info = ui_box(GTK_ORIENTATION_VERTICAL, 4, NULL);
    gtk_widget_set_valign(info, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(info, TRUE);
    append(row, info);
    append(info, compact(value(item, "title"), "strong", 42));
    g_autofree char *where = g_strdup_printf("%s   ·   %s", hour, value(item, "location"));
    append(info, compact(where, "muted", 42));
    const char *creator = !strcmp(value(item, "my_relation"), "OWNER") ? "Bạn" : value(item, "creator_name");
    g_autofree char *details = g_strdup_printf("%s tổ chức   ·   %s người tham gia", creator, value(item, "participant_count"));
    append(info, compact(details, "muted", 42));
    bool private = !strcmp(value(item, "visibility"), "PRIVATE");
    append(row, badge(private ? "Riêng tư" : "Công khai", private));
    append(row, gtk_image_new_from_icon_name("go-next-symbolic"));
    return button;
}

void ui_list_header(ui_t *ui, const eventora_frame_t *frame) {
    ui_clear_list(ui);
    ui->remaining = atoi(value(frame, "count"));
    ui->total = g_ascii_strtoll(value(frame, "total"), NULL, 10);
    g_autofree char *count = g_strdup_printf("%" G_GINT64_FORMAT " kết quả", ui->total);
    gtk_label_set_text(GTK_LABEL(ui->counter), count);
    gint64 pages = MAX(1, (ui->total + PER_PAGE - 1) / PER_PAGE);
    g_autofree char *pager = g_strdup_printf("Trang %d / %" G_GINT64_FORMAT, ui->page, pages);
    gtk_label_set_text(GTK_LABEL(ui->pager), pager);
    gtk_widget_set_sensitive(ui->previous, ui->page > 1);
    gtk_widget_set_sensitive(ui->next, ui->page < pages);
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(ui->scroll)), 0);
    if (!ui->remaining && ui->page == 1) {
        GtkWidget *empty = ui_box(GTK_ORIENTATION_VERTICAL, 14, NULL);
        gtk_widget_set_halign(empty, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_top(empty, 70);
        GtkWidget *icon = gtk_image_new_from_icon_name(ui->friends ?
                          "system-users-symbolic" : "x-office-calendar-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 42);
        gtk_widget_add_css_class(icon, "muted");
        append(empty, icon);
        append(empty, ui_label(ui->friends ? "Chưa có bạn bè phù hợp" : "Chưa có sự kiện phù hợp", "strong"));
        append(ui->list, empty);
    }
}

void ui_list_item(ui_t *ui, const eventora_frame_t *frame) {
    append(ui->list, ui->friends ? friend_card(frame) : event_card(ui, frame));
    --ui->remaining;
}

static GtkWidget *nav_button(const char *label, const char *icon, const char *id, GCallback cb, ui_t *ui) {
    GtkWidget *button = ui_button(NULL, id, "nav", cb, ui);
    GtkWidget *line = ui_box(GTK_ORIENTATION_HORIZONTAL, 13, NULL);
    append(line, gtk_image_new_from_icon_name(icon));
    append(line, ui_label(label, NULL));
    gtk_button_set_child(GTK_BUTTON(button), line);
    return button;
}

GtkWidget *ui_build_dashboard(ui_t *ui) {
    GtkWidget *panel = ui_box(GTK_ORIENTATION_HORIZONTAL, 0, NULL);
    GtkWidget *rail = ui_box(GTK_ORIENTATION_VERTICAL, 8, "rail");
    gtk_widget_set_size_request(rail, 215, -1);
    append(panel, rail);
    GtkWidget *brand = ui_label("Eventora", "brand");
    gtk_widget_set_margin_bottom(brand, 34);
    gtk_widget_set_margin_start(brand, 12);
    append(rail, brand);
    ui->nav_events = nav_button("Sự kiện", "x-office-calendar-symbolic", "events", G_CALLBACK(navigate), ui);
    ui->nav_friends = nav_button("Bạn bè", "system-users-symbolic", "friends", G_CALLBACK(navigate), ui);
    append(rail, ui->nav_events);
    append(rail, ui->nav_friends);
    ui->identity = compact("", "strong", 16);
    gtk_widget_set_vexpand(ui->identity, TRUE);
    gtk_widget_set_valign(ui->identity, GTK_ALIGN_END);
    gtk_widget_set_margin_start(ui->identity, 12);
    append(rail, ui->identity);
    append(rail, nav_button("Đăng xuất", "system-log-out-symbolic", "logout", G_CALLBACK(logout), ui));
    GtkWidget *content = ui_box(GTK_ORIENTATION_VERTICAL, 16, "workspace");
    gtk_widget_set_hexpand(content, TRUE);
    append(panel, content);
    GtkWidget *row = ui_box(GTK_ORIENTATION_HORIZONTAL, 14, NULL);
    ui->heading = ui_label("", "heading");
    append(row, ui->heading);
    ui->counter = ui_label("", "muted");
    gtk_widget_set_hexpand(ui->counter, TRUE);
    append(row, ui->counter);
    ui->add = ui_button("+  Tạo sự kiện", "add", "primary", G_CALLBACK(new_event), ui);
    append(row, ui->add);
    append(content, row);
    row = ui_box(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    ui->search = ui_entry("search", 100);
    gtk_widget_set_hexpand(ui->search, TRUE);
    g_signal_connect(ui->search, "activate", G_CALLBACK(refresh), ui);
    append(row, ui->search);
    const char *filters[] = {"Tất cả", "Tôi tổ chức", "Đã tham gia", "Được mời", "Chờ duyệt", NULL};
    ui->scope = gtk_drop_down_new_from_strings(filters);
    gtk_widget_set_name(ui->scope, "scope");
    g_signal_connect(ui->scope, "notify::selected", G_CALLBACK(scope_changed), ui);
    append(row, ui->scope);
    append(row, ui_button("Tìm kiếm", "find", NULL, G_CALLBACK(refresh), ui));
    GtkWidget *reload = ui_button(NULL, "refresh", NULL, G_CALLBACK(refresh), ui);
    gtk_button_set_icon_name(GTK_BUTTON(reload), "view-refresh-symbolic");
    gtk_widget_set_tooltip_text(reload, "Tải lại danh sách");
    append(row, reload);
    append(content, row);
    ui->info = ui_label("", "notice");
    append(content, ui->info);
    ui->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ui->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(ui->scroll, TRUE);
    ui->list = ui_box(GTK_ORIENTATION_VERTICAL, 12, NULL);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(ui->scroll), ui->list);
    append(content, ui->scroll);
    row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
    ui->finished = gtk_check_button_new_with_label("Cả sự kiện đã kết thúc");
    gtk_widget_set_name(ui->finished, "finished");
    g_signal_connect(ui->finished, "notify::active", G_CALLBACK(scope_changed), ui);
    append(row, ui->finished);
    GtkWidget *gap = ui_label("", NULL);
    gtk_widget_set_hexpand(gap, TRUE);
    append(row, gap);
    ui->previous = ui_button("Trước", "prev", NULL, G_CALLBACK(refresh), ui);
    ui->next = ui_button("Sau", "next", NULL, G_CALLBACK(refresh), ui);
    ui->pager = ui_label("", "muted");
    append(row, ui->previous);
    append(row, ui->pager);
    append(row, ui->next);
    append(content, row);
    return panel;
}
