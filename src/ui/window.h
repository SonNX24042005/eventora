#ifndef EVENTORA_UI_WINDOW_H
#define EVENTORA_UI_WINDOW_H

#include "eventora/client/client.h"
#include <gtk/gtk.h>

GtkWindow *eventora_window_new(GtkApplication *app, const eventora_client_config_t *config);

#endif
