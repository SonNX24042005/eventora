#include "eventora/client/client.h"
#include "eventora/protocol/protocol.h"

#include "eventora/common/options.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void print_usage(void) {
    printf("Cách dùng: eventora_cli " EVENTORA_CLIENT_OPTIONS "\n"
           "          eventora_cli --help | --version\n");
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("eventora_cli %s (%s)\n", eventora_client_version(), eventora_protocol_version());
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        print_usage();
        return 0;
    }
    eventora_client_config_t cfg;
    if (!eventora_client_options(&cfg, argc, argv)) {
        fprintf(stderr, "Tham số client không hợp lệ. Chỉ dùng --ca cùng --tls.\n");
        print_usage();
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);

    int fd = eventora_client_connect(&cfg);
    if (fd < 0) {
        fprintf(stderr, "Không thể kết nối tới %s:%u (%s)\n",
                cfg.host, (unsigned)cfg.port, strerror(errno));
        return 1;
    }
    fprintf(stderr, "%s %s:%u. Nhập lệnh rồi nhấn Enter. QUIT để thoát.\n",
            cfg.tls ? "Đang xác thực TLS với" : "Đã kết nối TCP tới", cfg.host, (unsigned)cfg.port);
    bool ok = eventora_client_run_configured(&fd, &cfg, STDIN_FILENO, stdout);
    if (!ok) {
        if (cfg.tls && errno == EACCES)
            fprintf(stderr, "Không xác thực được TLS. Kiểm tra CA, chứng chỉ và tên hoặc IP của server.\n");
        else perror(cfg.tls ? "Lỗi kết nối TLS" : "Lỗi trao đổi dữ liệu");
    }
    if (fd >= 0) close(fd);
    return ok ? 0 : 1;
}
