"""Host-only tests. Run python3 -B tools/test_t113_probe.py."""
import csv
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import t113_probe as probe

SAMPLE = """BOOT first 125.69
MEM MemTotal: 110244
MEM MemAvailable: 60301
FS /tmp 50000
FS /mnt/UDISK 2576
TEMP 50000
PIDS app_ai 51
PROC app_ai 51 200 S 1000 9 15
SIZE app_ai 350
PIDS app_bt 62
PROC app_bt 62 210 S 500 4 12
PIDS demo
PCM /proc/asound/card0/pcm0c/sub0 state:RUNNING hw_ptr:100 appl_ptr:95 rate:16000 channels:3
PCM /proc/asound/card0/pcm0p/sub0 closed
TAG hello
TAG hello
XZ_SAMPLE_END
"""


class ProbeTest(unittest.TestCase):
    def test_old_adb_crlf_and_pcm(self):
        row = probe.parse(SAMPLE.replace("\n", "\r\r\n"))
        self.assertEqual(row["app_ai_proc"], "51/200/S/1000/9/15")
        self.assertEqual(row["demo_pids"], "")
        self.assertEqual(row["UDISK_free_KiB"], 2576)
        self.assertEqual(row["tail_tags"], "hello")
        self.assertIn("pcm0c/sub0 state:RUNNING", row["pcm"])
        self.assertIn("pcm0p/sub0 closed", row["pcm"])

    def test_exiting_process(self):
        row = probe.parse(SAMPLE.replace("PROC app_ai 51 200 S 1000 9 15", ""))
        self.assertIn("app_ai_race", row["tail_tags"])

    def test_incomplete_remote_shell(self):
        for marker in ("XZ_SAMPLE_END", "PIDS demo", "MEM MemAvailable: 60301"):
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                probe.parse(SAMPLE.replace(marker, ""))

    def test_gap_then_boot_change(self):
        samples = [probe.parse(SAMPLE), subprocess.TimeoutExpired("adb", 10),
                   probe.parse(SAMPLE.replace("first", "second"))]
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder) / "out.csv"
            with patch("sys.argv", ["probe", "--count", "3", "--out", str(out)]), \
                    patch.object(probe, "sample", side_effect=samples), \
                    patch("time.sleep"), patch("builtins.print"):
                self.assertEqual(probe.main(), 1)
                self.assertEqual(probe.main(), 1)  # Existing evidence must not be replaced.
            with out.open(newline="", encoding="utf-8") as f:
                rows = list(csv.DictReader(f))
            self.assertEqual([r["status"] for r in rows], ["ok", "TimeoutExpired", "boot_changed"])
            self.assertEqual(rows[1]["MemAvailable_KiB"], "")


if __name__ == "__main__":
    unittest.main()
