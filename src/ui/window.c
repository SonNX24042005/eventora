#include "ui.h"
#include "style.h"

GtkWidget *ui_box(GtkOrientation orientation, int spacing, const char *style) {
    GtkWidget *box = gtk_box_new(orientation, spacing);
    if (style) gtk_widget_add_css_class(box, style);
    return box;
}

GtkWidget *ui_label(const char *text, const char *style) {
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    if (style) gtk_widget_add_css_class(label, style);
    return label;
}

GtkWidget *ui_button(const char *label, const char *name, const char *style, GCallback cb, ui_t *ui) {
    GtkWidget *button = label ? gtk_button_new_with_label(label) : gtk_button_new();
    gtk_widget_set_name(button, name);
    if (style) gtk_widget_add_css_class(button, style);
    g_signal_connect(button, "clicked", cb, ui);
    return button;
}

GtkWidget *ui_entry(const char *name, int max) {
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(entry), max);
    gtk_widget_set_name(entry, name);
    return entry;
}

GtkWidget *ui_field(GtkWidget *box, const char *label, GtkWidget *input) {
    GtkWidget *field = ui_box(GTK_ORIENTATION_VERTICAL, 7, NULL);
    GtkWidget *caption = ui_label(label, "caption");
    gtk_label_set_mnemonic_widget(GTK_LABEL(caption), input);
    append(field, caption);
    append(field, input);
    append(box, field);
    return field;
}

void ui_notice(GtkWidget *label, const char *message, bool error) {
    gtk_label_set_text(GTK_LABEL(label), message);
    if (error) gtk_widget_add_css_class(label, "error");
    else gtk_widget_remove_css_class(label, "error");
    gtk_widget_set_visible(label, *message != 0);
}

static void set_registering(ui_t *ui, bool registering) {
    ui->registering = registering;
    gtk_widget_set_visible(ui->name_box, registering);
    gtk_label_set_text(GTK_LABEL(ui->welcome), registering ? "Tạo tài khoản" : "Chào bạn!");
    gtk_button_set_label(GTK_BUTTON(ui->submit), registering ? "Đăng ký" : "Đăng nhập");
    gtk_button_set_label(GTK_BUTTON(ui->toggle), registering ? "Quay lại đăng nhập" : "Tạo tài khoản mới");
    gtk_editable_set_text(GTK_EDITABLE(ui->password), "");
    ui_notice(ui->login_info, "", false);
}

static void signed_out(ui_t *ui, const char *message) {
    ui_channel_close(&ui->channel);
    ui->pending = IDLE;
    ui->remaining = 0;
    ui->refresh = false;
    gtk_widget_set_sensitive(ui->stack, TRUE);
    gtk_root_set_focus(gtk_widget_get_root(ui->stack), NULL);
    gtk_stack_set_visible_child(GTK_STACK(ui->stack), ui->login);
    ui_clear_list(ui);
    gtk_label_set_text(GTK_LABEL(ui->identity), "");
    gtk_editable_set_text(GTK_EDITABLE(ui->search), "");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(ui->finished), FALSE);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->scope), 0);
    gtk_editable_set_text(GTK_EDITABLE(ui->name), "");
    set_registering(ui, false);
    ui_notice(ui->login_info, message, true);
    gtk_widget_grab_focus(ui->username);
}

void ui_send(ui_t *ui, action_t action, const char *command, const char *const fields[]) {
    if (ui->pending != IDLE) return;
    eventora_frame_t frame;
    eventora_frame_init(&frame);
    bool ok = eventora_frame_set_request(&frame, command);
    for (size_t i = 0; ok && fields && fields[i]; i += 2) {
        if (fields[i + 1]) ok = eventora_frame_add_field(&frame, fields[i], fields[i + 1]);
    }
    ok = ok && ui_channel_send(&ui->channel, &frame);
    eventora_frame_destroy(&frame);
    if (!ok) {
        signed_out(ui, "Không gửi được lệnh. Hãy kiểm tra kết nối đến server.");
        return;
    }
    ui->pending = action;
    gtk_root_set_focus(gtk_widget_get_root(ui->stack), NULL);
    gtk_widget_set_sensitive(ui->stack, FALSE);
    if (action == LIST) ui_notice(ui->info, "", false);
    if (action == LOGIN || action == REGISTER) ui_notice(ui->login_info, "Đang kết nối…", false);
}

static const char *error_message(const eventora_frame_t *frame) {
    const char *reason = frame->head;
    if (!strcmp(reason, "INVALID_FIELD")) {
        const char *field = value(frame, "field");
        if (!strcmp(field, "title")) return "Tên sự kiện cần từ 3 đến 150 ký tự.";
        if (!strcmp(field, "location")) return "Địa điểm cần từ 3 đến 255 ký tự.";
        if (!strcmp(field, "keyword")) return "Nhập từ khóa hoặc xóa hết ô tìm kiếm.";
        if (!strcmp(field, "full_name")) return "Họ tên cần từ 2 đến 100 ký tự.";
        if (!strcmp(field, "username")) return "Tên tài khoản cần 3–32 ký tự gồm chữ cái Latin, số hoặc dấu gạch dưới.";
        if (!strcmp(field, "password")) return "Kiểm tra mật khẩu. Khi đăng ký cần từ 8 đến 64 ký tự.";
        return "Vui lòng kiểm tra các trường đã nhập.";
    }
    if (!strcmp(reason, "INVALID_CREDENTIALS")) return "Tên tài khoản hoặc mật khẩu chưa đúng.";
    if (!strcmp(reason, "USERNAME_ALREADY_EXISTS")) return "Tên tài khoản này đã có người dùng.";
    if (!strcmp(reason, "ACCOUNT_LOCKED")) return "Tài khoản tạm khóa. Vui lòng thử lại sau.";
    if (!strcmp(reason, "START_TIME_IN_PAST")) return "Chọn thời điểm bắt đầu trong tương lai.";
    if (!strcmp(reason, "INVALID_EVENT_TIMES")) return "Kiểm tra lại giờ bắt đầu và thời lượng sự kiện.";
    if (!strcmp(reason, "CAPACITY_LESS_THAN_CURRENT_MEMBERS")) return "Số chỗ ít hơn số người đã tham gia.";
    if (!strcmp(reason, "EVENT_ALREADY_FINISHED")) return "Sự kiện đã kết thúc.";
    if (!strcmp(reason, "EVENT_NOT_FOUND")) return "Sự kiện không còn hiển thị với bạn.";
    if (!strcmp(reason, "NOT_EVENT_ORGANIZER")) return "Chỉ người tổ chức có thể thay đổi sự kiện.";
    return "Server chưa xử lý được yêu cầu. Vui lòng thử lại.";
}

static void receive(void *context, const eventora_frame_t *frame) {
    ui_t *ui = context;
    if (!frame) {
        signed_out(ui, "Không kết nối được. Hãy kiểm tra eventora_server và thử lại.");
        return;
    }
    GtkWidget *view = gtk_stack_get_visible_child(GTK_STACK(ui->stack));
    if (frame->kind == EVENTORA_FRAME_KIND_PUSH) {
        if (frame->status_code == 199) {
            signed_out(ui, "Phiên đã kết thúc. Vui lòng đăng nhập lại.");
        } else if (view == ui->dashboard && ui->friends == (frame->status_code < 110)) {
            if (ui->pending == IDLE) ui_show_list(ui, false);
            else ui->refresh = true;
        }
        return;
    }
    action_t action = ui->pending;
    if (action == IDLE) return;
    if (action == LIST && frame->status_code < 400) {
        if (frame->kind == EVENTORA_FRAME_KIND_ITEM) {
            if (ui->remaining > 0) ui_list_item(ui, frame);
        } else {
            ui_list_header(ui, frame);
        }
        if (ui->remaining > 0) return;
    }
    ui->pending = IDLE;
    gtk_widget_set_sensitive(ui->stack, TRUE);
    if (frame->status_code >= 400) {
        GtkWidget *label = view == ui->login ? ui->login_info :
                           view == ui->editor ? ui->editor_info : ui->info;
        ui_notice(label, error_message(frame), true);
        if (action == LOGIN || action == REGISTER) gtk_widget_grab_focus(ui->password);
    } else if (action == LOGIN) {
        gtk_label_set_text(GTK_LABEL(ui->identity), value(frame, "full_name"));
        gtk_widget_set_tooltip_text(ui->identity, value(frame, "full_name"));
        ui_open_events(ui);
    } else if (action == REGISTER) {
        set_registering(ui, false);
        ui_notice(ui->login_info, "Đã tạo tài khoản. Nhập mật khẩu để đăng nhập.", false);
        gtk_widget_grab_focus(ui->password);
    } else if (action == LOGOUT) {
        signed_out(ui, "");
    } else if (action == DETAIL) {
        ui_edit(ui, frame);
    } else if (action == LIST) {
        if (ui->page > 1 && !gtk_widget_get_first_child(ui->list)) ui_show_list(ui, true);
        else if (ui->refresh) ui_show_list(ui, false);
    } else {
        if (action == CREATE) {
            gtk_editable_set_text(GTK_EDITABLE(ui->search), "");
            gtk_drop_down_set_selected(GTK_DROP_DOWN(ui->scope), 0);
        }
        ui_show_list(ui, action == CREATE);
        ui_notice(ui->info, action == CREATE ? "Đã tạo sự kiện." : action == UPDATE ?
                  "Đã lưu thay đổi." : "Đã xóa sự kiện.", false);
    }
}

static void submit(GtkWidget *widget, ui_t *ui) {
    (void)widget;
    const char *fields[] = {"username", text(ui->username), "password", text(ui->password),
                            "full_name", ui->registering ? text(ui->name) : NULL, NULL};
    ui_send(ui, ui->registering ? REGISTER : LOGIN, ui->registering ? "REGISTER" : "LOGIN", fields);
    gtk_editable_set_text(GTK_EDITABLE(ui->password), "");
}

static void toggle(GtkButton *button, ui_t *ui) {
    (void)button;
    set_registering(ui, !ui->registering);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x+w-r, y+r, r, -G_PI_2, 0);
    cairo_arc(cr, x+w-r, y+h-r, r, 0, G_PI_2);
    cairo_arc(cr, x+r, y+h-r, r, G_PI_2, G_PI);
    cairo_arc(cr, x+r, y+r, r, G_PI, G_PI*1.5);
    cairo_close_path(cr);
    cairo_fill(cr);
}

static void calendar(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data) {
    (void)area;
    (void)data;
    cairo_translate(cr, width / 2., height / 2.);
    double scale = MIN(width / 320., height / 250.);
    cairo_scale(cr, scale, scale);
    cairo_set_source_rgb(cr, 0.12, 0.28, 0.35);
    cairo_arc(cr, 0, 0, 122, 0, 2*G_PI);
    cairo_fill(cr);
    cairo_save(cr);
    cairo_rotate(cr, 0.18);
    cairo_set_source_rgb(cr, 0.42, 0.87, 0.76);
    rounded_rect(cr, -88, -85, 198, 171, 22);
    cairo_restore(cr);
    cairo_rotate(cr, -0.11);
    cairo_set_source_rgb(cr, 0.98, 0.99, 1);
    rounded_rect(cr, -108, -76, 198, 171, 22);
    cairo_set_source_rgb(cr, 0.98, 0.57, 0.46);
    rounded_rect(cr, -108, -76, 198, 47, 20);
    cairo_rectangle(cr, -108, -52, 198, 21);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.08, 0.17, 0.25);
    for (int x = -67; x <= 53; x += 116) rounded_rect(cr, x-6, -91, 12, 36, 6);
    for (int i = 0; i < 15; ++i) {
        cairo_set_source_rgb(cr, 0.84, 0.9, 0.93);
        if (i == 8) cairo_set_source_rgb(cr, 0.04, 0.54, 0.46);
        rounded_rect(cr, -84 + 33*(i%5), -10 + 32*(i/5), 19, 19, 6);
    }
    cairo_set_source_rgb(cr, 0.99, 0.84, 0.49);
    cairo_arc(cr, 94, 65, 35, 0, G_PI*2);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.08, 0.17, 0.25);
    cairo_set_line_width(cr, 6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, 80, 64);
    cairo_line_to(cr, 90, 74);
    cairo_line_to(cr, 109, 54);
    cairo_stroke(cr);
}

static GtkWidget *build_login(ui_t *ui) {
    GtkWidget *panel = ui_box(GTK_ORIENTATION_HORIZONTAL, 0, NULL);
    GtkWidget *rail = ui_box(GTK_ORIENTATION_VERTICAL, 20, "rail");
    gtk_widget_set_size_request(rail, 400, -1);
    append(panel, rail);
    GtkWidget *brand = ui_label("Eventora", "brand");
    gtk_widget_set_margin_start(brand, 20);
    append(rail, brand);
    GtkWidget *art = gtk_drawing_area_new();
    gtk_widget_set_vexpand(art, TRUE);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(art), 180);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(art), calendar, NULL, NULL);
    append(rail, art);
    GtkWidget *hero = ui_label("Hẹn nhau,\ncùng tham gia.", "hero");
    gtk_widget_set_margin_start(hero, 20);
    append(rail, hero);
    GtkWidget *tag = ui_label("Lên lịch và gặp gỡ bạn bè.", "accent");
    gtk_widget_set_margin_start(tag, 20);
    gtk_widget_set_margin_bottom(tag, 26);
    append(rail, tag);
    GtkWidget *form = ui_box(GTK_ORIENTATION_VERTICAL, 18, "form");
    gtk_widget_set_size_request(form, 415, -1);
    gtk_widget_set_hexpand(form, TRUE);
    gtk_widget_set_halign(form, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(form, GTK_ALIGN_CENTER);
    append(panel, form);
    ui->welcome = ui_label("", "heading");
    append(form, ui->welcome);
    ui->username = ui_entry("username", 32);
    ui_field(form, "Tên tài khoản", ui->username);
    ui->name = ui_entry("name", 100);
    ui->name_box = ui_field(form, "Họ và tên", ui->name);
    ui->password = gtk_password_entry_new();
    gtk_widget_set_name(ui->password, "password");
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(ui->password), TRUE);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(ui->password), 32);
    g_signal_connect(ui->password, "activate", G_CALLBACK(submit), ui);
    ui_field(form, "Mật khẩu", ui->password);
    ui->login_info = ui_label("", "notice");
    gtk_label_set_wrap(GTK_LABEL(ui->login_info), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(ui->login_info), 36);
    append(form, ui->login_info);
    ui->submit = ui_button("", "submit", "primary", G_CALLBACK(submit), ui);
    append(form, ui->submit);
    ui->toggle = ui_button("", "toggle", "link", G_CALLBACK(toggle), ui);
    append(form, ui->toggle);
    set_registering(ui, false);
    return panel;
}

static void destroy_ui(gpointer data) {
    ui_t *ui = data;
    ui_channel_close(&ui->channel);
    g_free(ui->event_id);
    g_free(ui);
}

GtkWindow *eventora_window_new(GtkApplication *app, const eventora_client_config_t *config) {
    GtkWidget *window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(window), "Eventora");
    gtk_window_set_default_size(GTK_WINDOW(window), 1040, 690);
    gtk_widget_add_css_class(window, "eventora");
    GtkCssProvider *css = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(css, styles);
#else
    gtk_css_provider_load_from_data(css, styles, -1);
#endif
    gtk_style_context_add_provider_for_display(gtk_widget_get_display(window), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    ui_t *ui = g_new0(ui_t, 1);
    g_object_set_data_full(G_OBJECT(window), "eventora", ui, destroy_ui);
    ui->channel = (ui_channel_t){.config = *config, .fd = -1, .receive = receive, .context = ui};
    ui->stack = gtk_stack_new();
    ui->login = build_login(ui);
    ui->dashboard = ui_build_dashboard(ui);
    ui->editor = ui_build_editor(ui);
    gtk_stack_add_named(GTK_STACK(ui->stack), ui->login, "login");
    gtk_stack_add_named(GTK_STACK(ui->stack), ui->dashboard, "dashboard");
    gtk_stack_add_named(GTK_STACK(ui->stack), ui->editor, "editor");
    gtk_window_set_child(GTK_WINDOW(window), ui->stack);
    return GTK_WINDOW(window);
}
