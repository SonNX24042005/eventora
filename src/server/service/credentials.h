#ifndef EVENTORA_CREDENTIALS_H
#define EVENTORA_CREDENTIALS_H

#include "eventora/server/storage.h"
#include <stdbool.h>

bool eventora_password_set(eventora_user_t *user, const char *password, unsigned iterations);
bool eventora_password_verify(const eventora_user_t *user, const char *password, bool *match);

#endif
