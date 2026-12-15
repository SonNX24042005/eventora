"""Chạy riêng Memcheck trên server và CLI, không đo độ trễ dưới Valgrind."""
import argparse
from contextlib import ExitStack
from pathlib import Path
import re
import shutil
import signal
import socket
import ssl
import subprocess
import tempfile

from run import HOST, local_server, seed


# Ghi trực tiếp vào stderr. --log-file có thể khiến chính log xuất hiện trong danh sách FD.
MEMCHECK = ["valgrind", "--tool=memcheck", "--leak-check=full", "--show-leak-kinds=all",
            "--errors-for-leak-kinds=all", "--track-fds=yes", "--error-exitcode=97", "--log-fd=2"]
STOP = b"199|PUSH_SESSION_TERMINATED|reason=SERVER_SHUTDOWN\r\n"


def verify_log(path):
    # Valgrind 3.22 có thể trả 0 ngay cả khi chương trình để quên descriptor.
    # integration_server_io tạo tiến trình con. Kiểm tra từng PID trong cùng log.
    expected = {"FILE DESCRIPTORS:": "3 open (3 std) at exit.",
                "in use at exit:": "0 bytes in 0 blocks",
                "ERROR SUMMARY:": "0 errors from 0 contexts"}
    seen = {}
    with path.open(errors="replace") as log:
        for line in log:
            match = re.match(r"^==(\d+)==\s+(.+)", line)
            if not match:
                continue
            pid, message = match.groups()
            for key, value in expected.items():
                if message.startswith(key):
                    if message.split(" (suppressed:")[0].strip() != f"{key} {value}":
                        raise RuntimeError(f"{message} · Xem {path}")
                    seen.setdefault(pid, set()).add(key)
    if not seen or any(keys != expected.keys() for keys in seen.values()):
        raise RuntimeError(f"Thiếu tổng kết Memcheck. Xem {path}")
    print(f"{path.name} · 0 lỗi · 0 byte còn cấp phát · chỉ còn 3 descriptor chuẩn", flush=True)


def exercise_tests(build, logs, tests):
    logs.mkdir(exist_ok=True)
    for name in tests:
        log = logs / f"{name}.log"
        with tempfile.TemporaryDirectory(prefix="eventora-test-") as root, log.open("wb") as output:
            result = subprocess.run([*MEMCHECK, build / name], cwd=root, stdout=output,
                                    stderr=subprocess.STDOUT, timeout=180)
        if result.returncode:
            raise RuntimeError(f"{name} dừng với mã {result.returncode}. Xem {log}")
        verify_log(log)


def exercise_cli(build, root, port, log, tls):
    args = ["--tls", "--ca", "server.pem"] if tls else []
    commands = (b"LOGIN|username=load_1|password=LocalFixture123\nGET_EVENTS|scope=MINE\n"
                b"UPDATE_EVENT|event_id=1|location=Phong A2\n"
                b"INVITE_TO_EVENT|event_id=1|user_id=3\nLOGOUT\nQUIT\n")
    with log.open("wb") as err:
        proc = subprocess.run([*MEMCHECK, build / "eventora_cli", "--port", str(port), *args],
                              input=commands, cwd=root, stdout=subprocess.PIPE, stderr=err, timeout=180)
    if proc.returncode:
        raise RuntimeError(f"CLI dừng với mã {proc.returncode}. Xem {log}")
    lines = proc.stdout.splitlines()
    if not (len(lines) == 7 and lines[0].startswith(b"200|OK|user_id=1|") and
            lines[1].endswith(b"|count=1") and lines[2].startswith(b"ITEM|event_id=1|") and
            b"|location=Phong A2|" in lines[3] and
            lines[4] == b"201|CREATED|event_id=1|user_id=3|status=INVITED" and
            lines[5:] == [b"200|OK", b"200|BYE"]):
        raise RuntimeError(f"Phản hồi CLI ngoài dự kiến. {lines!r}")
    verify_log(log)


def open_peer(stack, port, ctx):
    sock = stack.enter_context(socket.create_connection((HOST, port), timeout=180))
    if ctx:
        sock = stack.enter_context(ctx.wrap_socket(sock, server_hostname=HOST, suppress_ragged_eofs=False))
    return sock, stack.enter_context(sock.makefile("rb"))


def exercise_server(build, root, logs, tls):
    name = "tls" if tls else "tcp"
    stop = signal.SIGINT if tls else signal.SIGTERM
    server_log = logs / f"server-{name}.log"
    ctx, args = None, []
    if tls:
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
                        "-nodes", "-days", "1", "-subj", "/CN=localhost", "-addext", f"subjectAltName=IP:{HOST}",
                        "-keyout", "server.key", "-out", "server.pem"], cwd=root, check=True, timeout=15,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        ctx = ssl.create_default_context(cafile=str(root / "server.pem"))
        args = ["--tls", "--cert", "server.pem", "--key", "server.key"]

    print(f"{name} · kiểm tra {stop.name} · {server_log}", flush=True)
    with ExitStack() as clients:
        with local_server(build / "eventora_server", root, launcher=MEMCHECK, tls_args=args,
                          log_path=server_log, timeout=60, stop_signal=stop) as (_, port):
            exercise_cli(build, root, port, logs / f"cli-{name}.log", tls)
            member, reader = open_peer(clients, port, ctx)
            member.sendall(b"LOGIN|username=load_2|password=LocalFixture123\n")
            if not reader.readline().startswith(b"200|OK|user_id=2|"):
                raise RuntimeError("Không tạo được phiên thành viên")

            # Gửi xong cả nhóm trước khi đọc để nhiều phiên đồng thời có việc chờ.
            peers = [(member, reader)] + [open_peer(clients, port, ctx) for _ in range(7)]
            for sock, _ in peers:
                sock.sendall(b"PING\n" * 40)
            for _, stream in peers:
                for _ in range(40):
                    if stream.readline() != b"200|PONG\r\n":
                        raise RuntimeError("Thiếu phản hồi PONG")

            # Bỏ dở một dòng TCP hoặc gửi sai bắt tay TLS. Phiên khác vẫn phải hoạt động.
            with socket.create_connection((HOST, port), timeout=10) as dropped:
                dropped.sendall(b"PING\nGET_EVE" if not tls else b"PING\n")
            idle = clients.enter_context(socket.create_connection((HOST, port), timeout=10)) if tls else None
            member.sendall(b"PING\n")
            if reader.readline() != b"200|PONG\r\n":
                raise RuntimeError("Server không phục vụ được phiên còn lại")

        # local_server vừa gửi tín hiệu và chờ tiến trình thoát, các client vẫn mở.
        for _, stream in peers:
            if stream.readline() != STOP or stream.read(1):
                raise RuntimeError("Thiếu thông báo dừng server hoặc chưa đóng phiên")
        if idle and idle.recv(1):
            raise RuntimeError("Phiên chưa bắt tay TLS nhận dữ liệu ứng dụng")
    verify_log(server_log)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--tests", nargs="+", help="Các chương trình kiểm thử C do CMake cung cấp")
    args = parser.parse_args()
    build = args.build.resolve()
    for tool in ("valgrind", "openssl"):
        if not shutil.which(tool):
            parser.error(f"Thiếu {tool} trong PATH. Xem docs/RESOURCE_CHECK.md")
    logs = build / "memcheck"
    logs.mkdir(exist_ok=True)
    if args.tests:
        exercise_tests(build, logs / "unit", args.tests)
    for tls in (False, True):
        with tempfile.TemporaryDirectory(prefix="eventora-memcheck-") as tmp:
            root = Path(tmp)
            # Tạo dữ liệu bằng chính server, giữ nguyên cấu hình PBKDF2 khi đăng nhập.
            with local_server(build / "eventora_server", root) as (_, port):
                seed(root, port, 2, 1)
            exercise_server(build, root, logs, tls)


if __name__ == "__main__":
    main()
