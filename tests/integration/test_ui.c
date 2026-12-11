#include "ui.h"
#include <signal.h>
#include <unistd.h>

static ui_t *ui;

static void wait_reply(void) {
    gint64 limit = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
    do {
        while (g_main_context_iteration(NULL, FALSE)) {}
        if (ui->pending == IDLE) return;
        g_usleep(5000);
    } while (g_get_monotonic_time() < limit);
    g_error("Hết thời gian chờ thao tác %d", ui->pending);
}

static GtkWidget *view(void) {
    return gtk_stack_get_visible_child(GTK_STACK(ui->stack));
}

static void click(GtkWidget *widget) {
    g_assert_true(gtk_widget_is_sensitive(widget));
    g_assert_true(gtk_widget_get_visible(widget));
    g_signal_emit_by_name(widget, "clicked");
    wait_reply();
}

static bool contains(GtkWidget *root, const char *label) {
    if (GTK_IS_LABEL(root) && !strcmp(gtk_label_get_text(GTK_LABEL(root)), label)) return true;
    for (GtkWidget *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (contains(child, label)) return true;
    return false;
}

static GtkWidget *find_button(GtkWidget *root, const char *name) {
    if (GTK_IS_BUTTON(root) && !strcmp(gtk_widget_get_name(root), name)) return root;
    for (GtkWidget *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_button(child, name);
        if (found) return found;
    }
    return NULL;
}

static void enter(GtkWidget *field, const char *s) {
    gtk_editable_set_text(GTK_EDITABLE(field), s);
}

static void search(const char *s) {
    enter(ui->search, s);
    g_signal_emit_by_name(ui->search, "activate");
    wait_reply();
}

static void account_and_lists(void) {
    enter(ui->username, "An_01");
    enter(ui->password, "wrong");
    click(ui->submit);
    g_assert_true(contains(ui->login_info, "Tên tài khoản hoặc mật khẩu chưa đúng."));
    enter(ui->password, " DemoTest#123 ");
    click(ui->submit);
    g_assert_true(view() == ui->dashboard);
    g_assert_cmpstr(text(ui->password), ==, "");
    g_assert_true(contains(ui->identity, "Nguyễn An"));
    g_assert_cmpint(ui->total, ==, 13);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->finished), TRUE);
    wait_reply();
    g_assert_cmpint(ui->total, ==, 14);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->finished), FALSE);
    wait_reply();
    click(ui->next);
    g_assert_true(contains(ui->list, "Buổi 13"));
    click(ui->previous);
    click(ui->nav_friends);
    g_assert_true(contains(ui->list, "@Binh"));
    g_assert_true(contains(ui->list, "Trực tuyến"));
    search("Không tồn tại");
    g_assert_cmpint(ui->total, ==, 0);
    click(ui->nav_events);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->scope), 1);
    wait_reply();
    g_assert_cmpint(ui->total, ==, 0);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->scope), 0);
    wait_reply();
    click(gtk_widget_get_first_child(ui->list));
    g_assert_true(view() == ui->editor);
    g_assert_false(gtk_widget_get_visible(ui->save));
    g_assert_false(gtk_widget_get_visible(ui->remove));
    click(find_button(view(), "back"));
}

static void manage_event(void) {
    click(ui->add);
    enter(ui->title, "Gặp gỡ | K68");
    enter(ui->location, "Hà Nội");
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(ui->description)), "A\nB", -1);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->privacy), TRUE);
    g_autofree char *original = g_strdup(text(ui->start));
    enter(ui->start, "31/02/2026 12:00");
    click(ui->save);
    g_assert_true(view() == ui->editor);
    g_assert_true(gtk_widget_has_css_class(ui->editor_info, "error"));
    enter(ui->start, original);
    click(ui->save);
    g_assert_true(view() == ui->dashboard);
    search("K68");
    g_assert_cmpint(ui->total, ==, 1);
    g_assert_true(contains(ui->list, "Gặp gỡ | K68"));
    g_assert_true(contains(ui->list, "Riêng tư"));
    click(gtk_widget_get_first_child(ui->list));
    g_assert_cmpstr(text(ui->title), ==, "Gặp gỡ | K68");
    enter(ui->location, "Hồ Tây");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->privacy), FALSE);
    click(ui->save);
    g_assert_true(contains(ui->list, "Công khai"));
    click(gtk_widget_get_first_child(ui->list));
    g_assert_cmpstr(text(ui->location), ==, "Hồ Tây");
    click(ui->remove);
    g_assert_true(view() == ui->editor);
    click(ui->remove);
    g_assert_true(view() == ui->dashboard);
    g_assert_cmpint(ui->total, ==, 0);
}

static void sign_up(void) {
    click(find_button(view(), "logout"));
    g_assert_true(view() == ui->login);
    click(ui->toggle);
    enter(ui->username, "new_ui");
    enter(ui->name, "Khách mới");
    enter(ui->password, "Pass|word=123");
    click(ui->submit);
    g_assert_false(ui->registering);
    enter(ui->password, "Pass|word=123");
    click(ui->submit);
    g_assert_true(contains(ui->identity, "Khách mới"));
    g_assert_cmpint(ui->total, ==, 13);
}

static void button(const char *name) {
    GtkWidget *found = find_button(view(), name);
    if (!found) g_error("Thiếu nút %s", name);
    click(found);
}

static void login(const char *name, const char *password) {
    enter(ui->username, name);
    enter(ui->password, password);
    click(ui->submit);
    g_assert_true(view() == ui->dashboard);
}

static ui_t *open_user(GtkApplication *app, const eventora_client_config_t *config, const char *name) {
    GtkWindow *window = eventora_window_new(app, config);
    gtk_window_present(window);
    ui = g_object_get_data(G_OBJECT(window), "eventora");
    login(name, " DemoTest#123 ");
    return ui;
}

/* Chờ thông báo trên cửa sổ nhận, độc lập với phản hồi của người gửi. */
static void pushed(ui_t *recipient, const char *message) {
    ui = recipient;
    gint64 limit = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!contains(ui->feed, message) && g_get_monotonic_time() < limit) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(5000);
    }
    wait_reply();
    if (!contains(ui->feed, message))
        g_error("Thiếu thông báo '%s', vừa nhận '%s'", message, gtk_label_get_text(GTK_LABEL(ui->banner_text)));
}

static void profile_settings(void) {
    click(ui->nav_profile);
    g_assert_true(view() == ui->profile);
    enter(ui->profile_name, "An Nguyễn");
    enter(ui->profile_email, "chưa hợp lệ");
    button("save-profile");
    g_assert_true(contains(ui->profile_info, "Địa chỉ email chưa hợp lệ."));
    enter(ui->profile_email, "an2@example.com");
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(ui->bio)), "Hà Nội\nChạy bộ | C", -1);
    button("save-profile");
    g_assert_true(contains(ui->identity, "An Nguyễn"));
    enter(ui->old_password, " DemoTest#123 ");
    enter(ui->new_password, "PassNew#02");
    button("password-change");
    g_assert_true(contains(ui->profile_info, "Mật khẩu nhập lại chưa khớp."));
    enter(ui->repeat_password, "PassNew#02");
    button("password-change");
    g_assert_true(contains(ui->profile_info, "Đã đổi mật khẩu."));
    g_assert_cmpstr(text(ui->new_password), ==, "");
    button("profile-back");
    button("logout");
    login("An_01", "PassNew#02");
}

static void add_friend(const char *name) {
    click(ui->nav_friends);
    click(ui->add_friend);
    enter(ui->lookup_name, name);
    button("lookup");
    g_assert_true(view() == ui->profile);
    g_assert_nonnull(ui->friend_note);
    enter(ui->friend_note, "Chào bạn | K68");
    button("befriend");
    g_assert_cmpint(gtk_drop_down_get_selected(GTK_DROP_DOWN(ui->friend_filter)), ==, OUTGOING);
}

static void referral(ui_t *an, ui_t *binh, ui_t *chi) {
    ui = chi;
    button("logout");
    ui = binh;
    click(ui->nav_events);
    button("event");
    g_assert_false(ui->owner);
    click(ui->invite);
    button("send-invite");

    ui = chi;
    login("Chi", " DemoTest#123 ");
    click(ui->nav_alerts);
    g_assert_true(contains(ui->feed, "Khi đăng nhập, bạn có 1 lời mời tham gia sự kiện."));
    button("open-alert");
    button("event");
    click(ui->decline);
    pushed(binh, "Lê Chi đã từ chối lời mời tham gia “Đọc sách”.");
    button("send-invite");
    pushed(chi, "Trần Bình mời bạn tham gia “Đọc sách”. Cần người tổ chức duyệt.");
    button("event");
    click(ui->accept);
    pushed(binh, "Lê Chi đang chờ duyệt để tham gia “Đọc sách”.");
    pushed(an, "Lê Chi xin tham gia “Đọc sách”.");
    click(ui->nav_alerts);
    button("open-alert");
    click(ui->waiting_button);
    g_assert_true(contains(ui->list, "@Chi"));
    button("reject-request");
    pushed(chi, "Yêu cầu tham gia “Đọc sách” đã bị từ chối.");
    click(ui->nav_events);
    button("event");
    g_assert_false(gtk_widget_get_visible(ui->join));
    g_assert_false(gtk_widget_get_visible(ui->accept));
    button("back");
    ui = an;
    click(ui->members_back);
    click(ui->remove);
    click(ui->remove);
}

static void connected_users(GtkApplication *app, const eventora_client_config_t *config) {
    ui_t *an = open_user(app, config, "An_01");
    profile_settings();
    ui_t *binh = open_user(app, config, "Binh");
    ui_t *chi = open_user(app, config, "Chi");
    referral(an, binh, chi);
    ui = an;
    add_friend("Binh");
    g_assert_true(contains(ui->list, "@Binh"));
    pushed(binh, "An Nguyễn đã gửi lời mời kết bạn.");
    g_assert_cmpuint(ui->unread, >, 0);
    click(ui->nav_alerts);
    g_assert_false(gtk_widget_get_visible(ui->unread_label));
    button("open-alert");
    g_assert_true(contains(ui->list, "Chào bạn | K68"));
    button("person");
    g_assert_false(contains(ui->profile_content, "an2@example.com"));
    button("accept-request");
    pushed(an, "Trần Bình đã chấp nhận lời mời kết bạn.");
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->friend_filter), ONLINE);
    wait_reply();
    g_assert_true(contains(ui->list, "@Binh"));

    click(ui->nav_events);
    click(ui->date_toggle);
    enter(ui->from, "01/01/2020 00:00");
    enter(ui->until, "01/01/2019 00:00");
    click(ui->find);
    g_assert_true(gtk_widget_has_css_class(ui->info, "error"));
    button("clear-dates");
    click(ui->add);
    enter(ui->title, "Chạy bộ");
    enter(ui->location, "Hồ Tây");
    click(ui->save);
    button("event");
    click(ui->invite);
    g_assert_cmpint(ui->section, ==, MEMBERS);
    enter(ui->picker, "Binh");
    click(ui->find);
    button("send-invite");
    click(ui->member_tabs[INVITED_TAB]);
    g_assert_true(contains(ui->list, "@Binh"));
    pushed(binh, "An Nguyễn mời bạn tham gia “Chạy bộ”. Đã được duyệt trước.");
    click(ui->nav_alerts);
    button("open-alert");
    g_assert_true(view() == ui->editor);
    click(ui->accept);
    pushed(an, "Trần Bình đã tham gia “Chạy bộ”.");
    click(ui->member_tabs[ACCEPTED_TAB]);
    g_assert_true(contains(ui->list, "Trần Bình"));
    click(ui->members_back);
    g_assert_true(view() == ui->editor);
    enter(ui->location, "Chưa lưu");
    ui = chi;
    click(ui->nav_events);
    button("event");
    g_assert_false(gtk_widget_get_visible(ui->invite));
    click(ui->members);
    g_assert_false(gtk_widget_get_visible(ui->member_tabs[PENDING_TAB]));
    click(ui->members_back);
    enter(ui->join_note, "Cho Chi đi cùng");
    click(ui->join);
    pushed(an, "Lê Chi xin tham gia “Chạy bộ”.");
    g_assert_cmpstr(text(ui->location), ==, "Chưa lưu");
    click(ui->waiting_button);
    g_assert_true(contains(ui->list, "Cho Chi đi cùng"));
    button("accept-request");
    g_assert_cmpint(ui->total, ==, 0);
    pushed(chi, "Yêu cầu tham gia “Chạy bộ” đã được duyệt.");
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->scope), 2);
    wait_reply();
    g_assert_true(contains(ui->list, "Đã tham gia"));
    click(ui->nav_friends);
    button("person");
    button("unfriend");
    button("unfriend");
    add_friend("Binh");
    pushed(binh, "Lê Chi đã gửi lời mời kết bạn.");
    click(ui->nav_alerts);
    button("open-alert");
    button("reject-request");
    click(ui->nav_friends);
    button("person");
    g_assert_true(contains(ui->profile_content, "an2@example.com"));
    button("unfriend");
    button("unfriend");
    pushed(an, "Trần Bình đã hủy kết bạn.");
    click(ui->members_back);
    g_assert_cmpstr(text(ui->location), ==, "Chưa lưu");
    click(ui->save);
    pushed(chi, "Người tổ chức đã cập nhật “Chạy bộ”.");
    click(ui->nav_alerts);
    button("open-alert");
    g_assert_true(contains(ui->event_detail, "Chưa lưu"));
    ui = an;
    button("event");
    click(ui->remove);
    click(ui->remove);
    pushed(chi, "Sự kiện “Chạy bộ” đã bị hủy.");
    g_assert_true(view() == ui->dashboard);
    button("logout");
    g_assert_null(gtk_widget_get_first_child(ui->feed));
    g_assert_cmpuint(ui->unread, ==, 0);
    gtk_window_destroy(GTK_WINDOW(gtk_widget_get_root(an->stack)));
    gtk_window_destroy(GTK_WINDOW(gtk_widget_get_root(binh->stack)));
    gtk_window_destroy(GTK_WINDOW(gtk_widget_get_root(chi->stack)));
}

int main(int argc, char **argv) {
    g_assert_cmpint(argc, >=, 2);
    signal(SIGPIPE, SIG_IGN);
    GtkApplication *app = gtk_application_new("org.eventora.Test", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    eventora_client_config_t config = eventora_client_config_default();
    if (argc > 3) g_assert_true(eventora_client_options(&config, argc - 2, argv + 2));
    config.port = (uint16_t)atoi(argv[1]);
    if (argc >= 3 && !strcmp(argv[2], "social")) {
        connected_users(app, &config);
        g_object_unref(app);
        return 0;
    }
    GtkWindow *window = eventora_window_new(app, &config);
    ui = g_object_get_data(G_OBJECT(window), "eventora");
    gtk_window_present(window);
    wait_reply();
    if (argc > 3 && !strcmp(argv[2], "tls-error")) {
        enter(ui->username, "An_01");
        enter(ui->password, " DemoTest#123 ");
        click(ui->submit);
        g_assert_true(view() == ui->login);
        g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(ui->login_info)), "TLS"));
        g_assert_cmpstr(text(ui->password), ==, "");
        gtk_window_destroy(window);
        g_object_unref(app);
        return 0;
    }
    account_and_lists();
    manage_event();
    sign_up();
    /* Đăng nhập trên một kết nối khác phải đẩy 199 tới cửa sổ cũ. */
    int another = eventora_client_connect(&config);
    g_assert_cmpint(another, >=, 0);
    const char login[] = "LOGIN|username=new_ui|password=Pass\\|word=123\n";
    int error;
    g_assert_true(eventora_send_all(another, login, sizeof(login)-1, &error));
    gint64 limit = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
    while (view() != ui->login && g_get_monotonic_time() < limit) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(5000);
    }
    close(another);
    g_assert_true(view() == ui->login);
    g_assert_true(contains(ui->login_info, "Phiên đã kết thúc. Vui lòng đăng nhập lại."));
    g_assert_null(gtk_widget_get_first_child(ui->list));
    gtk_window_destroy(window);
    g_object_unref(app);
    return 0;
}
