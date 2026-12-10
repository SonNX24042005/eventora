#include "window.h"
#include "eventora/common/options.h"
#include <string.h>
#include <signal.h>

static void activate(GtkApplication *app, gpointer data) {
    gtk_window_present(eventora_window_new(app, data));
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    bool help_all = argc == 2 && !strcmp(argv[1], "--help-all");
    if (help_all || (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")))) {
        printf("Cách dùng: eventora_ui " EVENTORA_CLIENT_OPTIONS "\n");
        if (!help_all) return 0;
    }
    /* Giữ các tham số riêng mà GApplication xử lý khi khởi động. */
    bool app_option = help_all || (argc == 2 && (!strcmp(argv[1], "--help-gapplication") ||
                                                !strcmp(argv[1], "--gapplication-service")));
    eventora_client_config_t config;
    if (!eventora_client_options(&config, app_option ? 1 : argc, argv)) {
        fprintf(stderr, "Cách dùng: eventora_ui " EVENTORA_CLIENT_OPTIONS "\n");
        return 2;
    }
    GtkApplication *app = gtk_application_new("org.eventora.Client", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(activate), &config);
    char *app_args[] = {argv[0], NULL};
    int result = g_application_run(G_APPLICATION(app), app_option ? argc : 1, app_option ? argv : app_args);
    g_object_unref(app);
    return result;
}
