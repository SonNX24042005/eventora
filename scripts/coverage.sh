#!/usr/bin/env bash
set -euo pipefail

BUILD_DIR="${1:-build}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OBJECTS="$BUILD_DIR/CMakeFiles"
MIN_LINE_COVERAGE="${2:-90}"

for tool in ctest lcov genhtml python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "Lỗi: thiếu công cụ '$tool' trong PATH." >&2
        exit 2
    fi
done

if [ ! -d "$BUILD_DIR" ]; then
    echo "Lỗi: thư mục build '$BUILD_DIR' không tồn tại." >&2
    exit 2
fi

LCOV_VER="$(lcov --version | head -n 1)"
LCOV_MAJOR="$(printf '%s\n' "$LCOV_VER" | sed -nE 's/.*version ([0-9]+)\..*/\1/p')"
LCOV_MAJOR="${LCOV_MAJOR:-1}"

if [ "$LCOV_MAJOR" -ge 2 ]; then
    BRANCH_RC=(--rc branch_coverage=1)
    CAPTURE_ARGS=(--rc geninfo_unexecuted_blocks=1)
else
    BRANCH_RC=(--rc lcov_branch_coverage=1)
    CAPTURE_ARGS=()
fi

BASE_INFO="$BUILD_DIR/coverage_base.info"
TEST_INFO="$BUILD_DIR/coverage_test.info"
TOTAL_INFO="$BUILD_DIR/coverage_total.info"
FINAL_INFO="$BUILD_DIR/coverage.info"
HTML_DIR="$BUILD_DIR/coverage_html"

echo "==> Đặt lại bộ đếm coverage và chụp baseline ($LCOV_VER)"
lcov --zerocounters --directory "$OBJECTS"
lcov --capture --initial \
    --directory "$OBJECTS" \
    --output-file "$BASE_INFO" \
    "${BRANCH_RC[@]}" \
    "${CAPTURE_ARGS[@]}"

echo "==> Chỉ chạy unit test để đo coverage"
ctest --test-dir "$BUILD_DIR" -R '^unit_' --no-tests=error --output-on-failure

echo "==> Thu thập dữ liệu coverage và ghép với baseline"
lcov --capture \
    --directory "$OBJECTS" \
    --output-file "$TEST_INFO" \
    "${BRANCH_RC[@]}" \
    "${CAPTURE_ARGS[@]}"

lcov --add-tracefile "$BASE_INFO" \
    --add-tracefile "$TEST_INFO" \
    --output-file "$TOTAL_INFO" \
    "${BRANCH_RC[@]}"

lcov --extract "$TOTAL_INFO" "$ROOT/src/*" \
    --output-file "$FINAL_INFO" "${BRANCH_RC[@]}"

echo "==> Sinh báo cáo HTML tại $HTML_DIR"
genhtml "$FINAL_INFO" \
    --output-directory "$HTML_DIR" \
    --branch-coverage --prefix "$ROOT" --title "Eventora · Unit tests"

echo "==> Tóm tắt độ bao phủ LCOV"
lcov --summary "$FINAL_INFO" "${BRANCH_RC[@]}"

python3 - "$FINAL_INFO" "$MIN_LINE_COVERAGE" "$ROOT" << 'EOF'
import os
import sys
from pathlib import Path

info_path = sys.argv[1]
min_line = float(sys.argv[2])

sources = set((Path(sys.argv[3]) / "src").rglob("*.c"))
lf = lh = fnf = fnh = brf = brh = 0
with open(info_path, encoding="utf-8") as fh:
    for line in fh:
        if line.startswith("SF:"):
            sources.discard(Path(line[3:].strip()))
        elif line.startswith("LF:"):
            lf += int(line[3:].strip())
        elif line.startswith("LH:"):
            lh += int(line[3:].strip())
        elif line.startswith("FNF:"):
            fnf += int(line[4:].strip())
        elif line.startswith("FNH:"):
            fnh += int(line[4:].strip())
        elif line.startswith("BRF:"):
            brf += int(line[4:].strip())
        elif line.startswith("BRH:"):
            brh += int(line[4:].strip())

if sources:
    sys.exit("LCOV thiếu mã nguồn. Kiểm tra cấu hình GTK và coverage. " + ", ".join(map(str, sorted(sources))))
if brf == 0:
    sys.exit("LCOV thiếu dữ liệu nhánh.")
if lf == 0:
    print("Lỗi: không tìm thấy dòng mã nào được đo trong coverage.info.", file=sys.stderr)
    sys.exit(1)

line_pct = (lh * 100.0) / lf
func_pct = (fnh * 100.0) / fnf if fnf > 0 else 100.0
branch_pct = (brh * 100.0) / brf if brf > 0 else 100.0

print(f"Độ bao phủ dòng (line)    : {line_pct:.2f}% ({lh}/{lf}) — yêu cầu > {min_line:.1f}%")
print(f"Độ bao phủ hàm (function) : {func_pct:.2f}% ({fnh}/{fnf})")
if brf > 0:
    print(f"Độ bao phủ nhánh (branch) : {branch_pct:.2f}% ({brh}/{brf})")
else:
    print("Độ bao phủ nhánh (branch) : không có dữ liệu nhánh")

summary_file = os.environ.get("GITHUB_STEP_SUMMARY")
if summary_file:
    with open(summary_file, "a", encoding="utf-8") as out:
        out.write("## Báo cáo độ bao phủ unit test (LCOV)\n\n")
        out.write("| Chỉ số | Độ bao phủ | Chi tiết |\n")
        out.write("| :--- | :---: | :---: |\n")
        out.write(f"| Line coverage | {line_pct:.2f}% | {lh} / {lf} |\n")
        out.write(f"| Function coverage | {func_pct:.2f}% | {fnh} / {fnf} |\n")
        if brf > 0:
            out.write(f"| Branch coverage | {branch_pct:.2f}% | {brh} / {brf} |\n")
        else:
            out.write("| Branch coverage | N/A | 0 / 0 |\n")
        out.write(f"\nNgưỡng bắt buộc: line coverage > `{min_line:.1f}%`.\n")

if line_pct <= min_line:
    print(
        f"Không đạt ngưỡng độ bao phủ dòng: {line_pct:.2f}% <= {min_line:.1f}%",
        file=sys.stderr,
    )
    sys.exit(1)
EOF
