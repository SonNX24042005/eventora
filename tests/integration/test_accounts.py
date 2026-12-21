"""Kiểm thử giao thức tài khoản qua TCP với SQLite trong thư mục tạm."""
import hashlib
from pathlib import Path
import select
import socket
from concurrent.futures import ThreadPoolExecutor
import sqlite3
import subprocess
import sys
import tempfile
import time
import unittest


SERVER = Path(sys.argv.pop(1)).resolve() if __name__ == "__main__" else None
PASSWORD = " DemoTest#123 "
AN = f"LOGIN|username=an_01|password={PASSWORD}"
BINH = f"LOGIN|username=Binh|password={PASSWORD}"


class Client:
    def __init__(self, port):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=8)
        self.reader = self.sock.makefile("rb")

    def send(self, *commands):
        self.sock.sendall(("\n".join(commands) + "\n").encode())

    def read(self):
        line = self.reader.readline()
        if not line.endswith(b"\r\n"):
            raise AssertionError(f"Thiếu phản hồi CRLF: {line!r}")
        return line[:-2].decode()

    def request(self, command):
        self.send(command)
        return self.read()

    def close(self):
        self.reader.close()
        self.sock.close()


class CoreClient:
    """Chạy lõi C với stdin mở để kiểm tra phản hồi khi chưa gõ xong lệnh."""

    def __init__(self, port):
        self.process = subprocess.Popen([SERVER, "--client", str(port)], stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, bufsize=0)

    def type(self, text):
        self.process.stdin.write(text.encode())

    def read(self):
        ready, _, _ = select.select([self.process.stdout], [], [], 8)
        if not ready:
            raise AssertionError("Client không nhận được bản tin khi stdin vẫn mở")
        return self.process.stdout.readline().decode().rstrip("\n")

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
        self.process.communicate(timeout=5)


class ClientPush(unittest.TestCase):
    def test_guest_reconnects_after_split_timeout(self):
        # Mô phỏng đồng hồ của server hết hạn ngay khi khách đang gõ.
        with socket.create_server(("127.0.0.1", 0)) as listener:
            listener.settimeout(5)
            cli = CoreClient(listener.getsockname()[1])
            self.addCleanup(cli.close)
            with listener.accept()[0] as first:
                cli.type("PI")
                first.sendall(b"199|PUSH_SESSION_")
                first.sendall(b"TERMINATED|reason=IDLE_TIMEOUT\r\n")
                self.assertEqual(cli.read(), "199|PUSH_SESSION_TERMINATED|reason=IDLE_TIMEOUT")
                first.settimeout(5)
                self.assertEqual(first.recv(1), b"")
            cli.type("NG\n")
            with listener.accept()[0] as second:
                second.settimeout(5)
                with second.makefile("rb") as reader:
                    self.assertEqual(reader.readline(), b"PING\n")
                second.sendall(b"200|PONG\r\n199|PUSH_SESSION_TERMINATED|reason=SERVER_SHUTDOWN\r\n")
                self.assertEqual(cli.read(), "200|PONG")
                self.assertEqual(cli.read(), "199|PUSH_SESSION_TERMINATED|reason=SERVER_SHUTDOWN")
                self.assertEqual(cli.process.wait(timeout=5), 0)


class ServerCase(unittest.TestCase):
    server = SERVER

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.start_server()
        self.db = sqlite3.connect(self.path / "test.db", isolation_level=None)
        self.addCleanup(self.db.close)
        self.an = self.connect()

    def start_server(self):
        self.process = subprocess.Popen([self.server, "--serve"], cwd=self.path,
                                        stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.addCleanup(self.stop, self.process)
        self.port = int(self.process.stdout.readline().rsplit(b":", 1)[-1])

    def stop(self, process):
        if process.returncode is not None:
            return
        process.terminate()
        _, errors = process.communicate(timeout=10)
        self.assertEqual(process.returncode, 0, errors.decode())
        log = (self.path / "test.log").read_text()
        for secret in ("DemoTest", "NewPass", "password=", "old_password=", "new_password="):
            self.assertNotIn(secret, log)
            self.assertNotIn(secret.encode(), errors)

    def connect(self):
        client = Client(self.port)
        self.addCleanup(client.close)
        return client

    def register(self, name="An_01"):
        line = self.an.request(f"REGISTER|username= {name} |password={PASSWORD}"
                               "|full_name= Nguyễn An |email= an@example.com ")
        self.assertTrue(line.startswith("201|CREATED|user_id="), line)
        return int(line.split("=")[1])


class Accounts(ServerCase):
    def test_validation_and_state_order(self):
        for cmd in ("LOGOUT", "GET_PROFILE", "UPDATE_PROFILE", "CHANGE_PASSWORD", "GET_EVENTS"):
            self.assertEqual(self.an.request(cmd + "|bad=x"), "401|AUTHENTICATION_REQUIRED")
        self.assertEqual(self.an.request("FAKE"), "400|UNKNOWN_COMMAND")
        register = "REGISTER|username=An_01|password=abc12345|full_name=An"
        for cmd, field in [
            ("REGISTER", "username"), ("REGISTER|username=Ab", "username"),
            ("REGISTER|username=An-01", "username"), ("LOGIN|username=abc", "password"),
            ("REGISTER|username=abc|password=1234567", "password"),
            ("REGISTER|username=abc|password=abcdefgh\u0085", "password"),
            ("REGISTER|username=abc|password=" + "á"*65, "password"),
            ("LOGIN|username=abc|password=one\\ttwo", "password"),
            ("REGISTER|username=abc|password=abc12345", "full_name"),
            (register + "\\n", "full_name"), (register + "|admin=1", "admin"),
            (register + "|email=ab@@c.com", "email"), (register + "|email=a@b", "email"),
            (register + "|email=a@b.", "email"), (register + "|email=a b@d.vn", "email"),
        ]:
            self.assertEqual(self.an.request(cmd), f"400|INVALID_FIELD|field={field}")
        self.assertEqual(self.register(), 1)
        self.assertEqual(self.an.request(register), "409|USERNAME_ALREADY_EXISTS")
        self.assertEqual(self.an.request("GET_PROFILE"), "401|AUTHENTICATION_REQUIRED")
        self.assertEqual(self.an.request(AN.strip()), "401|INVALID_CREDENTIALS")
        self.assertTrue(self.an.request(AN).startswith("200|OK|user_id=1|username=An_01|"))
        for cmd in ("LOGIN", "REGISTER"):
            self.assertEqual(self.an.request(cmd), "400|ALREADY_AUTHENTICATED")
        for cmd, field in [
            ("GET_PROFILE|user_id=1|username=foo", "username"),
            ("GET_PROFILE|user_id=0", "user_id"), ("GET_PROFILE|user_id=+1", "user_id"),
            ("GET_PROFILE|user_id=9223372036854775808", "user_id"),
            ("UPDATE_PROFILE|user_id=2", "user_id"), ("UPDATE_PROFILE|full_name= A ", "full_name"),
            ("UPDATE_PROFILE|bio=" + "ế"*256, "bio"), ("CHANGE_PASSWORD|old_password=", "old_password"),
            ("CHANGE_PASSWORD|old_password=x|new_password=short", "new_password"),
            ("LOGOUT|id=2", "id"), ("QUIT|bad=1", "bad")
        ]:
            self.assertEqual(self.an.request(cmd), f"400|INVALID_FIELD|field={field}")
        self.assertEqual(self.an.request("UPDATE_PROFILE"), "400|NOTHING_TO_UPDATE")
        self.assertEqual(self.an.request("GET_PROFILE|user_id=9"), "404|USER_NOT_FOUND")

    def test_password_and_pipelining(self):
        self.register()
        def credentials():
            return self.db.execute("SELECT password_hash,salt,pbkdf2_iterations FROM users").fetchone()
        digest, salt, rounds = credentials()
        self.assertEqual((len(digest), len(salt), rounds), (32, 16, 600000))
        self.assertEqual(digest, hashlib.pbkdf2_hmac("sha256", PASSWORD.encode(), salt, rounds))
        self.an.send(AN, "UPDATE_PROFILE|bio=  Hà Nội\\nC++\\|C |email= ", "GET_PROFILE|user_id=1")
        self.assertIn("pending_join_requests=0", self.an.read())
        profile = self.an.read()
        self.assertEqual(profile, self.an.read())
        for key in ("password_hash", "salt", "pbkdf2_iterations", "locked_until", "failed_login_count"):
            self.assertNotIn(f"|{key}=", profile)
        self.assertIn("full_name=Nguyễn An|bio=Hà Nội\\nC++\\|C|", profile)
        self.assertTrue(profile.endswith("|relation=SELF|email=|online_status=ONLINE"))
        self.assertIsNone(self.db.execute("SELECT email FROM users").fetchone()[0])
        self.assertIn("|bio=|", self.an.request("UPDATE_PROFILE|full_name=Trần An|bio="))
        change = f"CHANGE_PASSWORD|old_password={PASSWORD}|new_password="
        self.assertEqual(self.an.request(change + PASSWORD), "422|PASSWORD_UNCHANGED")
        self.assertEqual(self.an.request(change + "NewPass#1"), "200|OK")
        self.assertNotEqual(credentials()[1], salt)
        self.an.send("LOGOUT", "GET_PROFILE", AN, "LOGIN|username=an_01|password=NewPass#1",
                     "QUIT", "PING")
        self.assertEqual(self.an.read(), "200|OK")
        self.assertEqual(self.an.read(), "401|AUTHENTICATION_REQUIRED")
        self.assertEqual(self.an.read(), "401|INVALID_CREDENTIALS")
        self.assertIn("full_name=Trần An", self.an.read())
        self.assertEqual(self.an.read(), "200|BYE")
        self.assertEqual(self.an.reader.read(), b"")

    def test_profile_update_rollback(self):
        self.register()
        self.assertIn("user_id=1", self.an.request(AN))
        self.db.execute("CREATE TRIGGER reject_change AFTER UPDATE OF full_name ON users "
                        "BEGIN SELECT RAISE(ABORT, 'test'); END")
        self.assertEqual(self.an.request("UPDATE_PROFILE|full_name=Thử lại|email="),
                         "500|INTERNAL_ERROR")
        profile = self.an.request("GET_PROFILE")
        self.assertIn("|full_name=Nguyễn An|", profile)
        self.assertIn("|email=an@example.com|", profile)
        self.db.execute("DROP TRIGGER reject_change")
        self.assertIn("|full_name=Thử lại|", self.an.request("UPDATE_PROFILE|full_name=Thử lại"))

    def test_lockout_and_rehash(self):
        self.register()
        # Mô phỏng tài khoản từng dùng số vòng thấp ở phiên bản cũ.
        salt = bytes(range(16))
        digest = hashlib.pbkdf2_hmac("sha256", PASSWORD.encode(), salt, 1000)
        self.db.execute("UPDATE users SET password_hash=?,salt=?,pbkdf2_iterations=1000", (digest, salt))
        for client in (self.an, self.connect()):
            client.send(*(["LOGIN|username=an_01|password=wrong"] * 5), "PING")
            for _ in range(5):
                self.assertEqual(client.read(), "401|INVALID_CREDENTIALS")
            self.expect_limit(client)
        other = self.connect()
        self.assertRegex(other.request(AN), r"^403\|ACCOUNT_LOCKED\|retry_after=[1-9][0-9]*$")
        self.assertEqual(self.db.execute("SELECT failed_login_count FROM users").fetchone(), (0,))
        self.db.execute("UPDATE users SET locked_until=1")
        self.assertEqual(other.request("LOGIN|username=unknown|password=bad"), "401|INVALID_CREDENTIALS")
        self.assertIn("username=An_01", other.request(AN))
        self.assertEqual(self.db.execute("SELECT locked_until,pbkdf2_iterations FROM users").fetchone(),
                         (0, 600000))
        for _ in range(5):
            self.assertEqual(other.request("CHANGE_PASSWORD|old_password=no|new_password=NewPass#1"),
                             "403|OLD_PASSWORD_INCORRECT")
        self.expect_limit(other)

    def expect_limit(self, client):
        self.assertEqual(client.read(), "199|PUSH_SESSION_TERMINATED|reason=TOO_MANY_FAILED_ATTEMPTS")
        self.assertEqual(client.reader.read(), b"")

    def test_restart_keeps_lock_but_drops_sessions(self):
        self.register()
        self.register("Binh")
        self.assertIn("user_id=2", self.an.request(BINH))
        self.db.execute("UPDATE users SET failed_login_count=9 WHERE user_id=1")
        other = self.connect()
        self.assertEqual(other.request("LOGIN|username=an_01|password=sai"), "401|INVALID_CREDENTIALS")
        self.stop(self.process)
        self.assertEqual(self.an.read(), "199|PUSH_SESSION_TERMINATED|reason=SERVER_SHUTDOWN")
        self.assertEqual(self.an.reader.read(), b"")
        self.start_server()
        fresh = self.connect()
        self.assertEqual(fresh.request("GET_PROFILE"), "401|AUTHENTICATION_REQUIRED")
        self.assertRegex(fresh.request(AN), r"^403\|ACCOUNT_LOCKED\|retry_after=[1-9][0-9]*$")
        self.assertIn("user_id=2", fresh.request(BINH))
        self.assertIn("relation=SELF", fresh.request("GET_PROFILE"))

    def test_concurrent_sessions(self):
        self.register()
        other = self.connect()
        with ThreadPoolExecutor(max_workers=2) as pool:
            futures = [pool.submit(client.request, AN) for client in (self.an, other)]
            for result in futures:
                self.assertIn("username=An_01", result.result())
        # Phiên cũ nhận thông báo và EOF. Chỉ một kết nối còn được xem hồ sơ.
        replaced = "199|PUSH_SESSION_TERMINATED|reason=LOGGED_IN_ELSEWHERE"
        for client in (self.an, other):
            try:
                client.send("GET_PROFILE")
            except BrokenPipeError:
                pass
        answers = [self.an.read(), other.read()]
        self.assertEqual(answers.count(replaced), 1)
        self.assertEqual(sum("relation=SELF" in line for line in answers), 1)

    def test_simultaneous_registration(self):
        cmd = f"REGISTER|username=An_01|password={PASSWORD}|full_name=Nguyễn An"
        with ThreadPoolExecutor(max_workers=2) as pool:
            results = list(pool.map(lambda client: client.request(cmd), [self.an, self.connect()]))
        self.assertCountEqual(results, ["201|CREATED|user_id=1", "409|USERNAME_ALREADY_EXISTS"])

    def test_push_during_partial_command(self):
        self.register()
        self.register("Binh")
        self.register("Chi")
        self.db.execute("INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)"
                        " VALUES(1,2,'ACCEPTED',1,1),(1,3,'PENDING',1,1)")
        chi = self.connect()
        self.assertIn("user_id=3", chi.request(f"LOGIN|username=Chi|password={PASSWORD}"))
        binh = CoreClient(self.port)
        self.addCleanup(binh.close)
        binh.type(BINH + "\n")
        self.assertIn("user_id=2", binh.read())
        binh.type("PI")
        self.assertIn("user_id=1", self.an.request(AN))
        status = "103|PUSH_FRIEND_STATUS|user_id=1|username=An_01|status="
        self.assertEqual(binh.read(), status + "ONLINE|last_seen=0")
        binh.type("NG\n")
        self.assertEqual(binh.read(), "200|PONG")
        self.assertEqual(chi.request("PING"), "200|PONG")

        # Giao dịch bị hủy không được phát OFFLINE.
        self.db.execute("CREATE TRIGGER cancel_logout AFTER UPDATE OF last_seen ON users "
                        "BEGIN SELECT RAISE(ABORT, 'test'); END")
        self.assertEqual(self.an.request("LOGOUT"), "500|INTERNAL_ERROR")
        self.db.execute("DROP TRIGGER cancel_logout")
        binh.type("PING\n")
        self.assertEqual(binh.read(), "200|PONG")
        self.assertEqual(self.an.request("LOGOUT"), "200|OK")
        self.assertTrue(binh.read().startswith(status + "OFFLINE|last_seen="))
        self.assertEqual(chi.request("PING"), "200|PONG")

        # Không phát lại thông báo của khoảng thời gian Bình đã đăng xuất.
        binh.type("LOGOUT\n")
        self.assertEqual(binh.read(), "200|OK")
        self.assertIn("user_id=1", self.an.request(AN))
        binh.type(BINH + "\nPING\n")
        self.assertIn("user_id=2", binh.read())
        self.assertEqual(binh.read(), "200|PONG")
        self.assertIn("username=Binh|status=ONLINE", self.an.read())
        replacement = self.connect()
        self.assertIn("user_id=2", replacement.request(BINH))
        self.assertEqual(binh.read(), "199|PUSH_SESSION_TERMINATED|reason=LOGGED_IN_ELSEWHERE")
        self.assertEqual(binh.process.wait(timeout=5), 0)
        self.assertEqual(self.an.request("PING"), "200|PONG")
        self.assertEqual(self.an.request("QUIT"), "200|BYE")
        self.assertTrue(replacement.read().startswith(status + "OFFLINE|last_seen="))

    def test_profile_visibility_and_session_replacement(self):
        self.register()
        self.register("Binh")
        self.db.execute("UPDATE users SET email='binh@example.com' WHERE user_id=2")
        binh = self.connect()
        self.assertIn("user_id=2", binh.request(BINH))
        view = "GET_PROFILE|username=an_01"
        self.assertTrue(binh.request(view).endswith("relation=NONE"))
        self.db.execute("INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)"
                        " VALUES(2,1,'PENDING',1,1)")
        self.assertTrue(binh.request(view).endswith("relation=REQUEST_SENT|request_id=1"))
        end = int(time.time()) + 3600
        self.db.execute("INSERT INTO events(creator_id,title,location,start_time,end_time,visibility,"
                        "created_at,updated_at) VALUES(1,'Test','Hue',?,?,'PUBLIC',1,1)", (end-1800, end))
        self.db.execute("INSERT INTO event_participants(event_id,user_id,role,status,created_at,updated_at)"
                        " VALUES(1,2,'PARTICIPANT','REQUEST_PENDING',1,1)")
        self.assertTrue(self.an.request(AN).endswith("pending_friend_requests=1|pending_event_invitations=0"
                                                   "|pending_join_requests=1"))
        self.assertTrue(self.an.request("GET_PROFILE|user_id=2").endswith("relation=REQUEST_RECEIVED|request_id=1"))
        self.db.execute("UPDATE friendships SET status='ACCEPTED'")
        self.assertEqual(self.an.request("LOGOUT"), "200|OK")
        status = "103|PUSH_FRIEND_STATUS|user_id=1|username=An_01|status="
        self.assertTrue(binh.read().startswith(status + "OFFLINE|last_seen="))
        self.assertTrue(binh.request(view).endswith("relation=FRIEND|email=an@example.com|online_status=OFFLINE"))
        self.assertIn("user_id=1", self.an.request(AN))
        self.assertEqual(binh.read(), status + "ONLINE|last_seen=0")
        self.db.execute("UPDATE users SET last_seen=7 WHERE user_id=1")
        replacement = self.connect()
        self.assertIn("user_id=1", replacement.request(AN))
        self.assertEqual(self.an.read(), "199|PUSH_SESSION_TERMINATED|reason=LOGGED_IN_ELSEWHERE")
        self.assertEqual(self.an.reader.read(), b"")
        self.assertIn("|last_seen=7|relation=FRIEND|email=an@example.com|online_status=ONLINE", binh.request(view))
        replacement.close()
        self.assertTrue(binh.read().startswith(status + "OFFLINE|last_seen="))
        self.assertTrue(binh.request(view).endswith("online_status=OFFLINE"))
        self.assertGreater(self.db.execute("SELECT last_seen FROM users WHERE user_id=1").fetchone()[0], 7)


if __name__ == "__main__":
    unittest.main(verbosity=2)
