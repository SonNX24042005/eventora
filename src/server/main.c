#define _GNU_SOURCE
#include "eventora/common/config.h"
#include "eventora/common/options.h"
#include "eventora/protocol/protocol.h"
#include "eventora/server/server.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <unistd.h>

static void print_usage(void) {
    printf("Cách dùng: eventora_server " EVENTORA_SERVER_OPTIONS "\n"
           "          eventora_server --help | --version\n");
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("eventora_server %s (%s)\n", EVENTORA_VERSION, eventora_protocol_version());
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        print_usage();
        return 0;
    }
    eventora_options_t options;
    if (!eventora_parse_options(&options, argc, argv, true)) {
        fprintf(stderr, "Tham số server không hợp lệ. TLS cần cả --cert và --key.\n");
        print_usage();
        return 2;
    }
    eventora_server_config_t cfg = eventora_server_config_default();
    if (options.host) cfg.bind_addr = options.host;
    if (options.port) cfg.port = options.port;
    cfg.tls = options.tls;
    cfg.cert_file = options.cert;
    cfg.key_file = options.key;
    if (!eventora_server_config_validate(&cfg)) {
        fprintf(stderr, "Cấu hình server không hợp lệ\n");
        return 1;
    }

    struct rlimit limit;
    if (getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur < cfg.max_clients + 32) {
        limit.rlim_cur = cfg.max_clients + 32;
        if (limit.rlim_cur > limit.rlim_max) {
            limit.rlim_cur = limit.rlim_max;
        }
        if (setrlimit(RLIMIT_NOFILE, &limit) != 0) {
            perror("Không thể tăng giới hạn socket");
        }
    }

    /* Các luồng tạo sau đây thừa hưởng mặt nạ tín hiệu của luồng mạng. */
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR || sigprocmask(SIG_BLOCK, &signals, NULL) < 0) {
        perror("Không thể thiết lập tín hiệu server");
        return 1;
    }
    int stop_fd = signalfd(-1, &signals, SFD_NONBLOCK | SFD_CLOEXEC);
    if (stop_fd < 0) {
        perror("Không thể theo dõi tín hiệu dừng");
        return 1;
    }
    int listener = eventora_server_listen(cfg.bind_addr, cfg.port);
    if (listener < 0) {
        fprintf(stderr, "Không thể lắng nghe tại %s:%u (%s)\n",
                cfg.bind_addr, (unsigned)cfg.port, strerror(errno));
        close(stop_fd);
        return 1;
    }
    if (mkdir("logs", 0750) < 0 && errno != EEXIST) {
        perror("Không thể tạo thư mục ghi log");
    }
    if (mkdir("data", 0700) < 0 && errno != EEXIST) {
        perror("Không thể tạo thư mục dữ liệu");
    }
    int result = eventora_server_run(listener, stop_fd, &cfg);
    close(stop_fd);
    return result;
}
