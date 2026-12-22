"""Run from app_ai build directory. Build a separate executable for synthetic duplex tests."""
from pathlib import Path
import subprocess, shlex, re, sys
root = Path(__file__).resolve().parents[1]
src = root / 'app_ai/xiaozhi'
code = (src/'xiaozhi_audio.cpp').read_text()
anchor = "            if (reference_ok && (playback.interruptible() || playback.phase == Phase::FollowUp)) {"
assert code.count(anchor)==1
code = code.replace(anchor, r"""
            /* Keep speaker/AEC timing; replace every captured sample before KWS or uplink. */
            extern xiaozhi_client_t *g_client_instance;
            static int phase, ticks;
            static const bool follow = getenv("XZ_SIM_FOLLOW") != nullptr;
            static uint64_t wake_ms;
            static FILE *clip;
            memset(clean_10ms, 0, bytes_10ms);
            if (!phase && g_client_instance && xiaozhi_ws_state(&g_client_instance->ws) == WS_STATE_READY && ++ticks >= 150) {
                wake_ms = get_current_time_ms();
                dialogue.wake(wake_ms);
                phase = 1; ticks = 0;
            }
            if (phase == 1 && dialogue.snapshot().phase == Phase::Listening && ++ticks == 1)
                printf("[Sim] wake to listen: %llu ms\n", (unsigned long long)(get_current_time_ms() - wake_ms));
            if (phase == 1 && ticks >= 40) {
                clip = fopen("/tmp/xz-duplex/ask.pcm","rb"); phase = 2;
                printf("[Sim] ask\n");
            }
            const bool ready = follow ? playback.phase == Phase::FollowUp :
                playback.interruptible() && reference_ok;
            if (phase == 3 && ready && ++ticks >= (follow ? 650 : 300)) {
                clip = fopen("/tmp/xz-duplex/interrupt.pcm","rb"); phase = 4;
                puts(follow ? "[Sim] follow-up after 6.5 s" : "[Sim] interrupt");
            }
            if (clip && fread(clean_10ms, sizeof(short), 160, clip) < 160) {
                fclose(clip); clip = NULL; phase++; ticks = 0;
                printf("[Sim] done=%d\n",phase);
            }
""" + anchor)
Path('duplex_sim.cpp').write_text(code)
d = Path('CMakeFiles/app_ai.dir')
flags = (d/'flags.make').read_text()
args = shlex.split((d/'link.txt').read_text())
cc = args[0]
opts = sum([shlex.split(re.search('^CXX_'+k+' = (.*)$', flags, re.M)[1]) for k in ('DEFINES','INCLUDES','FLAGS')],[])
subprocess.run([cc,*opts,'-I'+str(src),'-c','duplex_sim.cpp','-o','duplex_sim.o'],check=True)
args[args.index('CMakeFiles/app_ai.dir/xiaozhi/xiaozhi_audio.cpp.o')]='duplex_sim.o'
# Optional fault injection only in the simulator. Drop the first connection
# after hello, on the service thread, without changing Wi-Fi or the real app.
if '--reconnect' in sys.argv:
    ws = (src/'xiaozhi_ws.cpp').read_text()
    marker = '    net.state = WS_STATE_READY;'
    assert ws.count(marker) == 1
    ws = ws.replace(marker, marker + r"""
    static bool dropped = false;
    if (!dropped) {
        dropped = true;
        puts("[Sim] disconnect after hello");
        lws_set_timeout(net.wsi, PENDING_TIMEOUT_CLOSE_SEND, LWS_TO_KILL_ASYNC);
    }
""")
    Path('ws_reconnect.cpp').write_text(ws)
    subprocess.run([cc,*opts,'-I'+str(src),'-c','ws_reconnect.cpp','-o','ws_reconnect.o'],check=True)
    args[args.index('CMakeFiles/app_ai.dir/xiaozhi/xiaozhi_ws.cpp.o')]='ws_reconnect.o'
args[args.index('-o')+1]='duplex_reconnect' if '--reconnect' in sys.argv else 'duplex_sim'
subprocess.run(args+['-s'],check=True)
