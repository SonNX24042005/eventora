"""Dùng server, CLI và chứng chỉ thử nghiệm riêng. Không thay đổi kho CA hệ thống."""
from contextlib import closing
from pathlib import Path
import select
import socket
import sqlite3
import ssl
import subprocess
import sys
import tempfile
import time
import unittest

from test_accounts import PASSWORD


HOST = "127.0.0.1"


def certificate(path, name, san):
    subprocess.run([OPENSSL, "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
                    "-nodes", "-days", "1", "-subj", "/CN=Eventora test",
                    "-addext", f"subjectAltName={san}", "-addext", "extendedKeyUsage=serverAuth",
                    "-keyout", f"{name}.key", "-out", f"{name}.pem"],
                   cwd=path, check=True, capture_output=True, timeout=8)


class TLSCase(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        certificate(self.path, "server", "IP:127.0.0.1,DNS:localhost")
        certificate(self.path, "other", "DNS:localhost")
        with socket.create_server((HOST, 0)) as sock:
            self.port = sock.getsockname()[1]
        self.endpoint = ["--port", str(self.port)]
        self.server = [SERVER, "--bind", HOST, *self.endpoint, "--tls"]
        self.client = [CLI, *self.endpoint, "--tls"]
        self.start_server("server")

    def start_server(self, name):
        self.process = subprocess.Popen([*self.server, "--cert", name + ".pem", "--key", name + ".key"],
                                        cwd=self.path, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.addCleanup(self.stop_server, self.process)
        self.assertTrue(select.select([self.process.stdout], [], [], 6)[0])
        line = self.process.stdout.readline()
        self.assertIn(f"TLS tại {HOST}:{self.port}".encode(), line)

    def stop_server(self, process=None):
        if process is None:
            process = self.process
        if process.returncode is None:
            process.terminate()
            _, err = process.communicate(timeout=8)
            self.assertEqual(process.returncode, 0, err.decode())

    def call(self, args, data=b"", expected=0):
        result = subprocess.run(args, input=data, cwd=self.path, capture_output=True, timeout=8)
        self.assertEqual(result.returncode, expected, result.stderr.decode())
        return result

    def connection(self, version=ssl.TLSVersion.TLSv1_3):
        ctx = ssl.create_default_context(cafile=str(self.path / "server.pem"))
        ctx.minimum_version = ctx.maximum_version = version
        sock = socket.create_connection((HOST, self.port), timeout=6)
        return ctx.wrap_socket(sock, server_hostname=HOST)


class Transport(TLSCase):
    def test_large_reply(self):
        start = int(time.time()) + 3600
        commands = [f"REGISTER|username=An_01|password={PASSWORD}|full_name=Nguyễn An",
                    f"LOGIN|username=An_01|password={PASSWORD}"]
        for i in range(40):
            commands.append(f"CREATE_EVENT|title=Hội thảo {i} " + "A" * 100 +
                            "|location=" + "B" * 190 +
                            f"|start_time={start}|end_time={start+900}|visibility=PUBLIC")
        commands += ["GET_EVENTS|page_size=50", "PING", "QUIT"]
        result = self.call([*self.client, "--ca", "server.pem"], "\n".join(commands).encode())
        items = [line for line in result.stdout.splitlines() if line.startswith(b"ITEM|")]
        self.assertEqual(len(items), 40)
        self.assertGreater(sum(map(len, items)), 16384)
        self.assertTrue(result.stdout.endswith(b"200|PONG\n200|BYE\n"))

    def test_cli_and_framing(self):
        for host in (HOST, "localhost"):
            result = self.call([*self.client, "--host", host, "--ca", "server.pem"], b"PING\nQUIT\n")
            self.assertEqual(result.stdout, b"200|PONG\n200|BYE\n")
        # Đóng chiều gửi khi stdin hết dữ liệu nhưng vẫn phải đọc mọi phản hồi.
        result = self.call([*self.client, "--ca", "server.pem"], b"PING\n" * 80 + b"PING")
        self.assertEqual(result.stdout, b"200|PONG\n" * 81)

    def test_pending_record_and_slow_handshake(self):
        # Một kết nối chưa gửi ClientHello không được chặn các phiên khác.
        with socket.create_connection((HOST, self.port), timeout=6) as idle:
            for version in (ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3):
                with self.connection(version) as client, client.makefile("rb") as reader:
                    client.sendall(b"PI")
                    client.sendall(b"NG\n" + b"PING\n" * 40)
                    for _ in range(41):
                        self.assertEqual(reader.readline(), b"200|PONG\r\n")
                    # Bản ghi TLS lớn hơn một lần đọc 8192 byte của server.
                    client.sendall(b"GET_EVENTS|keyword=" + b"a" * 10000 + b"\nPING\n")
                    self.assertEqual(reader.readline(), b"401|AUTHENTICATION_REQUIRED\r\n")
                    self.assertEqual(reader.readline(), b"200|PONG\r\n")
                    client.sendall(b"QUIT\n")
                    self.assertEqual(reader.readline(), b"200|BYE\r\n")
                    self.assertEqual(reader.read(), b"")
            idle.sendall(b"PING\n")
            self.assertNotIn(b"PONG", idle.recv(256))

    def test_fail_closed(self):
        register = b"REGISTER|username=failed|full_name=No login|password=NotSent123\n"
        for params in ([], ["--ca", "missing.pem"], ["--ca", "other.pem"]):
            result = self.call([*self.client, *params], register, expected=1)
            self.assertIn(b"TLS", result.stderr)
            self.assertEqual(result.stdout, b"")
        self.stop_server()
        self.start_server("other")
        # Chứng chỉ được tin cậy và hợp lệ cho localhost nhưng không cho địa chỉ IP.
        self.call([*self.client, "--ca", "other.pem"], register, expected=1)
        result = self.call([*self.client, "--ca", "other.pem", "--host", "localhost"], b"PING\n")
        self.assertEqual(result.stdout, b"200|PONG\n")
        self.stop_server()
        certificate(self.path, "ip", "IP:127.0.0.1")
        self.start_server("ip")
        self.call([*self.client, "--ca", "ip.pem", "--host", "localhost"], register, expected=1)
        with closing(sqlite3.connect(self.path / "data/eventora.db")) as db:
            self.assertEqual(db.execute("SELECT count(*) FROM users").fetchone(), (0,))

    def test_plain_listener_never_receives_login(self):
        with socket.create_server((HOST, 0)) as listener:
            listener.settimeout(6)
            args = [CLI, "--tls", "--ca", "server.pem", "--port", str(listener.getsockname()[1])]
            with subprocess.Popen(args, cwd=self.path, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE) as client:
                client.stdin.write(b"LOGIN|username=an|password=NeverSent123\n")
                client.stdin.flush()
                with listener.accept()[0] as conn:
                    conn.settimeout(6)
                    received = conn.recv(4096)
                    conn.sendall(b"200|PONG\r\n")
                    out, err = client.communicate(timeout=6)
                    try:
                        while chunk := conn.recv(4096):
                            received += chunk
                    except ConnectionResetError:
                        # Client có thể đóng ngay sau khi đọc phần đầu sai định dạng TLS.
                        pass
                self.assertEqual(client.returncode, 1)
                self.assertIn(b"TLS", err)
                self.assertEqual(out, b"")
                self.assertNotIn(b"LOGIN|", received)
                self.assertNotIn(b"NeverSent123", received)
                self.assertFalse(select.select([listener], [], [], 0)[0])

    def test_server_shutdown(self):
        with socket.create_connection((HOST, self.port), timeout=6) as idle, self.connection() as client:
            client.suppress_ragged_eofs = False
            self.stop_server()
            self.assertEqual(idle.recv(256), b"")
            with client.makefile("rb") as reader:
                self.assertEqual(reader.read(), b"199|PUSH_SESSION_TERMINATED|reason=SERVER_SHUTDOWN\r\n")

    def test_bad_settings(self):
        for args in ([*self.server, "--cert", "server.pem"], [SERVER, "--key", "server.key"],
                     [CLI, "--ca", "server.pem"], [CLI, "--port", "65536"], [CLI, "--port", "-1"],
                     [CLI, "--tls", "--tls"], [CLI, "--host", ""], [CLI, "--port", "abc"]):
            self.call(args, expected=2)
        self.stop_server()
        for key in ("missing.key", "other.key"):
            result = self.call([*self.server, "--cert", "server.pem", "--key", key], expected=1)
            self.assertIn(b"TLS", result.stderr)

    def test_reconnect_validates_again(self):
        for second_cert in ("server", "other"):
            with self.subTest(second_cert=second_cert):
                self.check_reconnect(second_cert)

    def check_reconnect(self, second_cert):
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(self.path / "server.pem", self.path / "server.key")
        with socket.create_server((HOST, 0)) as listener:
            listener.settimeout(6)
            client = subprocess.Popen([CLI, "--tls", "--port", str(listener.getsockname()[1]),
                                       "--ca", "server.pem"], cwd=self.path,
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=subprocess.PIPE, bufsize=0)
            try:
                first_tcp = listener.accept()[0]
                first_tcp.settimeout(6)
                with ctx.wrap_socket(first_tcp, server_side=True) as first:
                    first.sendall(b"199|PUSH_SESSION_TERMINATED|reason=IDLE_TIMEOUT\r\n")
                    self.assertTrue(select.select([client.stdout], [], [], 6)[0])
                    self.assertIn(b"IDLE_TIMEOUT", client.stdout.readline())
                    self.assertEqual(first.recv(1), b"")
                ctx.load_cert_chain(self.path / f"{second_cert}.pem", self.path / f"{second_cert}.key")
                client.stdin.write(b"PING\n")
                second_tcp = listener.accept()[0]
                second_tcp.settimeout(6)
                if second_cert == "other":
                    with self.assertRaises(ssl.SSLError):
                        ctx.wrap_socket(second_tcp, server_side=True)
                    self.assertEqual(client.wait(timeout=6), 1)
                    self.assertIn(b"TLS", client.stderr.read())
                    return
                with ctx.wrap_socket(second_tcp, server_side=True) as second:
                    with second.makefile("rb") as reader:
                        self.assertEqual(reader.readline(), b"PING\n")
                    second.sendall(b"200|PONG\r\n199|PUSH_SESSION_TERMINATED|reason=SERVER_SHUTDOWN\r\n")
                    self.assertEqual(client.wait(timeout=6), 0)
                    self.assertIn(b"200|PONG\n", client.stdout.read())
            finally:
                if client.poll() is None:
                    client.terminate()
                client.communicate(timeout=6)


class Windows(TLSCase):
    def test_three_windows(self):
        from test_ui import prepare_social_event
        cli = [*self.client, "--ca", "server.pem"]
        for name in ("An_01", "Binh", "Chi"):
            cmd = f"REGISTER|username={name}|password={PASSWORD}|full_name=Nguyễn An\n"
            result = self.call(cli, cmd.encode())
            self.assertIn(b"201|CREATED|user_id=", result.stdout)
        db = sqlite3.connect(self.path / "data/eventora.db", isolation_level=None)
        self.addCleanup(db.close)
        prepare_social_event(db)
        for mode, ca in (("tls-error", "other.pem"), ("social", "server.pem")):
            subprocess.run([UI, str(self.port), mode, "--tls", "--ca", ca], cwd=self.path,
                           timeout=35, check=True)
        self.assertEqual(db.execute("SELECT count(*) FROM friendships").fetchone(), (0,))
        self.assertEqual(db.execute("SELECT count(*) FROM events").fetchone(), (0,))


if __name__ == "__main__":
    SERVER, CLI, OPENSSL = (Path(arg).resolve() for arg in sys.argv[1:4])
    UI = Path(sys.argv[4]).resolve() if len(sys.argv) == 5 else None
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(Windows if UI else Transport)
    sys.exit(not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful())
