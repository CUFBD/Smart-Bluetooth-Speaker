"""Run python3 -B tools/test_t113_perf.py."""
from t113_perf import parse


def sample(t, user, pid, spent):
    return (f"begin\n{t}\ncpu {user} 0 0 80 0 0 0 0\n50000\n47000\n720000\n"
            f"(app_ai) {pid} 100 {spent} 2000\n")


raw = sample(1, 20, 1, 10) + sample(2, 40, 1, 15) + sample(3, 60, 2, 1)
a, b = parse((raw+"done\n").replace("\n", "\r\r\n"))
assert a["app_ai_pct"] == 25 and a["busy_pct"] == 100
assert a["app_ai_rss_KiB"] == 8000
assert b["app_ai_pct"] is None and b["demo_pct"] is None
try:
    list(parse(raw))
except ValueError:
    pass
else:
    raise AssertionError("missing end marker accepted")
print("PASS CPU, RSS, process replacement, incomplete ADB stream")
