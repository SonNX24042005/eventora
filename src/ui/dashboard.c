#include "ui.h"

#define PER_PAGE 12
static const char *const scopes[] = {"ALL", "MINE", "JOINED", "INVITED", "REQUESTED"};
static const char *const statuses[] = {"ACCEPTED", "REQUEST_PENDING", "INVITED"};

void ui_clear_list(ui_t *ui) {
    ui_clear_box(ui->list);
}

static void active(GtkWidget *button, bool selected) {
    if (selected) gtk_widget_add_css_class(button, "active");
    else gtk_widget_remove_css_class(button, "active");
}

static void layout(ui_t *ui) {
    bool events = ui->section == EVENTS, friends = ui->section == FRIENDS;
    bool members = ui->section == MEMBERS, alerts = ui->section == ALERTS;
    bool picker = members && ui->member_tab == PICKER_TAB;
    bool requests = friends && gtk_drop_down_get_selected(GTK_DROP_DOWN(ui->friend_filter)) >= INCOMING;
    active(ui->nav_events, events || members);
    active(ui->nav_friends, friends);
    active(ui->nav_alerts, alerts);
    gtk_label_set_text(GTK_LABEL(ui->heading), members ? ui->event_title : friends ? "Bạn bè" :
                       alerts ? "Thông báo" : "Sự kiện");
    gtk_widget_set_tooltip_text(ui->heading, members ? ui->event_title : NULL);
    gtk_widget_set_visible(ui->members_back, members);
    gtk_widget_set_visible(ui->add, events);
    gtk_widget_set_visible(ui->add_friend, friends);
    gtk_widget_set_visible(ui->date_toggle, events);
    gtk_widget_set_visible(ui->find, !requests);
    gtk_widget_set_visible(ui->filters, events || friends || picker);
    gtk_widget_set_visible(ui->scope, events);
    gtk_widget_set_visible(ui->finished, events);
    gtk_widget_set_visible(ui->friend_filter, friends);
    gtk_widget_set_visible(ui->search, !requests && !members);
    gtk_widget_set_visible(ui->picker, picker);
    gtk_widget_set_visible(ui->tabs, members);
    for (int i = 0; i < 4; ++i) {
        gtk_widget_set_visible(ui->member_tabs[i], i == ACCEPTED_TAB ||
                               (i == PICKER_TAB ? ui->can_invite : ui->owner));
        active(ui->member_tabs[i], (member_tab_t)i == ui->member_tab);
    }
    gtk_widget_set_visible(ui->scroll, !alerts);
    gtk_widget_set_visible(ui->footer, !alerts);
    gtk_widget_set_visible(ui->feed_scroll, alerts);
}

void ui_show_list(ui_t *ui, bool reset) {
    if (ui->pending != IDLE) return;
    if (reset) ui->page = 1;
    ui->refresh = false;
    gtk_stack_set_visible_child(GTK_STACK(ui->stack), ui->dashboard);
    layout(ui);
    ui_notice(ui->info, "", false);
    if (ui->section == ALERTS) {
        ui_read_alerts(ui);
        return;
    }
    char page[32], from[32], until[32];
    g_snprintf(page, sizeof(page), "%d", ui->page);
    bool events = ui->section == EVENTS;
    bool members = ui->section == MEMBERS;
    bool picker = members && ui->member_tab == PICKER_TAB;
    guint tab = gtk_drop_down_get_selected(GTK_DROP_DOWN(ui->friend_filter));
    bool requests = ui->section == FRIENDS && tab >= INCOMING;
    const char *keyword = text(picker ? ui->picker : ui->search);
    const char *since = NULL, *to = NULL;
    if (events && gtk_widget_get_visible(ui->dates)) {
        if ((*text(ui->from) && !ui_parse_time(ui->from, from)) ||
            (*text(ui->until) && !ui_parse_time(ui->until, until))) {
            ui_notice(ui->info, "Nhập ngày giờ theo mẫu 25/12/2026 18:30 hoặc để trống.", true);
            return;
        }
        if (*text(ui->from)) since = from;
        if (*text(ui->until)) to = until;
    }
    const char *cmd = events ? "GET_EVENTS" : requests ? "GET_FRIEND_REQUESTS" :
                      members && !picker ? "GET_EVENT_MEMBERS" : "GET_FRIENDS";
    const char *fields[] = {
        "page", page, "page_size", G_STRINGIFY(PER_PAGE),
        "keyword", *keyword && !requests && (!members || picker) ? keyword : NULL,
        "scope", events ? scopes[gtk_drop_down_get_selected(GTK_DROP_DOWN(ui->scope))] : NULL,
        "include_finished", events && gtk_check_button_get_active(GTK_CHECK_BUTTON(ui->finished)) ? "1" : NULL,
        "from_time", since, "to_time", to,
        "direction", requests ? (tab == INCOMING ? "INCOMING" : "OUTGOING") : NULL,
        "filter_status", ui->section == FRIENDS && tab == ONLINE ? "ONLINE_ONLY" : NULL,
        "event_id", members && !picker ? ui->event_id : NULL,
        "status", members && !picker ? statuses[ui->member_tab] : NULL, NULL
    };
    ui_send(ui, LIST, cmd, fields);
}

void ui_navigate(ui_t *ui, section_t section, guint filter) {
    ui->changing = true;
    ui->section = section;
    ui_clear_list(ui);
    gtk_label_set_text(GTK_LABEL(ui->counter), "");
    gtk_widget_set_visible(ui->lookup, FALSE);
    gtk_widget_set_visible(ui->dates, FALSE);
    gtk_editable_set_text(GTK_EDITABLE(ui->lookup_name), "");
    gtk_editable_set_text(GTK_EDITABLE(ui->from), "");
    gtk_editable_set_text(GTK_EDITABLE(ui->until), "");
    gtk_editable_set_text(GTK_EDITABLE(ui->search), "");
    bool friends = section == FRIENDS;
    gtk_entry_set_max_length(GTK_ENTRY(ui->search), friends ? 50 : 100);
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui->search), friends ?
                                   "Tên hoặc tài khoản bạn bè" : "Tên hoặc mô tả sự kiện");
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->scope), section == EVENTS ? filter : 0);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->friend_filter), friends ? filter : 0);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->finished), FALSE);
    ui->changing = false;
    ui_show_list(ui, true);
}

static void navigate(GtkWidget *button, ui_t *ui) {
    ui_navigate(ui, button == ui->nav_friends ? FRIENDS : button == ui->nav_alerts ? ALERTS : EVENTS, 0);
}

void ui_open_events(ui_t *ui) {
    ui_navigate(ui, EVENTS, 0);
}

void ui_members(ui_t *ui, member_tab_t tab) {
    if (ui->section != MEMBERS) {
        ui->origin = ui->section;
        ui->origin_page = ui->page;
        gtk_editable_set_text(GTK_EDITABLE(ui->picker), "");
    }
    ui->section = MEMBERS;
    ui->member_tab = tab;
    gtk_widget_set_visible(ui->dates, FALSE);
    gtk_widget_set_visible(ui->lookup, FALSE);
    ui_clear_list(ui);
    ui_show_list(ui, true);
}

static void change_tab(GtkWidget *button, ui_t *ui) {
    for (int i = 0; i < 4; ++i)
        if (button == ui->member_tabs[i]) ui_members(ui, (member_tab_t)i);
}

static void members_back(GtkWidget *button, ui_t *ui) {
    (void)button;
    ui->section = ui->origin;
    ui->page = ui->origin_page;
    gtk_widget_set_visible(ui->dates, *text(ui->from) || *text(ui->until));
    gtk_stack_set_visible_child(GTK_STACK(ui->stack), ui->editor);
    ui_send(ui, ui->owner ? COUNTS : DETAIL, "GET_EVENT_DETAIL",
            (const char *[]){"event_id", ui->event_id, NULL});
}

static void toggle_lookup(GtkWidget *button, ui_t *ui) {
    (void)button;
    bool show = !gtk_widget_get_visible(ui->lookup);
    gtk_widget_set_visible(ui->lookup, show);
    if (show) gtk_widget_grab_focus(ui->lookup_name);
}

static void toggle_dates(GtkWidget *button, ui_t *ui) {
    (void)button;
    bool show = !gtk_widget_get_visible(ui->dates);
    gtk_widget_set_visible(ui->dates, show);
    if (show) gtk_widget_grab_focus(ui->from);
    else {
        gtk_editable_set_text(GTK_EDITABLE(ui->from), "");
        gtk_editable_set_text(GTK_EDITABLE(ui->until), "");
        ui_show_list(ui, true);
    }
}

static void refresh(GtkWidget *button, ui_t *ui) {
    if (button == ui->next) ++ui->page;
    else if (button == ui->previous && ui->page > 1) --ui->page;
    ui_show_list(ui, button != ui->next && button != ui->previous);
}

static void scope_changed(GObject *obj, GParamSpec *property, ui_t *ui) {
    (void)obj;
    (void)property;
    if (!ui->changing && ui_view(ui) == ui->dashboard) ui_show_list(ui, true);
}

static void new_event(GtkButton *button, ui_t *ui) {
    (void)button;
    ui_edit(ui, NULL);
}

void ui_event_detail(ui_t *ui, const char *id) {
    ui_send(ui, DETAIL, "GET_EVENT_DETAIL", (const char *[]){"event_id", id, NULL});
}

static void detail(GtkButton *button, ui_t *ui) {
    ui_event_detail(ui, g_object_get_data(G_OBJECT(button), "event-id"));
}

static void logout(GtkButton *button, ui_t *ui) {
    (void)button;
    ui_send(ui, LOGOUT, "LOGOUT", NULL);
}

GtkWidget *ui_compact(const char *label, const char *style, int width) {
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
    append(info, ui_compact(value(item, "title"), "strong", 42));
    g_autofree char *where = g_strdup_printf("%s   ·   %s", hour, value(item, "location"));
    append(info, ui_compact(where, "muted", 42));
    const char *creator = !strcmp(value(item, "my_relation"), "OWNER") ? "Bạn" : value(item, "creator_name");
    g_autofree char *details = g_strdup_printf("%s tổ chức   ·   %s người tham gia", creator, value(item, "participant_count"));
    append(info, ui_compact(details, "muted", 42));
    bool private = !strcmp(value(item, "visibility"), "PRIVATE");
    const char *relation = value(item, "my_relation");
    const char *state = !strcmp(relation, "INVITED") ? "Được mời" :
                        !strcmp(relation, "REQUEST_PENDING") ? "Chờ duyệt" :
                        !strcmp(relation, "ACCEPTED") ? "Đã tham gia" : NULL;
    g_autofree char *pending = NULL;
    if (atoi(value(item, "pending_request_count")) > 0) {
        pending = g_strdup_printf("%s chờ duyệt", value(item, "pending_request_count"));
        state = pending;
    }
    if (state) append(row, ui_label(state, "state"));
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
        GtkWidget *icon = gtk_image_new_from_icon_name(ui->section != EVENTS ?
                          "system-users-symbolic" : "x-office-calendar-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 42);
        gtk_widget_add_css_class(icon, "muted");
        append(empty, icon);
        append(empty, ui_label(ui->section == EVENTS ? "Chưa có sự kiện phù hợp" :
              ui->section == MEMBERS && ui->member_tab == PENDING_TAB ? "Không có yêu cầu chờ duyệt" :
              ui->section == MEMBERS && ui->member_tab == INVITED_TAB ? "Chưa gửi lời mời nào" :
              ui->section == FRIENDS && gtk_drop_down_get_selected(GTK_DROP_DOWN(ui->friend_filter)) >= INCOMING ?
              "Không có lời mời kết bạn" : "Chưa có bạn bè phù hợp", "strong"));
        append(ui->list, empty);
    }
}

void ui_list_item(ui_t *ui, const eventora_frame_t *frame) {
    append(ui->list, ui->section != EVENTS ? ui_person(ui, frame) : event_card(ui, frame));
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
    ui->nav_alerts = nav_button("Thông báo", "preferences-system-notifications-symbolic", "alerts", G_CALLBACK(navigate), ui);
    ui->unread_label = ui_label("", "unread");
    gtk_widget_set_visible(ui->unread_label, FALSE);
    append(gtk_button_get_child(GTK_BUTTON(ui->nav_alerts)), ui->unread_label);
    append(rail, ui->nav_alerts);
    ui->nav_profile = nav_button("Hồ sơ", "avatar-default-symbolic", "profile", G_CALLBACK(ui_get_profile), ui);
    append(rail, ui->nav_profile);
    ui->identity = ui_compact("", "strong", 16);
    gtk_widget_set_vexpand(ui->identity, TRUE);
    gtk_widget_set_valign(ui->identity, GTK_ALIGN_END);
    gtk_widget_set_margin_start(ui->identity, 12);
    append(rail, ui->identity);
    append(rail, nav_button("Đăng xuất", "system-log-out-symbolic", "logout", G_CALLBACK(logout), ui));
    GtkWidget *content = ui_box(GTK_ORIENTATION_VERTICAL, 16, "workspace");
    gtk_widget_set_hexpand(content, TRUE);
    append(panel, content);
    GtkWidget *row = ui_box(GTK_ORIENTATION_HORIZONTAL, 14, NULL);
    ui->members_back = ui_button("Quay lại", "members-back", NULL, G_CALLBACK(members_back), ui);
    append(row, ui->members_back);
    ui->heading = ui_compact("", "heading", 29);
    append(row, ui->heading);
    ui->counter = ui_label("", "muted");
    gtk_widget_set_hexpand(ui->counter, TRUE);
    append(row, ui->counter);
    ui->add = ui_button("+  Tạo sự kiện", "add", "primary", G_CALLBACK(new_event), ui);
    append(row, ui->add);
    ui->add_friend = ui_button("+  Thêm bạn", "add-friend", "primary", G_CALLBACK(toggle_lookup), ui);
    append(row, ui->add_friend);
    append(content, row);
    row = ui_box(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    ui->lookup = ui_box(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    ui->lookup_name = ui_entry("lookup-name", 32);
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui->lookup_name), "Tên tài khoản cần kết bạn");
    gtk_widget_set_hexpand(ui->lookup_name, TRUE);
    g_signal_connect(ui->lookup_name, "activate", G_CALLBACK(ui_get_profile), ui);
    append(ui->lookup, ui->lookup_name);
    append(ui->lookup, ui_button("Tìm tài khoản", "lookup", "primary", G_CALLBACK(ui_get_profile), ui));
    append(content, ui->lookup);
    ui->tabs = ui_box(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    const char *labels[] = {"Thành viên", "Chờ duyệt", "Đã mời", "Mời bạn bè"};
    const char *names[] = {"attending", "waiting", "invited", "pick-friend"};
    for (int i = 0; i < 4; ++i) {
        ui->member_tabs[i] = ui_button(labels[i], names[i], "tab", G_CALLBACK(change_tab), ui);
        append(ui->tabs, ui->member_tabs[i]);
    }
    append(content, ui->tabs);
    ui->filters = row;
    ui->picker = ui_entry("picker", 50);
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui->picker), "Tìm bạn để mời");
    gtk_widget_set_hexpand(ui->picker, TRUE);
    g_signal_connect(ui->picker, "activate", G_CALLBACK(refresh), ui);
    append(row, ui->picker);
    ui->search = ui_entry("search", 100);
    gtk_widget_set_hexpand(ui->search, TRUE);
    g_signal_connect(ui->search, "activate", G_CALLBACK(refresh), ui);
    append(row, ui->search);
    const char *filters[] = {"Tất cả", "Tôi tổ chức", "Đã tham gia", "Được mời", "Chờ duyệt", NULL};
    ui->scope = gtk_drop_down_new_from_strings(filters);
    gtk_widget_set_name(ui->scope, "scope");
    g_signal_connect(ui->scope, "notify::selected", G_CALLBACK(scope_changed), ui);
    append(row, ui->scope);
    const char *groups[] = {"Tất cả bạn bè", "Đang trực tuyến", "Lời mời đến", "Lời mời đã gửi", NULL};
    ui->friend_filter = gtk_drop_down_new_from_strings(groups);
    g_signal_connect(ui->friend_filter, "notify::selected", G_CALLBACK(scope_changed), ui);
    append(row, ui->friend_filter);
    ui->date_toggle = ui_button(NULL, "dates", NULL, G_CALLBACK(toggle_dates), ui);
    gtk_button_set_icon_name(GTK_BUTTON(ui->date_toggle), "x-office-calendar-symbolic");
    gtk_widget_set_tooltip_text(ui->date_toggle, "Lọc theo thời gian bắt đầu");
    append(row, ui->date_toggle);
    ui->find = ui_button("Tìm kiếm", "find", NULL, G_CALLBACK(refresh), ui);
    append(row, ui->find);
    GtkWidget *reload = ui_button(NULL, "refresh", NULL, G_CALLBACK(refresh), ui);
    gtk_button_set_icon_name(GTK_BUTTON(reload), "view-refresh-symbolic");
    gtk_widget_set_tooltip_text(reload, "Tải lại danh sách");
    append(row, reload);
    append(content, row);
    ui->dates = ui_box(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    ui->from = ui_entry("from", 19);
    ui->until = ui_entry("until", 19);
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui->from), "Ngày/tháng/năm giờ:phút");
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui->until), "Ngày/tháng/năm giờ:phút");
    gtk_widget_set_hexpand(ui->from, TRUE);
    gtk_widget_set_hexpand(ui->until, TRUE);
    g_signal_connect(ui->from, "activate", G_CALLBACK(refresh), ui);
    g_signal_connect(ui->until, "activate", G_CALLBACK(refresh), ui);
    append(ui->dates, ui_label("Từ", "caption"));
    append(ui->dates, ui->from);
    append(ui->dates, ui_label("Đến", "caption"));
    append(ui->dates, ui->until);
    append(ui->dates, ui_button("Bỏ lọc", "clear-dates", NULL, G_CALLBACK(toggle_dates), ui));
    append(content, ui->dates);
    ui->info = ui_label("", "notice");
    append(content, ui->info);
    ui->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ui->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(ui->scroll, TRUE);
    ui->list = ui_box(GTK_ORIENTATION_VERTICAL, 12, NULL);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(ui->scroll), ui->list);
    append(content, ui->scroll);
    ui->feed_scroll = ui_build_feed(ui);
    append(content, ui->feed_scroll);
    row = ui_box(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
    ui->footer = row;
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
