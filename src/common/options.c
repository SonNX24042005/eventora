#include "eventora/common/options.h"

#include <stdlib.h>
#include <string.h>

bool eventora_parse_options(eventora_options_t *out, int argc, char **argv, bool server) {
    *out = (eventora_options_t){0};
    for (int i = 1; i < argc; ++i) {
        const char *name = argv[i];
        if (!strcmp(name, "--tls")) {
            if (out->tls) return false;
            out->tls = true;
            continue;
        }
        if (++i == argc || !*argv[i] || argv[i][0] == '-') return false;
        const char *value = argv[i];
        if (!strcmp(name, "--port") && !out->port) {
            if (strspn(value, "0123456789") != strlen(value)) return false;
            unsigned long port = strtoul(value, NULL, 10);
            if (!port || port > UINT16_MAX) return false;
            out->port = (uint16_t)port;
        } else if (!strcmp(name, server ? "--bind" : "--host") && !out->host) {
            out->host = value;
        } else if (server && !strcmp(name, "--cert") && !out->cert) {
            out->cert = value;
        } else if (server && !strcmp(name, "--key") && !out->key) {
            out->key = value;
        } else if (!server && !strcmp(name, "--ca") && !out->ca) {
            out->ca = value;
        } else return false;
    }
    if (!out->tls) return !out->cert && !out->key && !out->ca;
    return !server || (out->cert && out->key);
}
