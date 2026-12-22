"""T113 performance samples via one ADB shell. Does not restart applications."""
import argparse
import csv
from pathlib import Path
import subprocess

NAMES = ("app_ai", "ai_guard", "app_bt", "demo", "duplex_sim")
SCRIPT = r"""
for i in $(seq 0 COUNT); do
  echo begin
  cut -d' ' -f1 /proc/uptime
  head -1 /proc/stat
  awk '/^MemAvailable:/ {print $2}' /proc/meminfo
  cat /sys/class/thermal/thermal_zone0/temp
  cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq
  for p in $(pidof app_ai ai_guard app_bt demo duplex_sim); do
    awk '{print $2,$1,$22,$14+$15,$24}' /proc/$p/stat 2>/dev/null
  done
  [ "$i" = COUNT ] || sleep 1
done
echo done
"""


def parse(raw):
    lines = raw.replace("\r", "").strip().splitlines()
    if lines[-1:] != ["done"]:
        raise ValueError("incomplete ADB output")
    prev = None
    for block in "\n".join(lines[:-1]).split("begin\n")[1:]:
        stamp, cpu, mem, temp, freq, *apps = block.strip().splitlines()
        ticks = list(map(int, cpu.split()[1:9]))
        total, idle = sum(ticks), ticks[3] + ticks[4]
        processes = {}
        for app in apps:
            name, pid, start, spent, pages = app.split()
            processes[name.strip("()")] = (pid, start, int(spent), int(pages))
        if prev:
            old_stamp, old_total, old_idle, old_apps = prev
            delta = total - old_total
            if delta <= 0 or float(stamp) <= old_stamp:
                raise ValueError("invalid sample interval")
            row = dict(uptime_s=stamp, interval_s=round(float(stamp)-old_stamp, 3),
                       busy_pct=round(100*(1-(idle-old_idle)/delta), 2),
                       available_KiB=mem, temp_mC=temp, cpu_kHz=freq)
            for name in NAMES:
                now, old = processes.get(name), old_apps.get(name)
                same = now and old and now[:2] == old[:2]
                row[name+"_pid"] = now[0] if now else None
                # T113 Linux uses 4 KiB pages. CPU is a share of both cores.
                row[name+"_rss_KiB"] = now[3]*4 if now else None
                row[name+"_pct"] = round(100*(now[2]-old[2])/delta, 2) if same else None
            yield row
        prev = float(stamp), total, idle, processes


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--seconds", type=int, default=20, help="number of intervals, each includes 1 s sleep plus probe time")
    parser.add_argument("--serial", required=True)
    args = parser.parse_args()
    if args.seconds < 1:
        parser.error("seconds must be positive")
    output = subprocess.check_output(["adb", "-s", args.serial, "shell",
                                      SCRIPT.replace("COUNT", str(args.seconds))],
                                     timeout=args.seconds*2+15)
    rows = list(parse(output.decode()))
    if len(rows) != args.seconds:
        raise ValueError("missing samples")
    with args.output.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=rows[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    print("samples", len(rows), "elapsed", round(sum(r["interval_s"] for r in rows), 3))
