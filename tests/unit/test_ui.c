/* Kiểm thử trạng thái GTK bằng phản hồi cố định, không cần tiến trình server. */
#include "ui.h"
#include <arpa/inet.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

static ui_t *ui;
static int peer;

#define EVENT "event_id=12|title=Học C|location=Hà Nội|start_time=4102444800|end_time=4102448400" \
              "|visibility=PUBLIC|participant_count=2|max_participants=4|description=Socket|my_relation="
#define PERSON "user_id=2|username=binh|full_name=Bình|online_status=ONLINE|request_id=9|message=Chào"
#define SELF "200|OK|user_id=1|username=an1|full_name=An Nguyễn|relation=SELF|email=an@example.org"

static void input(GtkWidget *entry, const char *s) {
    gtk_editable_set_text(GTK_EDITABLE(entry), s);
}

static void click(GtkWidget *widget) {
    g_assert_true(GTK_IS_BUTTON(widget));
    g_assert_true(gtk_widget_get_visible(widget));
    g_assert_true(gtk_widget_is_sensitive(widget));
    g_signal_emit_by_name(widget, "clicked");
}

static GtkWidget *find(GtkWidget *root, const char *name) {
    if (GTK_IS_BUTTON(root) && !strcmp(gtk_widget_get_name(root), name)) return root;
    for (GtkWidget *p = gtk_widget_get_first_child(root); p; p = gtk_widget_get_next_sibling(p)) {
        GtkWidget *found = find(p, name);
        if (found) return found;
    }
    return NULL;
}

static void button(const char *name) {
    GtkWidget *widget = find(ui_view(ui), name);
    if (!widget) g_error("Thiếu nút %s", name);
    click(widget);
}

static void deliver(const char *line) {
    eventora_frame_t frame;
    eventora_frame_init(&frame);
    g_assert_cmpint(eventora_frame_decode_server_msg(line, strlen(line), &frame), ==, EVENTORA_FRAME_OK);
    ui->channel.receive(ui, &frame);
    eventora_frame_destroy(&frame);
}

/* Kiểm tra cả lệnh và dữ liệu mà cửa sổ gửi qua kênh nội bộ. */
static void expect(const char *command, const char *field) {
    char buf[EVENTORA_MAX_FRAME_SIZE + 1];
    ssize_t n = recv(peer, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) g_error("Thiếu yêu cầu %s (thao tác %d)", command, ui->pending);
    buf[n] = 0;
    g_assert_true(strchr(buf, '\n') == buf + n - 1);
    if (field) g_assert_nonnull(strstr(buf, field));
    buf[strcspn(buf, "|\n")] = 0;
    g_assert_cmpstr(buf, ==, command);
}

static void list(const char *command, const char *item) {
    expect(command, NULL);
    if (item) {
        deliver("200|OK|total=24|count=1");
        g_assert_cmpint(ui->remaining, ==, 1);
        deliver(item);
        g_assert_nonnull(gtk_widget_get_first_child(ui->list));
    } else {
        deliver("200|OK|total=0|count=0");
    }
    g_assert_cmpint(ui->pending, ==, IDLE);
}

/* Mô phỏng một đầu TCP tối giản để kiểm tra luồng đọc của kênh GTK. */
static void channel(void) {
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t size = sizeof(addr);
    g_assert_cmpint(bind(listener, (struct sockaddr *)&addr, size), ==, 0);
    g_assert_cmpint(listen(listener, 1), ==, 0);
    g_assert_cmpint(getsockname(listener, (struct sockaddr *)&addr, &size), ==, 0);
    ui->channel.config.host = "127.0.0.1";
    ui->channel.config.port = ntohs(addr.sin_port);
    input(ui->username, "an1");
    input(ui->password, "Wrong1234");
    click(ui->submit);
    peer = accept(listener, NULL, NULL);
    close(listener);
    g_assert_cmpint(peer, >=, 0);
    char line[256];
    size_t n = 0;
    do {
        g_assert_cmpuint(n, <, sizeof(line) - 1);
        g_assert_cmpint(read(peer, line + n, 1), ==, 1);
    } while (line[n++] != '\n');
    line[n] = 0;
    g_assert_true(g_str_has_prefix(line, "LOGIN|"));
    const char denied[] = "401|INVALID_CREDENTIALS\r\n";
    g_assert_cmpint(write(peer, denied, sizeof(denied) - 1), ==, sizeof(denied) - 1);
    while (ui->pending != IDLE) g_main_context_iteration(NULL, TRUE);
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(ui->login_info)), "chưa đúng"));
    close(peer);
    while (ui->channel.watch) g_main_context_iteration(NULL, TRUE);
    g_assert_cmpint(ui->channel.fd, ==, -1);
}

static void account(void) {
    click(ui->toggle);
    input(ui->username, "an1");
    input(ui->password, "Pass1234");
    input(ui->name, "An Nguyễn");
    click(ui->submit);
    expect("REGISTER", "username=an1");
    deliver("201|CREATED|user_id=1");
    g_assert_false(ui->registering);

    input(ui->password, "Wrong1234");
    click(ui->submit);
    expect("LOGIN", "username=an1");
    deliver("401|INVALID_CREDENTIALS");
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(ui->login_info)), "chưa đúng"));
    g_assert_cmpstr(text(ui->password), ==, "");
    input(ui->password, "Pass1234");
    click(ui->submit);
    expect("LOGIN", "username=an1");
    deliver("200|OK|user_id=1|full_name=An Nguyễn|pending_friend_requests=2");
    list("GET_EVENTS", NULL);
    g_assert_cmpuint(ui->unread, ==, 1);

    click(ui->nav_profile);
    expect("GET_PROFILE", NULL);
    deliver(SELF);
    input(ui->profile_name, "An mới");
    button("save-profile");
    expect("UPDATE_PROFILE", "full_name=An mới");
    deliver(SELF);
    input(ui->new_password, "Changed123");
    button("password-change");
    g_assert_cmpint(ui->pending, ==, IDLE);
    input(ui->repeat_password, "Changed123");
    button("password-change");
    g_assert_cmpint(ui->pending, ==, IDLE);
    input(ui->old_password, "Pass1234");
    button("password-change");
    expect("CHANGE_PASSWORD", "new_password=Changed123");
    g_assert_cmpstr(text(ui->old_password), ==, "");
    deliver("200|OK");
    button("profile-back");
    list("GET_EVENTS", NULL);
}

static void friends(void) {
    click(ui->nav_friends);
    list("GET_FRIENDS", "ITEM|" PERSON);
    button("person");
    expect("GET_PROFILE", "user_id=2");
    deliver("200|OK|" PERSON "|relation=FRIEND|email=binh@example.org|bio=Học C");
    button("unfriend");
    g_assert_true(ui->confirm_remove);
    button("unfriend");
    expect("UNFRIEND", "user_id=2");
    deliver("200|OK");
    list("GET_FRIENDS", NULL);
    click(ui->add_friend);
    input(ui->lookup_name, "binh");
    button("lookup");
    expect("GET_PROFILE", "username=binh");
    deliver("200|OK|" PERSON "|relation=NONE");
    input(ui->friend_note, "Chào");
    button("befriend");
    expect("SEND_FRIEND_REQUEST", "user_id=2");
    deliver("201|CREATED|status=PENDING");
    list("GET_FRIEND_REQUESTS", "ITEM|" PERSON);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->friend_filter), INCOMING);
    list("GET_FRIEND_REQUESTS", "ITEM|" PERSON);
    for (int i = 0; i < 2; ++i) {
        button(i ? "accept-request" : "reject-request");
        expect("RESPOND_FRIEND_REQUEST", "request_id=9");
        deliver("200|OK");
        list("GET_FRIEND_REQUESTS", i ? NULL : "ITEM|" PERSON);
    }
}

static void events(void) {
    click(ui->nav_events);
    list("GET_EVENTS", "ITEM|" EVENT "OWNER");
    click(ui->next);
    list("GET_EVENTS", "ITEM|" EVENT "NONE");
    g_assert_cmpint(ui->page, ==, 2);
    click(ui->previous);
    list("GET_EVENTS", NULL);
    click(ui->date_toggle);
    input(ui->from, "31/02/2028 12:30");
    click(ui->find);
    g_assert_cmpint(ui->pending, ==, IDLE);
    input(ui->from, "01/01/2028 12:30");
    input(ui->until, "01/02/2028 12:30");
    click(ui->find);
    expect("GET_EVENTS", "from_time=");
    deliver("200|OK|count=0|total=0");
    button("clear-dates");
    list("GET_EVENTS", NULL);
    click(ui->add);
    input(ui->title, "Học C");
    input(ui->location, "Hà Nội");
    click(ui->save);
    expect("CREATE_EVENT", "title=Học C");
    deliver("201|CREATED|event_id=12");
    list("GET_EVENTS", "ITEM|" EVENT "OWNER|pending_request_count=2");
    button("event");
    expect("GET_EVENT_DETAIL", "event_id=12");
    deliver("200|OK|" EVENT "OWNER|pending_request_count=2");
    g_assert_true(ui->owner);
    click(ui->waiting_button);
    list("GET_EVENT_MEMBERS", "ITEM|" PERSON);
    for (int i = 0; i < 2; ++i) {
        button(i ? "accept-request" : "reject-request");
        expect("DECIDE_JOIN_REQUEST", "event_id=12");
        deliver("200|OK");
        list("GET_EVENT_MEMBERS", i ? NULL : "ITEM|" PERSON);
    }
    click(ui->member_tabs[PICKER_TAB]);
    list("GET_FRIENDS", "ITEM|" PERSON);
    button("send-invite");
    expect("INVITE_TO_EVENT", "user_id=2");
    deliver("201|CREATED|status=INVITED");
    list("GET_EVENT_MEMBERS", "ITEM|" PERSON "|invited_by=1");
    g_assert_cmpint(ui->member_tab, ==, INVITED_TAB);
    click(ui->members_back);
    expect("GET_EVENT_DETAIL", "event_id=12");
    deliver("200|OK|" EVENT "OWNER");
    input(ui->title, "Đã đổi");
    click(ui->save);
    expect("UPDATE_EVENT", "title=Đã đổi");
    deliver("200|OK");
    list("GET_EVENTS", "ITEM|" EVENT "OWNER");
    button("event");
    expect("GET_EVENT_DETAIL", "event_id=12");
    deliver("200|OK|" EVENT "OWNER");
    click(ui->remove);
    g_assert_true(ui->confirm_delete);
    click(ui->remove);
    expect("DELETE_EVENT", "event_id=12");
    deliver("200|OK");
    list("GET_EVENTS", NULL);
}

static void participation(void) {
    for (int i = 0; i < 3; ++i) {
        ui_event_detail(ui, "12");
        expect("GET_EVENT_DETAIL", "event_id=12");
        deliver(i ? "200|OK|" EVENT "INVITED" : "200|OK|" EVENT "NONE");
        g_assert_false(gtk_widget_get_visible(ui->save));
        click(i == 0 ? ui->join : i == 1 ? ui->accept : ui->decline);
        expect(i ? "RESPOND_EVENT_INVITATION" : "REQUEST_JOIN_EVENT", "event_id=12");
        deliver("200|OK|status=ACCEPTED");
        list("GET_EVENTS", NULL);
    }
}

static void alerts(void) {
    click(ui->nav_alerts);
    g_assert_cmpuint(ui->unread, ==, 0);
    button("open-alert");
    list("GET_FRIEND_REQUESTS", NULL);
    deliver("110|PUSH_EVENT_INVITE|event_id=12|title=Học C|inviter_name=Bình");
    g_assert_cmpuint(ui->unread, ==, 1);
    click(find(ui->banner, "dismiss"));
    g_assert_false(gtk_revealer_get_reveal_child(GTK_REVEALER(ui->banner)));
    click(ui->nav_alerts);
    button("open-alert");
    expect("GET_EVENT_DETAIL", "event_id=12");
    deliver("200|OK|" EVENT "INVITED");
    deliver("121|PUSH_EVENT_CANCELLED|event_id=12|title=Học C");
    g_assert_cmpint(ui->section, ==, ALERTS);
    g_assert_true(ui_view(ui) == ui->dashboard);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    GtkApplication *app = gtk_application_new("org.eventora.Unit", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    eventora_client_config_t config = eventora_client_config_default();
    GtkWindow *window = eventora_window_new(app, &config);
    ui = g_object_get_data(G_OBJECT(window), "eventora");
    gtk_window_present(window);
    channel();
    int pair[2];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair), ==, 0);
    ui->channel.fd = pair[0];
    peer = pair[1];
    while (g_main_context_iteration(NULL, FALSE)) {}
    account();
    friends();
    events();
    participation();
    alerts();
    button("logout");
    expect("LOGOUT", NULL);
    deliver("200|OK");
    g_assert_true(ui_view(ui) == ui->login);
    g_assert_cmpint(ui->channel.fd, ==, -1);
    close(peer);
    gtk_window_destroy(window);
    g_object_unref(app);
    return 0;
}
