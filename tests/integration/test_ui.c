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

int main(int argc, char **argv) {
    g_assert_cmpint(argc, ==, 2);
    signal(SIGPIPE, SIG_IGN);
    GtkApplication *app = gtk_application_new("org.eventora.Test", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    eventora_client_config_t config = eventora_client_config_default();
    config.port = (uint16_t)atoi(argv[1]);
    GtkWindow *window = eventora_window_new(app, &config);
    ui = g_object_get_data(G_OBJECT(window), "eventora");
    gtk_window_present(window);
    wait_reply();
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
