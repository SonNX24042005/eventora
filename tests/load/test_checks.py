"""Kiểm tra ngưỡng độc lập với tốc độ của máy chạy CTest."""
from pathlib import Path
import tempfile
import unittest

from check_resources import verify_log
from run import MIXED, evaluate


def row(name, ok=100, errors=0, busy=0, p95=10):
    return dict(command=name, ok=ok, errors=errors, busy=busy, p95_ms=p95)


class Checks(unittest.TestCase):
    def test_all_connections_must_reply(self):
        self.assertFalse(evaluate("A", 100, 5, [row("PING", 500)], False))
        self.assertTrue(evaluate("A", 100, 5, [row("PING", 499)], False))

    def test_only_login_can_be_busy(self):
        probes = [row("GET_EVENT_DETAIL"), row("PING")]
        self.assertFalse(evaluate("B", 100, 60, probes + [row("LOGIN", 99, busy=1, p95=5000)], False))
        self.assertTrue(evaluate("B", 100, 60, probes + [row("LOGIN", 99, errors=1)], False))
        self.assertTrue(evaluate("B", 100, 60, [row("LOGIN"), row("PING", busy=1), probes[0]], False))

    def test_each_command_has_its_own_limit(self):
        rows = [row(command) for command in MIXED]
        rows[0]["p95_ms"] = 50
        self.assertTrue(evaluate("C", 100, 60, rows, False))
        rows[0]["p95_ms"] = 49.999
        self.assertFalse(evaluate("C", 100, 60, rows, False))
        with self.assertRaises(RuntimeError):
            evaluate("C", 100, 60, rows[1:], False)

    def test_strict_error_rate(self):
        rows = [row(command) for command in MIXED]
        rows[0].update(ok=399, errors=1)
        self.assertTrue(evaluate("C", 100, 60, rows, False))
        rows[0].update(ok=400)
        self.assertFalse(evaluate("C", 100, 60, rows, False))

    def test_probes_do_not_hide_errors(self):
        rows = [row(command) for command in MIXED] + [row("SPLIT"), row("BATCH20", 20000)]
        self.assertFalse(evaluate("D", 100, 60, rows, False))
        rows[-1]["ok"] -= 1
        self.assertTrue(evaluate("D", 100, 60, rows, False))
        rows[-1]["ok"] += 1
        rows[0]["errors"] = 1
        self.assertTrue(evaluate("D", 100, 60, rows, False))
        rows[0]["errors"] = 0
        rows[-2]["errors"] = 1
        self.assertTrue(evaluate("D", 100, 60, rows, False))


class MemcheckSummary(unittest.TestCase):
    def test_reject_missing_summary_and_leaks(self):
        clean = ("==123== FILE DESCRIPTORS: 3 open (3 std) at exit.\n"
                 "==123==     in use at exit: 0 bytes in 0 blocks\n"
                 "==123== ERROR SUMMARY: 0 errors from 0 contexts (suppressed: 0 from 0)\n")
        with tempfile.TemporaryDirectory() as root:
            log = Path(root) / "memcheck.log"
            log.write_text(clean)
            verify_log(log)
            child = clean.replace("123", "456")
            log.write_text(clean + child)
            verify_log(log)
            for old, new in (("3 open", "4 open"), ("0 bytes in 0 blocks", "8 bytes in 1 blocks"),
                             ("0 errors from 0 contexts", "1 errors from 1 contexts"),
                             ("ERROR SUMMARY", "missing")):
                with self.subTest(old=old):
                    log.write_text(clean + child.replace(old, new))
                    with self.assertRaises(RuntimeError):
                        verify_log(log)


if __name__ == "__main__":
    unittest.main()
