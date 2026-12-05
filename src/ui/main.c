#include "window.h"
#include <signal.h>

static void activate(GtkApplication *app, gpointer data) {
    gtk_window_present(eventora_window_new(app, data));
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    eventora_client_config_t config = eventora_client_config_default();
    GtkApplication *app = gtk_application_new("org.eventora.Client", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(activate), &config);
    int result = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return result;
}
