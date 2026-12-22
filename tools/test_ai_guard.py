"""Run python3 tools/test_ai_guard.py build/guard_host on Linux."""
import os
from pathlib import Path
from subprocess import PIPE, Popen, run
import sys
from tempfile import TemporaryDirectory
import time

guard = Path(sys.argv[1]).resolve()
with TemporaryDirectory() as work:
    root = Path(work)
    # No executable: exec should fail five times, then stop retrying.
    failed = run([guard], cwd=root, capture_output=True, text=True, timeout=25)
    assert failed.returncode == 2 and failed.stdout.count("code=127") == 5, failed
    assert [x for x in failed.stdout.splitlines() if x.startswith("retry")] == [
        f"retry in {n}s" for n in (1, 2, 4, 8)]
    app = root / "app_ai"
    app.write_text("#!/bin/sh\nexec sleep 60\n")
    app.chmod(0o700)
    with Popen([guard], cwd=root, stdout=PIPE, text=True) as proc:
        try:
            child = int(proc.stdout.readline().split("=")[1])
            assert run([guard], cwd=root, timeout=2).returncode == 1
            os.kill(child, 9)
            assert "signal=9" in proc.stdout.readline()
            assert "retry in 1s" in proc.stdout.readline()
            replacement = int(proc.stdout.readline().split("=")[1])
            assert replacement != child
            time.sleep(.2)
        finally:
            proc.terminate()
            assert proc.wait(timeout=5) == 0
        assert not Path(f"/proc/{replacement}").exists()
print("PASS retry limit, manual recovery, singleton, crash recovery and stop")
