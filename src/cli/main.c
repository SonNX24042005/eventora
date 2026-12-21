#include "eventora/client/client.h"
#include "eventora/protocol/protocol.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void print_usage(void) {
    printf("Cách dùng: eventora_cli [--version | --help]\n");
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
    if (argc > 1) {
        fprintf(stderr, "Tham số không hợp lệ: %s\n", argv[1]);
        print_usage();
        return 2;
    }

    eventora_client_config_t cfg = eventora_client_config_default();
    if (!eventora_client_config_validate(&cfg)) {
        fprintf(stderr, "Cấu hình client mặc định không hợp lệ\n");
        return 1;
    }

    int fd = eventora_client_connect(&cfg);
    if (fd < 0) {
        fprintf(stderr, "Không thể kết nối tới %s:%u (%s)\n",
                cfg.host, (unsigned)cfg.port, strerror(errno));
        return 1;
    }
    fprintf(stderr, "Đã kết nối TCP tới %s:%u. Nhập lệnh rồi nhấn Enter. QUIT để thoát.\n",
            cfg.host, (unsigned)cfg.port);
    bool ok = eventora_client_run_configured(&fd, &cfg, STDIN_FILENO, stdout);
    if (!ok) {
        perror("Lỗi trao đổi dữ liệu");
    }
    if (fd >= 0) close(fd);
    return ok ? 0 : 1;
}
