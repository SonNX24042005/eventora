"""Cấp chứng chỉ tạm cho bài kiểm thử vòng lặp mạng."""
import subprocess
import sys
import tempfile

binary, openssl = sys.argv[1:]
with tempfile.TemporaryDirectory(prefix="eventora-loop-") as root:
    subprocess.run([openssl, "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
                    "-nodes", "-days", "1", "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                    "-keyout", "server.key", "-out", "server.pem"], cwd=root, check=True)
    subprocess.run([binary, "server.pem", "server.key"], cwd=root, check=True)
