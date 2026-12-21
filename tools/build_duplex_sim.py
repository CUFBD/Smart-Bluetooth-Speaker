"""Run from app_ai build directory. Build a separate executable for synthetic duplex tests."""
from pathlib import Path
import subprocess, shlex, re
root = Path(__file__).resolve().parents[1]
src = root / 'app_ai/xiaozhi'
code = (src/'xiaozhi_audio.c').read_text()
anchor = '            rb_write(&g_record_buffer, (uint8_t *)clean_10ms, bytes_10ms);'
assert code.count(anchor)==1
code = code.replace(anchor, r"""
            /* Keep speaker/AEC timing; replace every captured sample before KWS or uplink. */
            extern xiaozhi_client_t *g_client_instance;
            static int phase, ticks;
            static FILE *clip;
            memset(clean_10ms, 0, bytes_10ms);
            if (!phase && g_client_instance && g_client_instance->ws.state == WS_STATE_READY && ++ticks >= 150) {
                g_post_greeting_listen_pending = 1;
                phase = 1; ticks = 0;
            }
            if (phase == 1 && g_cloud_stream_active && ++ticks >= 40) {
                clip = fopen("/tmp/xz-duplex/ask.pcm","rb"); phase = 2;
                printf("[Sim] ask\n");
            }
            if (phase == 3 && g_is_speaking && g_mix_active && ++ticks >= 300) {
                clip = fopen("/tmp/xz-duplex/interrupt.pcm","rb"); phase = 4;
                printf("[Sim] interrupt\n");
            }
            if (clip && fread(clean_10ms, sizeof(short), 160, clip) < 160) {
                fclose(clip); clip = NULL; phase++; ticks = 0;
                printf("[Sim] done=%d\n",phase);
            }
""" + anchor)
Path('duplex_sim.c').write_text(code)
d = Path('CMakeFiles/app_ai.dir')
flags = (d/'flags.make').read_text()
args = shlex.split((d/'link.txt').read_text())
cc = args[0].replace('g++','gcc')
opts = sum([shlex.split(re.search('^C_'+k+' = (.*)$', flags, re.M)[1]) for k in ('DEFINES','INCLUDES','FLAGS')],[])
subprocess.run([cc,*opts,'-I'+str(src),'-c','duplex_sim.c','-o','duplex_sim.o'],check=True)
args[args.index('CMakeFiles/app_ai.dir/xiaozhi/xiaozhi_audio.c.o')]='duplex_sim.o'
args[args.index('-o')+1]='duplex_sim'
subprocess.run(args+['-s'],check=True)
