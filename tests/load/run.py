"""Chạy load_tester với một server Eventora riêng cho từng lượt trên Linux."""
import argparse
import csv
import io
import math
from pathlib import Path
import resource
import select
import signal
import socket
import sqlite3
import subprocess
import tempfile
import time
from contextlib import closing, contextmanager


HOST = "127.0.0.1"
MIXED = {"PING", "GET_EVENTS", "GET_EVENT_DETAIL", "CREATE_EVENT", "UPDATE_EVENT",
         "SEND_FRIEND_REQUEST", "INVITE_TO_EVENT"}


@contextmanager
def local_server(binary, root, *, launcher=(), tls_args=(), log_path=None,
                 timeout=10, stop_signal=signal.SIGTERM):
    with socket.create_server((HOST, 0)) as sock:
        port = sock.getsockname()[1]
    protocol = "TLS" if tls_args else "TCP"
    with (log_path or root / "server.err").open("w+") as log:
        server = subprocess.Popen([*launcher, binary, "--bind", HOST, "--port", str(port), *tls_args], cwd=root,
                                  stdout=subprocess.PIPE, stderr=log)
        try:
            if (not select.select([server.stdout], [], [], timeout)[0] or
                    f"{protocol} tại {HOST}:{port}".encode() not in server.stdout.readline()):
                log.seek(0)
                raise RuntimeError(f"Server không khởi động được. {log.read(1024)}")
            yield server, port
        finally:
            server.send_signal(stop_signal)
            try:
                server.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
                raise
            finally:
                server.stdout.close()
        if server.returncode:
            raise RuntimeError(f"Server dừng bất thường ({server.returncode})")


def seed(root, port, sessions, targets):
    # Dùng chính REGISTER để lấy cấu hình băm mặc định của bản đang thử.
    # Các tài khoản giả trong SQLite tạm dùng chung bản ghi mật khẩu này.
    with socket.create_connection((HOST, port), timeout=10) as sock, sock.makefile("rb") as stream:
        sock.sendall(b"REGISTER|username=load_1|full_name=Load test|password=LocalFixture123\nQUIT\n")
        if stream.readline() != b"201|CREATED|user_id=1\r\n" or stream.readline() != b"200|BYE\r\n":
            raise RuntimeError("Không tạo được tài khoản mẫu")
    now = int(time.time())
    with closing(sqlite3.connect(root / "data/eventora.db")) as db, db:
        db.execute("PRAGMA foreign_keys=ON")
        db.executemany(
            "INSERT INTO users(username,full_name,password_hash,salt,pbkdf2_iterations,created_at,updated_at)"
            " SELECT ?,full_name,password_hash,salt,pbkdf2_iterations,created_at,updated_at"
            " FROM users WHERE user_id=1", [(f"load_{i}",) for i in range(2, sessions + targets + 2)])
        db.executemany(
            "INSERT INTO events(event_id,creator_id,title,location,start_time,end_time,visibility,"
            "created_at,updated_at) VALUES(?,?,'Hoc TCP','B1-101',?,?,'PUBLIC',?,?)",
            [(i, i, now+3600, now+7200, now, now) for i in range(1, sessions+1)])
        db.execute("INSERT INTO event_participants(event_id,user_id,role,status,created_at,updated_at)"
                   " SELECT event_id,creator_id,'ORGANIZER','ACCEPTED',?,? FROM events", (now, now))
        # Mỗi phiên có một bạn để mời và các tài khoản khác để gửi yêu cầu kết bạn.
        db.executemany(
            "INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)"
            " VALUES(?,?,'ACCEPTED',?,?)",
            [(i, sessions+1, now, now) for i in range(1, sessions+1)])
        return db.execute("SELECT pbkdf2_iterations FROM users WHERE user_id=1").fetchone()[0]


def fd_count(server):
    return len(list(Path(f"/proc/{server.pid}/fd").iterdir()))


def evaluate(scenario, clients, seconds, rows, smoke):
    commands = {row["command"]: row for row in rows}
    required = {"A": {"PING"}, "B": {"LOGIN", "PING", "GET_EVENT_DETAIL"},
                "C": MIXED, "D": MIXED | {"SPLIT", "BATCH20"}}[scenario]
    if set(commands) != required or len(commands) != len(rows):
        raise RuntimeError(f"Thiếu hoặc thừa lệnh ở {scenario}. {set(commands) ^ required}")
    failures = []
    errors = total = 0
    for name, row in commands.items():
        ok, busy, bad = (int(row[key]) for key in ("ok", "busy", "errors"))
        attempts = ok + busy + bad
        if not ok or (busy and name != "LOGIN"):
            failures.append(f"{name} thiếu kết quả hợp lệ")
        if name == "LOGIN" and attempts != clients:
            failures.append("Thiếu kết quả đăng nhập")
        if scenario == "A" and (bad or attempts != clients * seconds):
            failures.append("Không giữ đủ kết nối")
        if name in ("BATCH20", "SPLIT") and (bad or (name == "BATCH20" and ok % 20)):
            failures.append(f"{name} sai phản hồi")
        if scenario == "B" and bad:
            failures.append(f"{name} lỗi ngoài dự kiến")
        if name in MIXED and scenario != "A":
            total += attempts
            errors += bad
            if ok and not smoke and float(row["p95_ms"]) >= 50:
                failures.append(f"{name} p95 >= 50 ms")
    if total and errors * 1000 >= total:
        failures.append("Lỗi ngoài dự kiến >= 0,1%")
    return failures


def print_summary(scenario, rows):
    main = [row for row in rows if row["command"] in ({"LOGIN"} if scenario == "B" else MIXED)]
    seconds = float(main[0]["seconds"])
    ok, busy, bad = (sum(int(row[k]) for row in main) for k in ("ok", "busy", "errors"))
    attempts = ok + busy + bad
    if seconds <= 0 or not attempts:
        raise RuntimeError("Không đủ dữ liệu đo")
    print(f"Tải chính · {ok}/{attempts} thành công · {ok/seconds:.2f} yêu cầu/s · "
          f"{busy} lần bận · {bad/attempts:.3%} lỗi ngoài dự kiến")


def run(args, scenario, clients):
    seconds = args.hold if scenario == "A" else args.seconds
    if args.smoke:
        seconds = 1
    sessions = clients + {"B": 1, "D": 2}.get(scenario, 0)
    print(f"\n{scenario} · {clients} client chính · {sessions} kết nối", flush=True)
    with tempfile.TemporaryDirectory(prefix="eventora-load-") as tmp:
        root = Path(tmp)
        with local_server(args.build / "eventora_server", root) as (server, port):
            iterations = 0
            if scenario != "A":
                targets = math.ceil(seconds * 1000 / (args.interval_ms * 7)) + 1
                iterations = seed(root, port, sessions, targets)
            before = fd_count(server)
            result = subprocess.run([args.build / "load_tester", scenario, str(port), str(clients),
                                     str(seconds), str(args.interval_ms)], cwd=root, timeout=seconds+180,
                                    stdout=subprocess.PIPE, text=True)
            if result.returncode not in (0, 1):
                raise RuntimeError(f"Lượt {scenario} bị gián đoạn, mã {result.returncode}")
            rows = list(csv.DictReader(io.StringIO(result.stdout)))
            print(result.stdout.strip(), flush=True)
            failures = evaluate(scenario, clients, seconds, rows, args.smoke)
            print_summary(scenario, rows)
            # Cho vòng lặp server thời gian xử lý EOF của các kết nối vừa đóng.
            deadline = time.monotonic() + 5
            while fd_count(server) > before and time.monotonic() < deadline:
                time.sleep(0.05)
            after = fd_count(server)
            if scenario == "A" and after > before:
                failures.append(f"Số descriptor tăng từ {before} lên {after}")
            if server.poll() is not None:
                raise RuntimeError("Server đã dừng trong lúc đo")
    print(f"FD {before} → {after}. " + (", ".join(failures) if failures else "Đạt"), flush=True)
    return [dict(scenario=scenario, clients=clients, connections=sessions, iterations=iterations,
                 interval_ms=args.interval_ms if scenario in "CD" else 0,
                 fd_before=before, fd_after=after, **row) for row in rows], failures


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"), help="Thư mục chứa hai tệp thực thi")
    parser.add_argument("--scenario", choices=("A", "B", "C", "D", "all"), default="all")
    parser.add_argument("--clients", type=int, default=100, help="Số phiên chính cho B, C và D")
    parser.add_argument("--seconds", type=int, default=60, help="Thời gian mỗi lượt C và D")
    parser.add_argument("--hold", type=int, default=5, help="Số giây giữ kết nối ở mỗi mức A")
    parser.add_argument("--interval-ms", type=int, default=500, help="Khoảng cách giữa hai thao tác mỗi phiên C/D")
    parser.add_argument("--smoke", action="store_true", help="Thử ngắn để kiểm tra công cụ, bỏ ngưỡng thời gian")
    parser.add_argument("--output", type=Path, help="Ghi kết quả CSV vào tệp mới")
    args = parser.parse_args()
    args.build = args.build.resolve()
    if not (100 <= args.clients <= 1000 and 1 <= args.seconds <= 600 and
            1 <= args.hold <= 600 and 50 <= args.interval_ms <= 1000):
        parser.error("Cần 100–1000 client, 1–600 giây và khoảng cách 50–1000 ms")
    if args.smoke:
        args.clients, args.interval_ms = 4, 100
        print("Chạy thử ngắn để kiểm tra công cụ, không dùng làm số liệu nghiệm thu.")
    cases = "ABCD" if args.scenario == "all" else args.scenario
    # Chỉ điều chỉnh tiến trình thử tải và các tiến trình con, giữ nguyên giới hạn cứng.
    required = (2000 if "A" in cases and not args.smoke else args.clients + 2) + 16
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    if hard != resource.RLIM_INFINITY and hard < required:
        parser.error(f"Giới hạn tệp mở là {hard}, lượt thử này cần ít nhất {required}")
    if soft != resource.RLIM_INFINITY and soft < required:
        resource.setrlimit(resource.RLIMIT_NOFILE, (required, hard))
    failed = False
    with (args.output.open("x", newline="", encoding="utf8") if args.output else io.StringIO()) as output:
        writer = None
        for case in cases:
            counts = [100, 500, 1000, 2000] if case == "A" and not args.smoke else [args.clients]
            for count in counts:
                rows, failures = run(args, case, count)
                if not writer:
                    writer = csv.DictWriter(output, fieldnames=list(rows[0]), lineterminator="\n")
                    writer.writeheader()
                writer.writerows(rows)
                output.flush()
                failed |= bool(failures)
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
