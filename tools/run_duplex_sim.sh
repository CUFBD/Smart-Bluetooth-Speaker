#!/bin/sh
# Use --follow-up to wait for the whole story, then ask again without waking.
limit=45
interrupts=1
unset XZ_SIM_FOLLOW
if [ "$1" = --follow-up ]; then
    export XZ_SIM_FOLLOW=1
    limit=210
    interrupts=0
fi
cd /tmp/xiaozhi-test || exit 1
export LD_LIBRARY_PATH=/tmp/lib:/usr/lib
p=$(pidof app_ai)
[ "$(readlink /proc/$p/exe)" = /tmp/xiaozhi-test/app_ai ] || exit 2
guarded=0
if pidof ai_guard >/dev/null; then guarded=1; fi
restore() {
    if [ -n "$sim" ] && [ "$(readlink /proc/$sim/exe)" = /tmp/xz-duplex/duplex_sim ]; then
        kill -TERM "$sim"
        sleep 2
        if [ "$(readlink /proc/$sim/exe)" = /tmp/xz-duplex/duplex_sim ]; then kill -KILL "$sim"; fi
    fi
    if [ "$guarded" = 1 ]; then
        ./start_xiaozhi.sh start-ai || echo "FAIL: restore guard" >&2
    elif ! pidof app_ai >/dev/null; then
        (trap "" HUP; /tmp/xiaozhi-test/app_ai </dev/null >>/tmp/app_ai.log 2>&1 & )
    fi
    sleep 3
    pidof app_ai
}
trap restore EXIT
trap 'exit 4' HUP INT TERM
if [ "$guarded" = 1 ]; then
    ./start_xiaozhi.sh stop-ai || exit 3
else
    kill -TERM "$p"
    sleep 2
fi
pidof app_ai >/dev/null && exit 3
log=/tmp/xz-duplex/test.log
/tmp/xz-duplex/duplex_sim </dev/null >"$log" 2>&1 &
sim=$!
for i in $(seq 1 "$limit"); do
    sleep 1
    kill -0 "$sim" 2>/dev/null || break
    if grep -q 'done=5' "$log" && [ "$(grep -c 'TTS: state=start' "$log")" -ge 2 ]; then
        sleep 5
        [ "$(grep -c 'TTS: state=stop' "$log")" -ge "$((2 - interrupts))" ] && break
    fi
done
grep -E 'Duplex|Sim\]|MCP enabled|^\[AEC|^\[VAD|TTS: state=|^\[Audio/Focus|^\*\*\* STT' "$log" | tail -35
grep -c 'realtime' "$log"
if [ "$(grep -c '^\[Duplex\] interrupt' "$log")" = "$interrupts" ] &&
   [ "$(grep -c 'TTS: state=start' "$log")" = 2 ] &&
   grep -q 'STT: .*童话故事' "$log" &&
   grep -q 'STT: .*停一下.*几点' "$log" &&
   grep -q 'done=5' "$log" &&
   [ "$(grep -c 'TTS: state=stop' "$log")" -ge "$((2 - interrupts))" ]; then
    echo "PASS: interruptions=$interrupts, complete STT, second TTS"
else
    echo 'FAIL: check test.log for missing playback or split STT'
    exit 1
fi
