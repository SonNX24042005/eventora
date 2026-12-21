#ifndef EVENTORA_UI_CHANNEL_H
#define EVENTORA_UI_CHANNEL_H

#include "eventora/client/client.h"
#include <glib.h>

typedef struct {
    eventora_client_config_t config;
    eventora_rx_buf_t incoming;
    int fd;
    guint watch;
    /* Chỉ gọi trên luồng chính. NULL báo mất kết nối. */
    void (*receive)(void *, const eventora_frame_t *);
    void *context;
} ui_channel_t;

bool ui_channel_send(ui_channel_t *channel, const eventora_frame_t *request);
void ui_channel_close(ui_channel_t *channel);

#endif
