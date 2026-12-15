"""Kiểm tra phản hồi bằng OpenBSD Netcat trên một server TCP tạm."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from run import HOST, local_server


PONG = b"200|PONG\r\n"
BYE = b"200|BYE\r\n"
AUTH = b"401|AUTHENTICATION_REQUIRED\r\n"
LARGE = b"400|FRAME_TOO_LARGE\r\n"


def check(port, name, request, expected, *, crlf=False, prefix=b""):
    command = ["nc", *(["-C"] if crlf else []), "-w", "3", HOST, str(port)]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as client:
        try:
            if prefix:
                client.stdin.write(prefix)
                client.stdin.flush()
                time.sleep(0.2)
            reply, _ = client.communicate(request, timeout=6)
        except subprocess.TimeoutExpired:
            client.kill()
            raise
        if client.returncode or reply != expected:
            raise RuntimeError(f"{name} · nc trả mã {client.returncode}, nhận {reply[:256]!r}")
        print(f"{name} · {reply!r}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    args = parser.parse_args()
    if not shutil.which("nc"):
        parser.error("Cần OpenBSD Netcat trong PATH")
    server = args.build.resolve() / "eventora_server"
    with tempfile.TemporaryDirectory(prefix="eventora-nc-") as tmp, local_server(server, Path(tmp)) as (_, port):
        check(port, "LF", b"PING\nGET_EVENTS\nQUIT\n", PONG + AUTH + BYE)
        check(port, "CRLF", b"PING\nPING\nQUIT\n", PONG * 2 + BYE, crlf=True)
        check(port, "Tách PING", b"NG\nQUIT\n", PONG + BYE, prefix=b"PI")
        for eol in (b"\n", b"\r\n"):
            for size in (65536, 65537):
                # Dùng CRLF trực tiếp để kiểm soát tổng số byte thay vì để nc chuyển đổi.
                frame = b"GET_EVENTS|keyword=".ljust(size - len(eol), b"x") + eol
                expected = AUTH + PONG + BYE if size == 65536 else LARGE
                check(port, f"{size} byte {eol!r}", frame + b"PING\nQUIT\n", expected)


if __name__ == "__main__":
    main()
