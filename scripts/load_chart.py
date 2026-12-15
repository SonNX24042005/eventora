"""Vẽ bốn kịch bản trong docs/load-results.csv bằng SVG, chỉ dùng thư viện chuẩn."""
import csv
from html import escape
from pathlib import Path

docs = Path(__file__).resolve().parents[1] / "docs"
with (docs / "load-results.csv").open(encoding="utf-8") as source:
    rows = list(csv.DictReader(source))


def series(scenario, clients=None):
    return [row for row in rows if row["scenario"] == scenario and
            (clients is None or int(row["clients"]) == clients)]


def number(value, digits=0):
    return f"{float(value):,.{digits}f}".translate(str.maketrans(",.", ".,"))


ink, muted, teal, blue = "#142e49", "#45617b", "#007e75", "#3964bb"
svg = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1280 870" width="1280" height="870">',
       '<title>Eventora · Thông lượng và độ trễ của bốn kịch bản</title>',
       '<g font-family="DejaVu Sans, sans-serif">']


def label(x, y, text, size=17, color=ink, bold=False, anchor="start"):
    weight = "bold" if bold else "normal"
    svg.append(f'<text x="{x}" y="{y}" font-size="{size}" fill="{color}" '
               f'font-weight="{weight}" text-anchor="{anchor}">{escape(text)}</text>')


def rect(x, y, w, h, color, radius=0):
    svg.append(f'<rect x="{x}" y="{y}" width="{w:.2f}" height="{h}" rx="{radius}" fill="{color}"/>')


def bar(x, y, width, value, maximum, color, digits):
    rect(x, y, width, 14, "#eaf0f6", 3)
    rect(x, y, width * float(value) / maximum, 14, color, 3)
    label(x + width + 90, y + 13, number(value, digits), 16, ink, True, "end")


rect(0, 0, 1280, 870, "#f0f4f8")
label(40, 50, "Eventora   /   Kiểm thử chịu tải", 30, ink, True)
label(40, 82, "TCP trên máy phát triển   •   22/12/2026   •   Mỗi lượt dùng server và dữ liệu riêng", 17, muted)
for x, y, w, h in [(32, 110, 596, 264), (650, 110, 598, 264), (32, 396, 764, 406), (818, 396, 430, 406)]:
    rect(x, y, w, h, "#ffffff", 14)

label(57, 150, "A   Giữ kết nối", 22, ink, True)
label(57, 183, "Số phiên", 16, muted)
label(210, 183, "PING thành công mỗi giây", 16, muted)
pings = series("A")
for i, row in enumerate(pings):
    y = 204 + i * 39
    label(57, y + 14, number(row["clients"]))
    bar(210, y, 298, row["ok_per_sec"], max(float(r["ok_per_sec"]) for r in pings), teal, 2)

login = next(r for r in series("B") if r["command"] == "LOGIN")
label(675, 150, "B   Đăng nhập đồng thời", 22, ink, True)
label(675, 183, f'{login["ok"]}/{login["clients"]} thành công   •   Độ trễ đăng nhập (ms)', 16, muted)
for i, key in enumerate(("p50", "p95", "p99")):
    y = 204 + i * 39
    label(675, y + 14, key)
    bar(755, y, 365, login[key + "_ms"], float(login["p99_ms"]), blue, 2)
label(675, 347, f'{number(login["ok_per_sec"], 2)} lượt đăng nhập mỗi giây', 16, muted)

label(57, 437, "C   Tải hỗn hợp   ·   p95 theo lệnh (ms)", 22, ink, True)
for i, (color, count) in enumerate(((teal, 100), (blue, 1000))):
    x = 57 + 324 * i
    rect(x, 461, 14, 14, color, 3)
    interval = series("C", count)[0]["interval_ms"]
    label(x + 23, 474, f"{number(count)} phiên · {number(interval)} ms/lệnh/phiên", 15, muted)
commands = {r["command"]: r for r in series("C", 1000)}
peak = max(float(r["p95_ms"]) for r in series("C"))
for i, small in enumerate(series("C", 100)):
    y = 500 + i * 42
    label(57, y + 16, small["command"], 15)
    for j, row in enumerate((small, commands[small["command"]])):
        value = float(row["p95_ms"])
        width = value * 387 / peak
        rect(279, y + j * 14, width, 9, (teal, blue)[j], 2)
        label(279 + width + 8, y + 9 + j * 14, number(value, 3), 13, (teal, blue)[j], True)

label(843, 437, "D   Truyền dòng khi có tải", 22, ink, True)
label(843, 474, "p95 của hai phiên phụ (ms)", 16, muted)
probes = {r["command"]: r for r in series("D")}
maximum = max(float(probes[key]["p95_ms"]) for key in ("SPLIT", "BATCH20"))
for i, (key, title) in enumerate((("SPLIT", "Chia lệnh thành mảnh 2–5 byte"), ("BATCH20", "Gộp 20 lệnh mỗi lần gửi"))):
    y = 519 + i * 133
    row = probes[key]
    label(843, y, title, 17, ink, True)
    bar(843, y + 22, 282, row["p95_ms"], maximum, teal, 3)
    label(843, y + 68, f'{number(row["ok"])} phản hồi đúng', 16, muted)
label(843, 773, "Thời gian chia lệnh gồm cả lúc chờ gửi.", 15, muted)
label(40, 844, "p95 là mốc mà 95% phản hồi thành công có thời gian chờ không vượt quá. Mỗi biểu đồ có thang đo riêng.", 16, muted)
svg.append("</g></svg>")
output = docs / "evidence" / "load.svg"
output.parent.mkdir(exist_ok=True)
output.write_text("\n".join(svg) + "\n", encoding="utf-8")
