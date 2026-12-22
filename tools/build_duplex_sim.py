"""Run from app_ai build directory. Build a separate executable for synthetic duplex tests."""
from pathlib import Path
import subprocess, shlex, re
root = Path(__file__).resolve().parents[1]
src = root / 'app_ai/xiaozhi'
code = (src/'xiaozhi_audio.cpp').read_text()
anchor = '            g_record_buffer.write((uint8_t *)clean_10ms, bytes_10ms);'
assert code.count(anchor)==1
code = code.replace(anchor, r"""
            /* Keep speaker/AEC timing; replace every captured sample before KWS or uplink. */
            extern xiaozhi_client_t *g_client_instance;
            static int phase, ticks;
            static FILE *clip;
            memset(clean_10ms, 0, bytes_10ms);
            if (!phase && g_client_instance && g_client_instance->ws.state == WS_STATE_READY && ++ticks >= 150) {
                dialogue.wake(get_current_time_ms());
                phase = 1; ticks = 0;
            }
            if (phase == 1 && dialogue.snapshot().phase == Phase::Listening && ++ticks >= 40) {
                clip = fopen("/tmp/xz-duplex/ask.pcm","rb"); phase = 2;
                printf("[Sim] ask\n");
            }
            if (phase == 3 && dialogue.snapshot().interruptible() && __atomic_load_n(&g_mix_active, __ATOMIC_ACQUIRE) && ++ticks >= 300) {
                clip = fopen("/tmp/xz-duplex/interrupt.pcm","rb"); phase = 4;
                printf("[Sim] interrupt\n");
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
args[args.index('-o')+1]='duplex_sim'
subprocess.run(args+['-s'],check=True)
