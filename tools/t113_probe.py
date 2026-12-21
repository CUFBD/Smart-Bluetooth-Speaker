#!/usr/bin/env python3
"""Sample the T113 over ADB. Runs on the host, never writes to the board."""
import argparse
import csv
import datetime as dt
from pathlib import Path
import subprocess
import sys
import time

APPS = ("app_bt", "app_ai", "demo")
# Single BusyBox shell call per sample. Do not print conversation or credentials.
# Old adbd may return zero on remote failure, so check the end marker as well.
PROBE = r"""
echo BOOT $(cat /proc/sys/kernel/random/boot_id) $(cut -d' ' -f1 /proc/uptime)
awk '/^(MemAvailable|Shmem|MemTotal):/ {print "MEM",$1,$2}' /proc/meminfo
df -k /tmp /mnt/UDISK | awk '$NF=="/tmp" || $NF=="/mnt/UDISK" {print "FS",$NF,$(NF-2)}'
echo TEMP $(cat /sys/class/thermal/thermal_zone0/temp)
echo CPU $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq)
echo WIFI $(cat /sys/class/net/wlan0/operstate)
if ifconfig wlan0 2>/dev/null | grep -q 'inet addr:'; then echo IP yes; else echo IP no; fi
for n in app_bt app_ai demo; do
  ids=$(pidof "$n" 2>/dev/null)
  echo PIDS "$n" $ids
  for p in $ids; do
    d=/proc/$p
    [ -r "$d/stat" ] || continue
    echo PROC "$n" "$p" $(awk '{print $22,$3}' "$d/stat") $(awk '/^VmRSS:/{r=$2} /^Threads:/{t=$2} END {print r+0,t+0}' "$d/status") $(ls "$d/fd" | wc -l)
  done
  f=/tmp/$n.log
  if [ -f "$f" ]; then
    echo SIZE "$n" $(wc -c < "$f")
    tail -n 40 "$f" | awk '
      /\[Client\].*code=6\)/ {print "TAG curl6"}
      /snd_pcm_recover/ {print "TAG pcm_recover"}
      /Focus acquired/ {print "TAG focus_acquire"}
      /Focus released/ {print "TAG focus_release"}
      /Focus watchdog/ {print "TAG focus_timeout"}
      /max_score=/ {print "TAG kws_score"}
      /MCP enabled/ {print "TAG hello"}
      /signal 15/ {print "TAG sigterm"}'
  fi
done
for d in /proc/asound/card*/pcm*/sub*; do
  [ -r "$d/status" ] || continue
  echo PCM "$d" $(awk '/^closed/{print "closed"} /^state:|^owner_pid|^hw_ptr|^appl_ptr/{print $1 $NF}' "$d/status") $(awk '/^rate:|^channels:/{print $1 $2}' "$d/hw_params")
done
dmesg | tail -n 80 | awk '
  /oom-kill:|Out of memory: Killed process/ {print "TAG oom"}
  /failed to init uinput/ {print "TAG uinput"}
  /segfault|Kernel panic/ {print "TAG fault"}'
echo XZ_SAMPLE_END
"""


def parse(raw):
    lines = raw.replace("\r", "").strip().splitlines()
    if not lines or lines[-1] != "XZ_SAMPLE_END":
        raise ValueError("missing ADB end marker")
    row = {}
    tags = set()
    pcm = []
    processes = {name: [] for name in APPS}
    for line in lines:
        fields = line.split()
        if len(fields) < 2:
            continue
        key, *values = fields
        if key == "BOOT" and len(values) == 2:
            row["boot_id"], row["uptime_s"] = values[0], float(values[1])
        elif key == "MEM" and len(values) == 2:
            row[values[0].rstrip(":") + "_KiB"] = int(values[1])
        elif key == "FS" and len(values) == 2:
            row[Path(values[0]).name + "_free_KiB"] = int(values[1])
        elif key in ("TEMP", "CPU"):
            row["temp_mC" if key == "TEMP" else "cpu_kHz"] = int(values[0])
        elif key in ("WIFI", "IP"):
            row[key.lower()] = values[0]
        elif key == "PIDS":
            row[values[0] + "_pids"] = " ".join(values[1:])
        elif key == "PROC" and len(values) == 7:
            processes[values[0]].append("/".join(values[1:]))
        elif key == "SIZE" and len(values) == 2:
            row[values[0] + "_log_bytes"] = int(values[1])
        elif key == "PCM":
            pcm.append(" ".join(values).replace("/proc/asound/", ""))
        elif key == "TAG":
            tags.add(values[0])
    for name, data in processes.items():
        row[name + "_proc"] = ";".join(data)
        if len(row.get(name + "_pids", "").split()) != len(data):
            tags.add(name + "_race")
    row["pcm"] = ";".join(pcm)
    row["tail_tags"] = " ".join(sorted(tags))
    required = {"boot_id", "uptime_s", "MemTotal_KiB", "MemAvailable_KiB", "UDISK_free_KiB",
                "tmp_free_KiB", "temp_mC"} | {n + "_pids" for n in APPS}
    missing = required.difference(row)
    if missing or not pcm:
        raise ValueError("incomplete probe: " + str(sorted(missing)) + " PCM=" + str(len(pcm)))
    return row


def sample(adb):
    result = subprocess.run(adb + ["shell", PROBE], capture_output=True, timeout=10,
                            encoding="utf-8", errors="replace", check=True)
    return parse(result.stdout)


FIELDS = ["utc", "status", "boot_id", "uptime_s", "MemTotal_KiB", "MemAvailable_KiB",
          "Shmem_KiB", "tmp_free_KiB", "UDISK_free_KiB", "temp_mC", "cpu_kHz", "wifi", "ip"]
FIELDS += [name + suffix for name in APPS for suffix in ("_pids", "_proc", "_log_bytes")]
FIELDS += ["pcm", "tail_tags"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-s", "--serial")
    parser.add_argument("--count", type=int, default=12)
    parser.add_argument("--interval", type=float, default=5)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    if not 1 <= args.count <= 3600 or not 1 <= args.interval <= 300:
        parser.error("count 1..3600, interval 1..300 seconds")
    adb = ["adb"] + (["-s", args.serial] if args.serial else [])
    previous = None
    failures = 0
    try:
        with args.out.open("x", encoding="utf-8", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=FIELDS)
            writer.writeheader()
            for index in range(args.count):
                start = time.monotonic()
                utc = dt.datetime.now(dt.timezone.utc).isoformat(timespec="milliseconds")
                try:
                    row = sample(adb)
                    status = "ok"
                    if previous and previous["boot_id"] != row["boot_id"]:
                        status = "boot_changed"
                    previous = row
                    print(utc, status, row["uptime_s"], row["MemAvailable_KiB"],
                          row["temp_mC"], [row[n + "_pids"] for n in APPS], flush=True)
                except (ValueError, subprocess.SubprocessError) as exc:
                    failures += 1
                    row = {}
                    status = type(exc).__name__
                    print(utc, status, str(exc) if isinstance(exc, ValueError)
                          else "check adb devices", file=sys.stderr)
                writer.writerow(dict(row, utc=utc, status=status))
                stream.flush()
                if index + 1 < args.count:
                    time.sleep(max(0, args.interval - (time.monotonic() - start)))
    except KeyboardInterrupt:
        return 130
    except OSError as exc:
        print(exc, file=sys.stderr)
        return 1
    return int(failures != 0)


if __name__ == "__main__":
    sys.exit(main())
