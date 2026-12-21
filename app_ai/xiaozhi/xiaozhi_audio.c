/**
 * @file xiaozhi_audio.c
 * @brief T113 语音引擎核心：ALSA 播放按需开闭(含 drain 防吞尾字)、蓝牙暂停后录音回声抽干、
 *        放歌期动态热词防误触、4 秒追问窗自动续播与全异常出口焦点释放闭环
 */

#include <alsa/asoundlib.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "aec_wrapper.h"
#include "ipc.h"
#include "kws_tflm.h"
#include "vad_wrapper.h"
#include "xiaozhi_audio.h"
#include "xiaozhi_client.h"
#include "xiaozhi_opus.h"

extern volatile const char *g_debug_marker;
#define DBG(x) do { g_debug_marker = x; } while(0)

#define AUDIO_PLAY_BUFFER_CAPACITY   (256 * 1024)
/* 录音缓冲只保留约 1 秒：KWS 推理若短时落后，丢弃最旧帧保持“刚刚听到”的实时性，
 * 避免 8 秒大缓冲把唤醒延迟拖到用户已经说完才触发。 */
#define AUDIO_RECORD_BUFFER_CAPACITY (32 * 1024)
#define MIC_FRAMER_BUFFER_CAPACITY 32768
#define TTS_VAD_GUARD_MS          600
#define FOLLOWUP_VAD_GUARD_MS     150
#define FOLLOWUP_WINDOW_MS        4000
#define ENGINE_IDLE_RESET_MS      60000
#define VAD_SILENCE_THRESHOLD     120
/* 拆分两阶段端点：开口前最多等 65 帧 (3.9s)；开口后仅等 5 帧 (300ms + Silero 300ms ≈ 600ms) 立即截断回答 */
#define VAD_WAIT_SPEECH_FRAMES    65
#define VAD_END_SILENCE_FRAMES    5
#define PREROLL_FRAMES            8

/* 远场唤醒灵敏度与蓝牙放歌防误触双档阈值 */
#define KWS_CUTOFF_NORMAL         0.78f
#define KWS_WINDOW_NORMAL         4
#define KWS_CUTOFF_BT_MUSIC       0.67f
#define KWS_WINDOW_BT_MUSIC       4

typedef struct
{
    uint8_t *buffer;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;
    uint64_t dropped_bytes;
    pthread_mutex_t mutex;
    pthread_cond_t cond_not_full;
    pthread_cond_t cond_not_empty;
    int initialized;
} ring_buffer_t;

static ring_buffer_t g_audio_buffer;
static ring_buffer_t g_record_buffer;
void *g_aec_engine = NULL;
void *g_vad_engine = NULL;

static xiaozhi_opus_t g_opus_instance;
static pthread_t g_play_thread_id;
static pthread_t g_record_thread_id;
static pthread_t g_process_thread_id;
static volatile int g_audio_running = 0;
static int g_audio_initialized = 0;
static int g_play_thread_started = 0;
static int g_record_thread_started = 0;
static int g_process_thread_started = 0;

static KwsEngine *g_kws_engine = NULL;
#define KWS_MODEL_PATH "/tmp/model/kws.tflite"
#define KWS_WAKE_WORD  "hello computer"
/* 发给云端的 detect 文本使用标准中文唤醒词 "你好小智"，触发服务端 ~300ms 即时播报“我在！”问候语 */
#define KWS_DETECT_TEXT "你好小智"
/* 单次云端拾音硬上限：防止放歌时 VAD 把音乐当人声，永远不触发 stop，
 * 页面一直停在“正在聆听”。到点强制 abort 并释放焦点。 */
#define CLOUD_STREAM_MAX_MS 20000

volatile int g_is_speaking = 0;
volatile uint64_t g_tts_stop_time = 0;
volatile uint64_t g_tts_start_time = 0;
volatile uint64_t g_tts_last_audio_time = 0;
static volatile int g_tts_net_eof = 0;
static pthread_mutex_t turn_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned duplex_turn;
static volatile int g_mic_flush_pending = 0;
static volatile int g_capture_drain_pending = 0;
static volatile int g_playback_flush_pending = 0;

/* 音频焦点与蓝牙协同状态 */
static volatile int g_bt_streaming = 0;
static volatile int g_kws_disable_on_bt = 0;
static volatile int g_focus_held = 0;
static volatile uint32_t g_focus_seq = 0;
static volatile uint32_t g_focus_ack_seq = 0;
static volatile int g_bt_was_playing = 0;
static volatile xz_focus_policy_t g_turn_focus_policy = FOCUS_RESUME_AUTO;
static volatile int g_deferred_bt_cmd = 0;
static volatile int g_followup_active = 0;
static volatile uint64_t g_followup_deadline_ms = 0;

static volatile int g_wake_detect_turn = 0;
static volatile uint64_t g_wake_detect_sent_ms = 0;
static volatile int g_post_greeting_listen_pending = 0;

int g_cloud_stream_active = 0;
static uint64_t g_cloud_stream_start_ms = 0;
uint64_t g_last_voice_time = 0;

extern int g_ignore_audio;
extern int xiaozhi_send_abort(xiaozhi_client_t *client);
extern int xiaozhi_send_listen_detect(xiaozhi_client_t *client, const char *wake_word);

uint64_t get_current_time_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

/* enable=0 写 "0" 开功放; enable=1 写 "1" 关功放 */
static void set_amplifier(int disable_high)
{
    if (disable_high && g_bt_streaming) return;
    int fd = open("/sys/class/gpio/gpio34/value", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        (void)write(fd, disable_high ? "1" : "0", 1);
        close(fd);
    }
}

static int rb_init(ring_buffer_t *rb, size_t capacity)
{
    memset(rb, 0, sizeof(*rb));
    if (capacity == 0 || (capacity & (capacity - 1)) != 0)
        return -1;
    rb->buffer = (uint8_t *)malloc(capacity);
    if (!rb->buffer)
        return -1;
    rb->capacity = capacity;
    pthread_mutex_init(&rb->mutex, NULL);
    pthread_cond_init(&rb->cond_not_full, NULL);
    pthread_cond_init(&rb->cond_not_empty, NULL);
    rb->initialized = 1;
    return 0;
}

static void clear_ring_buffer(ring_buffer_t *rb)
{
    if (!rb || !rb->initialized)
        return;
    pthread_mutex_lock(&rb->mutex);
    rb->head = 0;
    rb->tail = 0;
    rb->count = 0;
    pthread_cond_broadcast(&rb->cond_not_full);
    pthread_mutex_unlock(&rb->mutex);
}

static void rb_wake_all(ring_buffer_t *rb)
{
    if (!rb || !rb->initialized)
        return;
    pthread_mutex_lock(&rb->mutex);
    pthread_cond_broadcast(&rb->cond_not_full);
    pthread_cond_broadcast(&rb->cond_not_empty);
    pthread_mutex_unlock(&rb->mutex);
}

static int rb_write(ring_buffer_t *rb, const uint8_t *data, size_t len)
{
    if (len == 0)
        return 0;

    pthread_mutex_lock(&rb->mutex);

    /* 满时丢最旧帧而不是丢最新帧：录音/KWS 宁可少量断帧，也不能让唤醒延迟越积越大 */
    if (len > rb->capacity) {
        data += len - rb->capacity;
        len = rb->capacity;
    }
    size_t overflow = (rb->count + len > rb->capacity)
                      ? (rb->count + len - rb->capacity) : 0;
    if (overflow > 0) {
        if (overflow >= rb->count) {
            rb->tail = rb->head;
            rb->count = 0;
        } else {
            rb->tail = (rb->tail + overflow) & (rb->capacity - 1);
            rb->count -= overflow;
        }
        rb->dropped_bytes += overflow;
        if (rb == &g_record_buffer &&
            (rb->dropped_bytes / 65536) != ((rb->dropped_bytes - overflow) / 65536)) {
            fprintf(stderr, "[Audio/Record] 录音环形缓冲溢出，累计丢弃最旧 %llu KB\n",
                    (unsigned long long)(rb->dropped_bytes / 1024));
        }
    }

    for (size_t i = 0; i < len; i++) {
        rb->buffer[rb->head] = data[i];
        rb->head = (rb->head + 1) & (rb->capacity - 1);
    }
    rb->count += len;
    pthread_cond_signal(&rb->cond_not_empty);
    pthread_mutex_unlock(&rb->mutex);
    return (int)len;
}

static int rb_read_timeout(ring_buffer_t *rb, uint8_t *data, size_t len, int timeout_ms)
{
    pthread_mutex_lock(&rb->mutex);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += (timeout_ms % 1000) * 1000000L;
    ts.tv_sec  += timeout_ms / 1000 + ts.tv_nsec / 1000000000L;
    ts.tv_nsec %= 1000000000L;

    int ret = 0;
    while (rb->count < len && ret != ETIMEDOUT && g_audio_running)
        ret = pthread_cond_timedwait(&rb->cond_not_empty, &rb->mutex, &ts);

    if (rb->count < len) {
        pthread_mutex_unlock(&rb->mutex);
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        data[i] = rb->buffer[rb->tail];
        rb->tail = (rb->tail + 1) & (rb->capacity - 1);
    }
    rb->count -= len;
    pthread_cond_signal(&rb->cond_not_full);
    pthread_mutex_unlock(&rb->mutex);
    return (int)len;
}

static int rb_read_available(ring_buffer_t *rb, uint8_t *data, size_t max_len, int timeout_ms)
{
    pthread_mutex_lock(&rb->mutex);
    if (rb->count == 0 && timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (timeout_ms % 1000) * 1000000L;
        ts.tv_sec  += timeout_ms / 1000 + ts.tv_nsec / 1000000000L;
        ts.tv_nsec %= 1000000000L;

        int ret = 0;
        while (rb->count == 0 && ret != ETIMEDOUT && g_audio_running)
            ret = pthread_cond_timedwait(&rb->cond_not_empty, &rb->mutex, &ts);
    }
    if (rb->count == 0) {
        pthread_mutex_unlock(&rb->mutex);
        return 0;
    }
    size_t read_len = (rb->count < max_len) ? rb->count : max_len;
    for (size_t i = 0; i < read_len; i++) {
        data[i] = rb->buffer[rb->tail];
        rb->tail = (rb->tail + 1) & (rb->capacity - 1);
    }
    rb->count -= read_len;
    pthread_cond_signal(&rb->cond_not_full);
    pthread_mutex_unlock(&rb->mutex);
    return (int)read_len;
}

static void rb_destroy(ring_buffer_t *rb)
{
    if (!rb->initialized)
        return;
    free(rb->buffer);
    rb->buffer = NULL;
    pthread_mutex_destroy(&rb->mutex);
    pthread_cond_destroy(&rb->cond_not_full);
    pthread_cond_destroy(&rb->cond_not_empty);
    rb->initialized = 0;
}

static int is_tts_playback_guard_active(void)
{
    int is_buffer_playing = 0;
    if (g_audio_buffer.initialized) {
        pthread_mutex_lock(&g_audio_buffer.mutex);
        is_buffer_playing = (g_audio_buffer.count > 0);
        pthread_mutex_unlock(&g_audio_buffer.mutex);
    }
    uint64_t now = get_current_time_ms();
    if (g_is_speaking || is_buffer_playing || g_tts_net_eof) {
        g_tts_stop_time = now;
        return 1;
    }
    uint64_t guard_ms = g_followup_active ? FOLLOWUP_VAD_GUARD_MS : TTS_VAD_GUARD_MS;
    return g_tts_stop_time > 0 && (now - g_tts_stop_time) < guard_ms;
}

static int audio_frame_has_activity(const int16_t *pcm, size_t samples)
{
    if (!pcm || samples == 0)
        return 0;
    uint64_t sum = 0;
    for (size_t i = 0; i < samples; i++) {
        int32_t s = pcm[i];
        sum += (uint32_t)(s < 0 ? -s : s);
    }
    return (sum / samples) >= VAD_SILENCE_THRESHOLD;
}

/* ======== 音频焦点抢占与释放闭环 ======== */
void xiaozhi_audio_on_focus_ack(uint32_t seq, int was_playing)
{
    g_bt_was_playing = was_playing;
    g_focus_ack_seq = seq;
}

void xiaozhi_audio_set_bt_streaming(int streaming)
{
    g_bt_streaming = streaming ? 1 : 0;
}

void xiaozhi_audio_set_kws_disable_on_bt(int disable)
{
    g_kws_disable_on_bt = disable ? 1 : 0;
    printf("[Audio] 放歌期离线唤醒模式切换: %s\n", g_kws_disable_on_bt ? "关闭(纯触控)" : "严格词表");
}

void xiaozhi_audio_set_focus_policy(int policy)
{
    g_turn_focus_policy = (xz_focus_policy_t)policy;
}

/* 长回复（>60s）时 app_bt 的焦点看门狗会误判“AI 已经不要焦点”而恢复音乐。
 * 每 10s 发一次保活，让看门狗只在 app_ai 真正卡死/退出时才释放。 */
void xiaozhi_audio_focus_keepalive(void)
{
    static uint64_t last_ms = 0;
    if (!g_focus_held) {
        last_ms = 0;
        return;
    }
    uint64_t now = get_current_time_ms();
    if (last_ms != 0 && now - last_ms < 10000)
        return;
    last_ms = now;

    xz_ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = IPC_AI_FOCUS_KEEPALIVE;
    msg.seq  = g_focus_seq;
    (void)xz_ipc_send(XZ_EP_BT, &msg);
}

void xiaozhi_audio_set_deferred_bt_cmd(int cmd)
{
    g_deferred_bt_cmd = cmd;
}

static void acquire_audio_focus_and_flush_mic(void)
{
    uint32_t seq = ++g_focus_seq;
    printf("[Audio/Focus] acquire seq=%u bt_streaming=%d\n", seq, g_bt_streaming);
    xz_ipc_msg_t req;
    memset(&req, 0, sizeof(req));
    req.type = IPC_AI_FOCUS_ACQUIRE;
    req.seq  = seq;
    (void)xz_ipc_send(XZ_EP_BT, &req);

    /* 仅等待背景音量调整，不等待 A2DP 停流。 */
    int i = 0;
    for (; i < 100 && g_focus_ack_seq != seq; i++)
        usleep(10 * 1000);
    if (g_focus_ack_seq != seq)
        fprintf(stderr, "[Audio/Focus] 等待 app_bt 焦点确认超时 (%dms)，继续抢焦点\n", i * 10);
    else
        printf("[Audio/Focus] ack seq=%u after %dms bt_streaming=%d\n",
               seq, i * 10, g_bt_streaming);

    g_focus_held = 1;

    /* 抽干 ALSA 采集硬件缓冲与环形水库中残留的 512ms 蓝牙音乐回声 */
    g_capture_drain_pending = 1;
    g_mic_flush_pending = 1;
    clear_ring_buffer(&g_record_buffer);
    usleep(20 * 1000);
    clear_ring_buffer(&g_record_buffer);
}

static void release_audio_focus_now(void)
{
    g_followup_active = 0;
    int pending_cmd = g_deferred_bt_cmd;
    g_deferred_bt_cmd = 0;

    if (g_focus_held) {
        xz_ipc_msg_t rel;
        memset(&rel, 0, sizeof(rel));
        rel.type = IPC_AI_FOCUS_RELEASE;
        rel.seq  = g_focus_seq;
        /* 延迟命令由下面的单独消息执行，避免重复 PLAY。 */
        rel.arg1 = pending_cmd ? (int32_t)FOCUS_STAY_PAUSED : (int32_t)g_turn_focus_policy;
        (void)xz_ipc_send(XZ_EP_BT, &rel);
    }

    if (pending_cmd > 0) {
        usleep(40 * 1000);
        xz_ipc_send_bt_cmd((xz_bt_cmd_t)pending_cmd);
    }

    g_focus_held = 0;
    g_bt_was_playing = 0;
    g_turn_focus_policy = FOCUS_RESUME_AUTO;
}

/* ======== ALSA 播放与 AEC 参考流 ======== */
#include "t113_mix_ref.h"
static int g_mix_active;
static int16_t g_aec_far_buf[160];
static size_t  g_aec_far_len = 0;

static void feed_aec_far_end(const uint8_t *stereo_data, int frames)
{
    if (__atomic_load_n(&g_mix_active, __ATOMIC_ACQUIRE)) {
        g_aec_far_len = 0;
        return;
    }
    if (!g_aec_engine || frames <= 0)
        return;
    const int16_t *pcm = (const int16_t *)stereo_data;
    for (int i = 0; i < frames; i++) {
        g_aec_far_buf[g_aec_far_len++] = pcm[i * 2];
        if (g_aec_far_len == 160) {
            aec_process_far_end(g_aec_engine, g_aec_far_buf, 160);
            g_aec_far_len = 0;
        }
    }
}

static int open_play(const char *device, unsigned int sample_rate, unsigned int channels,
                     snd_pcm_format_t format, unsigned int *actual_channels,
                     snd_pcm_format_t *actual_format, snd_pcm_t **pcm_handle)
{
    snd_pcm_hw_params_t *hw_params = NULL;
    int rc = snd_pcm_open(pcm_handle, device, SND_PCM_STREAM_PLAYBACK, 0);
    if (rc < 0)
        return rc;

    snd_pcm_hw_params_alloca(&hw_params);
    snd_pcm_hw_params_any(*pcm_handle, hw_params);

    rc  = snd_pcm_hw_params_set_access(*pcm_handle, hw_params, SND_PCM_ACCESS_RW_INTERLEAVED);
    rc |= snd_pcm_hw_params_set_format(*pcm_handle, hw_params, format);
    rc |= snd_pcm_hw_params_set_channels(*pcm_handle, hw_params, channels);
    rc |= snd_pcm_hw_params_set_rate_near(*pcm_handle, hw_params, &sample_rate, 0);
    if (rc < 0) {
        snd_pcm_close(*pcm_handle);
        *pcm_handle = NULL;
        return rc;
    }

    int dir = 0;
    snd_pcm_uframes_t period_frames = 256;
    if (snd_pcm_hw_params_set_period_size_near(*pcm_handle, hw_params, &period_frames, &dir) < 0) {
        period_frames = 128;
        snd_pcm_hw_params_set_period_size_near(*pcm_handle, hw_params, &period_frames, &dir);
    }
    snd_pcm_uframes_t buffer_frames = period_frames * 4;
    snd_pcm_hw_params_set_buffer_size_near(*pcm_handle, hw_params, &buffer_frames);

    rc = snd_pcm_hw_params(*pcm_handle, hw_params);
    if (rc < 0) {
        snd_pcm_close(*pcm_handle);
        *pcm_handle = NULL;
        return rc;
    }

    snd_pcm_hw_params_get_channels(hw_params, &channels);
    snd_pcm_hw_params_get_format(hw_params, &format);
    if (actual_channels) *actual_channels = channels;
    if (actual_format)   *actual_format   = format;
    return 0;
}

static snd_pcm_t *open_play_on_demand(unsigned int *out_ch, size_t *out_frame_bytes)
{
    snd_pcm_t *pcm = NULL;
    unsigned int ch = 2;
    snd_pcm_format_t fmt = SND_PCM_FORMAT_S16_LE;

    /* 与 A2DP 的 default 共用 PlaybackDmix，避免独占硬件。 */
    for (int attempt = 0; attempt < 4 && g_audio_running; ++attempt) {
        if (open_play("default", 16000, 2, SND_PCM_FORMAT_S16_LE, &ch, &fmt, &pcm) == 0)
            break;
        usleep(30 * 1000);
    }
    if (pcm) {
        *out_ch = ch;
        *out_frame_bytes = (size_t)(snd_pcm_format_width(fmt) / 8) * ch;
    } else {
        fprintf(stderr, "[Audio/Play] 无法打开共享播放声卡 (default)\n");
    }
    return pcm;
}

/* 当本轮 TTS 硬件播放真正排空后调用：决定立即续播还是进入 4 秒追问窗 */
static void on_tts_playback_drained(xiaozhi_client_t *client)
{
    g_is_speaking = 0;
    g_tts_net_eof = 0;
    g_tts_stop_time = get_current_time_ms();
    g_tts_start_time = 0;
    g_tts_last_audio_time = 0;
    g_ignore_audio = 1;
    g_cloud_stream_active = 0;
    g_cloud_stream_start_ms = 0;
    g_capture_drain_pending = 1;
    g_mic_flush_pending = 1;
    clear_ring_buffer(&g_record_buffer);
    g_last_voice_time = g_tts_stop_time;

    if (!client)
        return;

    /* 唤醒问候语（“我在！”）播完排空后，立即无缝进入主动云端拾音，无需用户干等 */
    if (g_wake_detect_turn) {
        g_wake_detect_turn = 0;
        g_wake_detect_sent_ms = 0;
        g_post_greeting_listen_pending = 1;
        rb_wake_all(&g_record_buffer);
        return;
    }

    /* 放歌期间不把歌词当成免唤醒追问，播报结束立即恢复音乐音量。 */
    if (g_bt_streaming || g_turn_focus_policy == FOCUS_FORCE_PLAY ||
        g_turn_focus_policy == FOCUS_STAY_PAUSED) {
        if (g_bt_streaming)
            printf("[Audio] Music active, skipping follow-up window\n");
        client->listening = 0;
        client->state = XIAOZHI_STATE_WS_CONNECTED;
        release_audio_focus_now();
        ipc_send_status_to_ui("等待唤醒...");
        return;
    }

    /* 普通问答结束：开启 4 秒 Silero VAD 短追问窗口，超时无追问则自动恢复原音乐 */
    g_followup_active = 1;
    g_followup_deadline_ms = g_tts_stop_time + FOLLOWUP_VAD_GUARD_MS + FOLLOWUP_WINDOW_MS;
    client->listening = 1;
    client->state = XIAOZHI_STATE_WS_CONNECTED;
    ipc_send_status_to_ui("可继续追问 (4s)...");
    printf("[Audio] TTS 播报排空完毕，开启 4 秒免唤醒追问窗...\n");
}

static void *audio_play_thread(void *arg)
{
    xiaozhi_client_t *client = (xiaozhi_client_t *)arg;
    snd_pcm_t *pcm_handle = NULL;
    unsigned int actual_channels = 2;
    size_t bytes_per_frame = 4;
    uint8_t read_buf[2048];
    uint8_t jitter_buf[4096];
    size_t jitter_len = 0;

    printf("[Audio/Play] 按需播放线程就绪（空闲期零声卡占用）\n");

    while (g_audio_running)
    {
        if (g_playback_flush_pending) {
            jitter_len = 0;
            g_aec_far_len = 0;
            g_playback_flush_pending = 0;
            if (pcm_handle) {
                snd_pcm_drop(pcm_handle);
                set_amplifier(1);
                snd_pcm_close(pcm_handle);
                pcm_handle = NULL;
            }
        }

        int read_size = rb_read_available(&g_audio_buffer, read_buf, sizeof(read_buf), 40);

        if (read_size <= 0)
        {
            if (g_tts_net_eof) {
                if (pcm_handle) {
                    if (jitter_len >= bytes_per_frame) {
                        int frames = (int)(jitter_len / bytes_per_frame);
                        int ret = snd_pcm_writei(pcm_handle, jitter_buf, (snd_pcm_uframes_t)frames);
                        if (ret == -EPIPE) {
                            snd_pcm_recover(pcm_handle, ret, 1);
                            ret = snd_pcm_writei(pcm_handle, jitter_buf, (snd_pcm_uframes_t)frames);
                        }
                        if (ret > 0)
                            feed_aec_far_end(jitter_buf, ret);
                    }
                    jitter_len = 0;
                    /* 关键底线：等待硬件 FIFO 播完尾音 -> 先关功放防爆音 -> 立即释放声卡 */
                    snd_pcm_drain(pcm_handle);
                    set_amplifier(1);
                    snd_pcm_close(pcm_handle);
                    pcm_handle = NULL;
                    g_aec_far_len = 0;
                }
                pthread_mutex_lock(&turn_lock);
                if (g_tts_net_eof && g_is_speaking) on_tts_playback_drained(client);
                pthread_mutex_unlock(&turn_lock);
            }
            continue;
        }

        if (g_playback_flush_pending || g_ignore_audio) continue;
        if (!pcm_handle) {
            if (!g_focus_held)
                acquire_audio_focus_and_flush_mic();

            pcm_handle = open_play_on_demand(&actual_channels, &bytes_per_frame);
            if (!pcm_handle) {
                continue;
            }
            set_amplifier(0);
        }

        if (jitter_len + (size_t)read_size > sizeof(jitter_buf))
            jitter_len = 0;
        memcpy(jitter_buf + jitter_len, read_buf, (size_t)read_size);
        jitter_len += (size_t)read_size;

        if (jitter_len >= 2048 && bytes_per_frame > 0) {
            int frame_get = (int)(jitter_len / bytes_per_frame);
            int ret = snd_pcm_writei(pcm_handle, jitter_buf, (snd_pcm_uframes_t)frame_get);
            if (ret == -EPIPE) {
                snd_pcm_recover(pcm_handle, ret, 1);
                ret = snd_pcm_writei(pcm_handle, jitter_buf, (snd_pcm_uframes_t)frame_get);
            }

            size_t consumed = 0;
            if (ret > 0) {
                feed_aec_far_end(jitter_buf, ret); /* 修复原代码常规写入漏喂 AEC 参考流问题 */
                consumed = (size_t)ret * bytes_per_frame;
            } else {
                snd_pcm_prepare(pcm_handle);
                consumed = (size_t)frame_get * bytes_per_frame;
            }

            if (consumed < jitter_len) {
                memmove(jitter_buf, jitter_buf + consumed, jitter_len - consumed);
                jitter_len -= consumed;
            } else {
                jitter_len = 0;
            }
        }
    }

    if (pcm_handle) {
        snd_pcm_drop(pcm_handle);
        set_amplifier(1);
        snd_pcm_close(pcm_handle);
    }
    return NULL;
}

/* ======== ALSA 常驻录音与 DSP 处理线程 ======== */
static int open_record(const char *device, unsigned int sample_rate, unsigned int channels,
                       snd_pcm_format_t format, snd_pcm_t **pcm_handle)
{
    snd_pcm_hw_params_t *hw_params = NULL;
    int rc = snd_pcm_open(pcm_handle, device, SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK);
    if (rc < 0)
        return rc;

    snd_pcm_hw_params_alloca(&hw_params);
    snd_pcm_hw_params_any(*pcm_handle, hw_params);

    rc  = snd_pcm_hw_params_set_access(*pcm_handle, hw_params, SND_PCM_ACCESS_RW_INTERLEAVED);
    rc |= snd_pcm_hw_params_set_format(*pcm_handle, hw_params, format);
    rc |= snd_pcm_hw_params_set_channels(*pcm_handle, hw_params, channels);
    rc |= snd_pcm_hw_params_set_rate_near(*pcm_handle, hw_params, &sample_rate, 0);
    if (rc < 0) {
        snd_pcm_close(*pcm_handle);
        *pcm_handle = NULL;
        return rc;
    }

    snd_pcm_uframes_t period_size = 512;
    int dir = 0;
    snd_pcm_hw_params_set_period_size_near(*pcm_handle, hw_params, &period_size, &dir);
    snd_pcm_uframes_t buffer_size = period_size * 16;
    snd_pcm_hw_params_set_buffer_size_near(*pcm_handle, hw_params, &buffer_size);

    rc = snd_pcm_hw_params(*pcm_handle, hw_params);
    if (rc < 0) {
        snd_pcm_close(*pcm_handle);
        *pcm_handle = NULL;
        return rc;
    }

    unsigned int actual_rate = 0;
    int rate_dir = 0;
    if (snd_pcm_hw_params_get_rate(hw_params, &actual_rate, &rate_dir) == 0)
        fprintf(stderr, "[Audio/Record] %s: req=16000 actual=%u Hz ch=%u\n",
                device, actual_rate, channels);
    return 0;
}

static snd_pcm_t *open_capture_fallback(unsigned int *out_channels, unsigned int *out_mic_ch)
{
    /* 关键硬件映射：T113 板载唯一物理麦克风接在 MIC3 (ADC3, 3通道采集的第2通道 ch=2)，
     * ADC1(ch=0)/ADC2(ch=1) 为悬空/回采通道，若用 1ch 打开 plughw:0,0 只会录到悬空死寂的 ADC1！
     * 优先以 3 通道打开 plughw:0,0 并提取 ch=2：既直接拿到真实 MIC3，又能在 A2DP 切到 44.1/48kHz 时自动重采样回 16k。 */
    static const struct {
        const char  *dev;
        unsigned int ch;
        unsigned int mic_idx;
    } candidates[] = {
        { "plughw:0,0", 3, 2 },
        { "CaptureMic", 1, 0 },
        { "hw:0,0",     3, 2 },
        { "plughw:0,0", 1, 0 },
        { "default",    1, 0 },
    };

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        snd_pcm_t *h = NULL;
        if (open_record(candidates[i].dev, 16000, candidates[i].ch, SND_PCM_FORMAT_S16_LE, &h) == 0) {
            if (out_channels) *out_channels = candidates[i].ch;
            if (out_mic_ch)   *out_mic_ch   = candidates[i].mic_idx;
            fprintf(stderr, "[Audio/Record] 选用采集路由: %s (ch=%u, mic_ch=%u)\n",
                    candidates[i].dev, candidates[i].ch, candidates[i].mic_idx);
            return h;
        }
    }
    return NULL;
}

static void *audio_record_thread(void *arg)
{
    (void)arg;

    unsigned int cap_channels = 3;
    unsigned int mic_ch_idx   = 2;
    snd_pcm_t *capture_handle = open_capture_fallback(&cap_channels, &mic_ch_idx);
    if (!capture_handle) {
        fprintf(stderr, "[Audio/Record] 录音设备打开失败\n");
        g_audio_running = 0;
        return NULL;
    }

    int frames_per_read = 512;
    mix_ref_t mix = {0};
    const int disable_mix = getenv("XZ_DISABLE_MIX_AEC") != NULL;
    unsigned peaks[3] = {0}, clipped = 0, samples = 0;
    /* 按最大 3 通道预分配采集缓冲，支持设备热恢复时在 3ch 与 1ch 间无缝切换 */
    opus_int16 *pcm_buffer  = (opus_int16 *)malloc((size_t)frames_per_read * 3 * sizeof(short));
    opus_int16 *mono_buffer = (opus_int16 *)malloc((size_t)frames_per_read * sizeof(short));
    ring_buffer_t mic_framer_rb;
    if (!pcm_buffer || !mono_buffer || rb_init(&mic_framer_rb, MIC_FRAMER_BUFFER_CAPACITY) != 0) {
        free(pcm_buffer);
        free(mono_buffer);
        snd_pcm_close(capture_handle);
        g_audio_running = 0;
        return NULL;
    }

    while (g_audio_running)
    {
        if (g_capture_drain_pending) {
            /* 抽干硬件环形缓冲内积压的蓝牙外放残留帧 */
            while (snd_pcm_readi(capture_handle, pcm_buffer, (snd_pcm_uframes_t)frames_per_read) > 0) {}
            clear_ring_buffer(&mic_framer_rb);
            g_capture_drain_pending = 0;
        }
        if (g_mic_flush_pending) {
            clear_ring_buffer(&mic_framer_rb);
            g_mic_flush_pending = 0;
        }

        int frames = (int)snd_pcm_readi(capture_handle, pcm_buffer, (snd_pcm_uframes_t)frames_per_read);
        if (frames == -EAGAIN) {
            usleep(5000);
            continue;
        }
        if (frames < 0) {
            fprintf(stderr, "[Audio/Record] capture error=%d\n", frames);
            mix_close(&mix);
            if (snd_pcm_recover(capture_handle, frames, 0) < 0) {
                fprintf(stderr, "[Audio/Record] snd_pcm_recover 失败 (%d)，重开采集设备\n", frames);
                snd_pcm_close(capture_handle);
                capture_handle = NULL;

                for (int retry = 0; retry < 10 && g_audio_running && !capture_handle; retry++) {
                    capture_handle = open_capture_fallback(&cap_channels, &mic_ch_idx);
                    if (!capture_handle)
                        usleep(200 * 1000);
                }
                if (!capture_handle) {
                    fprintf(stderr, "[Audio/Record] 采集设备重开失败，录音线程退出\n");
                    g_audio_running = 0;
                    break;
                }
                clear_ring_buffer(&mic_framer_rb);
            }
            clear_ring_buffer(&mic_framer_rb);
            continue;
        }
        if (frames == 0) {
            usleep(10000);
            continue;
        }

        const opus_int16 *src_mono = pcm_buffer;
        if (cap_channels == 3) {
            for (int i = 0; i < frames; ++i) {
                for (int c = 0; c < 3; ++c) {
                    unsigned v = abs((int)pcm_buffer[3*i+c]);
                    if (v > peaks[c]) peaks[c] = v;
                    if (c == 2 && v >= 32760) clipped++;
                }
            }
            samples += frames;
            if (samples >= 48000) {
                printf("[Mic] bt=%d peak=%u,%u,%u clipped=%u/%u\n",
                       g_bt_streaming, peaks[0], peaks[1], peaks[2], clipped, samples);
                memset(peaks, 0, sizeof(peaks));
                clipped = samples = 0;
            }
        }
        if (cap_channels > 1) {
            for (int i = 0; i < frames; i++)
                mono_buffer[i] = pcm_buffer[i * (int)cap_channels + (int)mic_ch_idx];
            src_mono = mono_buffer;
        }

        rb_write(&mic_framer_rb, (const uint8_t *)src_mono, (size_t)frames * sizeof(short));

        int16_t frame_10ms[160];
        int16_t clean_10ms[160];
        const size_t bytes_10ms = 160 * sizeof(int16_t);

        int tts = g_is_speaking || g_tts_net_eof;
        int active = g_bt_streaming || tts;
        int mixed = 0;
        if (g_aec_engine && active && !disable_mix) {
            snd_pcm_sframes_t backlog = 0;
            if (snd_pcm_delay(capture_handle, &backlog) < 0 || backlog < 0)
                backlog = 0;
            mixed = mix_align(&mix, mic_framer_rb.count / sizeof(short) + (size_t)backlog);
        }
        if (!active && mix.sum) mix_close(&mix);
        if (mixed != __atomic_load_n(&g_mix_active, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&g_mix_active, mixed, __ATOMIC_RELEASE);
            printf("[AEC] mix=%d bt=%d tts=%d\n", mixed, g_bt_streaming, tts);
        }
        while (g_audio_running && mic_framer_rb.count >= bytes_10ms) {
            rb_read_timeout(&mic_framer_rb, (uint8_t *)frame_10ms, bytes_10ms, 10);
            if (mixed) {
                int16_t render[160];
                mix_frame(&mix, render);
                aec_process_far_end(g_aec_engine, render, 160);
                (void)aec_process_near_end(g_aec_engine, frame_10ms, clean_10ms, 160, 20);
                for (int i = 0; i < 160; ++i) {
                    mix.raw += frame_10ms[i] * frame_10ms[i];
                    mix.clean += clean_10ms[i] * clean_10ms[i];
                }
                if (++mix.blocks == 200) {
                    printf("[AEC] bt=%d tts=%d peak=%u power=%u->%u sync=%d stale=%u adjust=%u\n",
                           g_bt_streaming, tts, mix.peak, (unsigned)(mix.raw / 32000),
                           (unsigned)(mix.clean / 32000), mix.syncs, mix.stale, mix.adjustments);
                    mix.raw = mix.clean = mix.blocks = mix.peak = mix.stale = mix.syncs = mix.adjustments = 0;
                }
            } else if (g_aec_engine && tts)
                (void)aec_process_near_end(g_aec_engine, frame_10ms, clean_10ms, 160, 120);
            else
                memcpy(clean_10ms, frame_10ms, bytes_10ms);

            rb_write(&g_record_buffer, (uint8_t *)clean_10ms, bytes_10ms);
        }
    }
    mix_close(&mix);
    __atomic_store_n(&g_mix_active, 0, __ATOMIC_RELEASE);
    rb_destroy(&mic_framer_rb);
    free(pcm_buffer);
    free(mono_buffer);
    if (capture_handle) {
        snd_pcm_drop(capture_handle);
        snd_pcm_close(capture_handle);
    }
    return NULL;
}

static void *audio_process_thread(void *arg)
{
    xiaozhi_client_t *client = (xiaozhi_client_t *)arg;
    int opus_frames = OPUS_FRAME_SIZE;
    size_t opus_bytes = (size_t)opus_frames * sizeof(short);

    opus_int16 *process_buffer = (opus_int16 *)malloc(opus_bytes);
    uint8_t *opus_buffer = (uint8_t *)malloc(1024);
    if (!process_buffer || !opus_buffer) {
        free(process_buffer);
        free(opus_buffer);
        return NULL;
    }

    int silence_frames = 0;
    int speech_started_in_turn = 0;
    int sustained_voice_frames = 0;
    int was_dropping = 0;
    int kws_dbg_cnt = 0;
    int kws_peak_pcm = 0;
    int last_bt_kws_state = -1;
    const int duplex = !getenv("XZ_DISABLE_DUPLEX");
    int barge_utterance = 0;
    unsigned observed_turn = 0;
    uint64_t barge_ready = 0;
    printf("[Duplex] enabled=%d\n", duplex);
    int idle_engines_reset = 0;
    int last_shown_cd_sec = -1;

    /* 480ms (8 * 60ms) 追问预卷缓冲，杜绝免唤醒追问吞掉句首前两个字 */
    opus_int16 preroll_pcm[PREROLL_FRAMES][OPUS_FRAME_SIZE];
    int preroll_head = 0;
    int preroll_count = 0;

    g_last_voice_time = get_current_time_ms();

    while (g_audio_running)
    {
        /* 唤醒问候语“我在！”播报排空后：等 120ms 室内残响消退，立即开启云端流式拾音 */
        if (!g_cloud_stream_active) barge_utterance = 0;
        if (g_post_greeting_listen_pending) {
            g_post_greeting_listen_pending = 0;
            usleep(120 * 1000);
            g_tts_stop_time = 0;
            g_capture_drain_pending = 1;
            g_mic_flush_pending = 1;
            clear_ring_buffer(&g_record_buffer);
            if (g_vad_engine)
                vad_clear(g_vad_engine);

            client->listening = 1;
            client->state = XIAOZHI_STATE_LISTENING;
            g_cloud_stream_active = 1;
            g_cloud_stream_start_ms = get_current_time_ms();
            silence_frames = 0;
            speech_started_in_turn = 0;
            sustained_voice_frames = 0;
            preroll_head = 0;
            preroll_count = 0;
            g_last_voice_time = get_current_time_ms();

            xiaozhi_start_listen(client, duplex ? "realtime" : "auto");
            ipc_send_status_to_ui("正在聆听，请说话...");
            printf("[Audio] 问候播完，已开启实时语音拾音\n");
            continue;
        }

        int read_size = rb_read_timeout(&g_record_buffer, (uint8_t *)process_buffer, opus_bytes, 60);
        if (read_size <= 0)
            continue;

        int actual_frames = read_size / (int)sizeof(short);

        /* During playout only the echo-cleaned microphone reaches local VAD.
         * No idle audio is uploaded. A confirmed interruption keeps BT focus. */
        unsigned turn = __atomic_load_n(&duplex_turn, __ATOMIC_ACQUIRE);
        if (duplex && turn && g_is_speaking && !g_wake_detect_turn &&
            g_vad_engine && g_aec_engine && client->ws.state == WS_STATE_READY) {
            if (turn != observed_turn) {
                observed_turn = turn;
                vad_clear(g_vad_engine);
                preroll_head = preroll_count = sustained_voice_frames = 0;
                speech_started_in_turn = silence_frames = 0;
                barge_ready = get_current_time_ms() + 360;
            }
            if (get_current_time_ms() < barge_ready || actual_frames != OPUS_FRAME_SIZE ||
                !__atomic_load_n(&g_mix_active, __ATOMIC_ACQUIRE)) {
                sustained_voice_frames = preroll_count = preroll_head = 0;
                continue;
            }
            memcpy(preroll_pcm[preroll_head], process_buffer, opus_bytes);
            preroll_head = (preroll_head + 1) % PREROLL_FRAMES;
            if (preroll_count < PREROLL_FRAMES) ++preroll_count;
            vad_process_audio(g_vad_engine, process_buffer, actual_frames);
            int voiced = vad_is_speech_detected(g_vad_engine);
            vad_pop(g_vad_engine);
            if (voiced && audio_frame_has_activity(process_buffer, actual_frames))
                ++sustained_voice_frames;
            else sustained_voice_frames = 0;
            if (sustained_voice_frames < (g_bt_streaming ? 3 : 2)) continue;
            pthread_mutex_lock(&turn_lock);
            if (!g_is_speaking || turn != duplex_turn || g_wake_detect_turn) {
                pthread_mutex_unlock(&turn_lock);
                continue;
            }
            g_ignore_audio = 1;
            g_is_speaking = g_tts_net_eof = 0;
            g_tts_stop_time = g_tts_start_time = g_tts_last_audio_time = 0;
            g_followup_active = 0;
            g_playback_flush_pending = 1;
            xiaozhi_audio_clear_play_buffer();
            g_cloud_stream_active = 1;
            g_last_voice_time = g_cloud_stream_start_ms = get_current_time_ms();
            client->listening = 1;
            pthread_mutex_unlock(&turn_lock);
            printf("[Duplex] interrupt turn=%u preroll=%d bt=%d\n", turn, preroll_count, g_bt_streaming);
            int failed = xiaozhi_send_voice_abort(client) < 0 ||
                         xiaozhi_start_listen(client, "realtime") < 0;
            for (int k = 0; !failed && k < preroll_count; ++k) {
                int idx = (preroll_head - preroll_count + PREROLL_FRAMES + k) % PREROLL_FRAMES;
                int enc = xiaozhi_opus_encode(&g_opus_instance, preroll_pcm[idx], opus_buffer, 1024);
                failed = enc <= 0 || xiaozhi_ws_send_binary(&client->ws, opus_buffer, (size_t)enc) < 0;
            }
            preroll_head = preroll_count = sustained_voice_frames = silence_frames = 0;
            speech_started_in_turn = 1;
            observed_turn = 0;
            barge_utterance = !failed;
            if (failed) xiaozhi_audio_abort_and_release_focus(client, "语音打断失败，已恢复待机");
            else ipc_send_status_to_ui("正在聆听...");
            continue;
        }
        if (observed_turn) {
            observed_turn = 0;
            vad_clear(g_vad_engine);
            preroll_head = preroll_count = sustained_voice_frames = 0;
            speech_started_in_turn = silence_frames = 0;
        }
        /* ======== 模式 A：KWS 离线唤醒待机 ======== */
        if (client->listening == 0)
        {
            if (g_wake_detect_turn || is_tts_playback_guard_active()) {
                was_dropping = 1;
                continue;
            }
            if (was_dropping) {
                was_dropping = 0;
                clear_ring_buffer(&g_record_buffer);
                continue;
            }

            /* 放歌期若用户设置关闭离线语音唤醒，直接跳过推理节省 ~30% CPU */
            if (g_bt_streaming && g_kws_disable_on_bt)
                continue;

            uint64_t now = get_current_time_ms();
            if (audio_frame_has_activity(process_buffer, (size_t)actual_frames)) {
                g_last_voice_time = now;
                idle_engines_reset = 0;
            } else if (!idle_engines_reset && now - g_last_voice_time >= ENGINE_IDLE_RESET_MS) {
                /* 仅清理 VAD 缓冲；切勿重置 KWS 前端，否则会抹掉 PCAN 环境底噪基线并引入预热死区 */
                if (g_vad_engine) vad_clear(g_vad_engine);
                idle_engines_reset = 1;
            }

            if (g_kws_engine)
            {
                int bt_now = g_bt_streaming ? 1 : 0;
                if (bt_now != last_bt_kws_state) {
                    last_bt_kws_state = bt_now;
                    kws_engine_set_economy(g_kws_engine, bt_now && !getenv("XZ_KWS_FULL_RATE"));
                    kws_engine_set_sensitivity(
                        g_kws_engine,
                        bt_now ? KWS_CUTOFF_BT_MUSIC : KWS_CUTOFF_NORMAL,
                        bt_now ? KWS_WINDOW_BT_MUSIC : KWS_WINDOW_NORMAL);
                }

                for (int i = 0; i < actual_frames; i++) {
                    int a = process_buffer[i] < 0 ? -process_buffer[i] : process_buffer[i];
                    if (a > kws_peak_pcm) kws_peak_pcm = a;
                }

                int det = kws_engine_process(g_kws_engine, process_buffer,
                                             (size_t)actual_frames);
                if ((++kws_dbg_cnt % 50 == 0)) {
                    printf("[KWS] max_score=%d last=%d peak_pcm=%d\n",
                           kws_engine_take_max_prob(g_kws_engine),
                           kws_engine_last_prob(g_kws_engine),
                           kws_peak_pcm);
                    kws_peak_pcm = 0;
                }
                if (det < 0)
                {
                    fprintf(stderr, "[KWS] 推理失败: %s\n",
                            kws_engine_last_error(g_kws_engine));
                }
                else if (det > 0)
                {
                    printf("\n[KWS] 唤醒成功！(\"%s\", bt_streaming=%d)\n",
                           kws_engine_wake_word(g_kws_engine), g_bt_streaming);

                    /* 若恰逢云端空闲重连窗口 (~400ms)，最多等待 1.5s 待握手就绪 */
                    for (int w = 0; w < 75 && g_audio_running && client->ws.state != WS_STATE_READY; w++)
                        usleep(20 * 1000);

                    g_is_speaking = 0;
                    g_tts_net_eof = 0;
                    g_followup_active = 0;
                    g_deferred_bt_cmd = 0;
                    g_turn_focus_policy = FOCUS_RESUME_AUTO;
                    xiaozhi_audio_clear_play_buffer();
                    g_playback_flush_pending = 1;
                    xiaozhi_ws_flush_queue(&client->ws);

                    acquire_audio_focus_and_flush_mic();

                    /* 发送标准协议 listen detect，服务端 ~300ms 即刻回复“我在！”问候音，
                     * 问候播完后由 on_tts_playback_drained 自动切入流式聆听 */
                    g_ignore_audio = 0;
                    g_cloud_stream_active = 0;
                    g_cloud_stream_start_ms = 0;
                    g_wake_detect_turn = 1;
                    g_wake_detect_sent_ms = get_current_time_ms();
                    g_last_voice_time = g_wake_detect_sent_ms;
                    silence_frames = 0;
                    speech_started_in_turn = 0;
                    sustained_voice_frames = 0;
                    preroll_head = 0;
                    preroll_count = 0;

                    client->listening = 0;
                    client->state = XIAOZHI_STATE_PROCESSING;
                    xiaozhi_send_listen_detect(client, KWS_DETECT_TEXT);

                    kws_engine_reset(g_kws_engine);
                    ipc_send_status_to_ui("在呢，请稍候...");
                }
            }
        }
        /* ======== 模式 B：云端推流拾音 & 4 秒追问窗本地 VAD 监听 ======== */
        else
        {
            idle_engines_reset = 0;

            if (is_tts_playback_guard_active()) {
                silence_frames = 0;
                speech_started_in_turn = 0;
                sustained_voice_frames = 0;
                preroll_head = 0;
                preroll_count = 0;
                continue;
            }

            uint64_t now_ms = get_current_time_ms();
            if (g_cloud_stream_active && g_cloud_stream_start_ms &&
                now_ms - g_cloud_stream_start_ms >= CLOUD_STREAM_MAX_MS) {
                printf("\n[Audio] 单次云端拾音超过 %dms，强制结束本轮（疑似音乐被 VAD 当人声）\n",
                       CLOUD_STREAM_MAX_MS);
                xiaozhi_send_abort(client);
                xiaozhi_audio_abort_and_release_focus(client, "没听到声音，已恢复待机");
                g_cloud_stream_start_ms = 0;
                continue;
            }

            int is_speech = 0;
            if (g_vad_engine) {
                vad_process_audio(g_vad_engine, process_buffer, actual_frames);
                is_speech = vad_is_speech_detected(g_vad_engine);
                vad_pop(g_vad_engine);
            }

            if (g_cloud_stream_active == 0)
            {
                /* 缓存最近 480ms PCM 预卷帧，触发追问瞬间一并补发给云端 */
                if (actual_frames == OPUS_FRAME_SIZE) {
                    memcpy(preroll_pcm[preroll_head], process_buffer, opus_bytes);
                    preroll_head = (preroll_head + 1) % PREROLL_FRAMES;
                    if (preroll_count < PREROLL_FRAMES)
                        preroll_count++;
                }

                if (is_speech)
                    sustained_voice_frames++;
                else
                    sustained_voice_frames = 0;

                if (g_followup_active && !g_bt_streaming && sustained_voice_frames >= 1) {
                    sustained_voice_frames = 0;
                    g_followup_active = 0;
                    last_shown_cd_sec = -1;
                    g_cloud_stream_active = 1;
                    g_cloud_stream_start_ms = get_current_time_ms();
                    g_last_voice_time = get_current_time_ms();
                    silence_frames = 0;
                    speech_started_in_turn = 1;

                    printf("\n[VAD] 追问窗捕获人声，补发 %d 帧预卷并开启新一轮云端对话！\n", preroll_count);
                    xiaozhi_start_listen(client, duplex ? "realtime" : "auto");
                    client->state = XIAOZHI_STATE_LISTENING;
                    ipc_send_status_to_ui("正在聆听...");

                    int start_idx = (preroll_head - preroll_count + PREROLL_FRAMES) % PREROLL_FRAMES;
                    for (int k = 0; k < preroll_count; k++) {
                        int idx = (start_idx + k) % PREROLL_FRAMES;
                        int enc = xiaozhi_opus_encode(&g_opus_instance, preroll_pcm[idx], opus_buffer, 1024);
                        if (enc > 0)
                            xiaozhi_ws_send_binary(&client->ws, opus_buffer, (size_t)enc);
                    }
                    preroll_head = 0;
                    preroll_count = 0;
                } else {
                    uint64_t now = get_current_time_ms();
                    if (g_followup_active) {
                        if (now >= g_followup_deadline_ms) {
                            printf("[Audio] 4 秒追问窗结束无新语音，归还音频焦点恢复放歌\n");
                            g_followup_active = 0;
                            last_shown_cd_sec = -1;
                            preroll_head = 0;
                            preroll_count = 0;
                            client->listening = 0;
                            client->state = XIAOZHI_STATE_WS_CONNECTED;
                            if (g_kws_engine)
                                kws_engine_reset(g_kws_engine);
                            if (g_vad_engine)
                                vad_clear(g_vad_engine);
                            release_audio_focus_now();
                            ipc_send_status_to_ui("等待唤醒...");
                        } else {
                            int rem_sec = (int)((g_followup_deadline_ms - now + 999ULL) / 1000ULL);
                            if (rem_sec != last_shown_cd_sec && rem_sec >= 1 && rem_sec <= 4) {
                                last_shown_cd_sec = rem_sec;
                                char st[64];
                                snprintf(st, sizeof(st), "可继续追问 (%ds)...", rem_sec);
                                ipc_send_status_to_ui(st);
                            }
                        }
                    } else if (now - g_last_voice_time > 60000) {
                        client->listening = 0;
                        client->state = XIAOZHI_STATE_IDLE;
                        if (g_kws_engine)
                            kws_engine_reset(g_kws_engine);
                        if (g_vad_engine)
                            vad_clear(g_vad_engine);
                        release_audio_focus_now();
                        ipc_send_status_to_ui("等待唤醒...");
                    }
                }
            }
            else /* g_cloud_stream_active == 1: 正在编码发送语音帧 */
            {
                if (!is_speech) {
                    silence_frames++;
                } else {
                    speech_started_in_turn = 1;
                    g_last_voice_time = get_current_time_ms();
                    silence_frames = 0;
                }

                static unsigned vad_stream_log = 0;
                if ((++vad_stream_log % 20) == 0) {
                    printf("[VAD] stream speech=%d started=%d silence=%d bt=%d\n",
                           is_speech, speech_started_in_turn, silence_frames,
                           g_bt_streaming);
                }

                /* Leave room for a pause after "stop" within the same interruption. */
                int endpoint = barge_utterance ? 13 : VAD_END_SILENCE_FRAMES;
                if (speech_started_in_turn && silence_frames >= endpoint) {
                    printf("[VAD] endpoint frames=%d\n", endpoint);
                    g_cloud_stream_active = 0;
                    g_cloud_stream_start_ms = 0;
                    g_last_voice_time = get_current_time_ms();
                    client->state = XIAOZHI_STATE_PROCESSING;
                    g_ignore_audio = 0;
                    g_is_speaking = 0;
                    silence_frames = 0;
                    speech_started_in_turn = 0;

                    xiaozhi_stop_listen(client);
                    ipc_send_status_to_ui("思考中...");
                    continue;
                }

                if (!speech_started_in_turn && silence_frames >= VAD_WAIT_SPEECH_FRAMES) {
                    printf("[VAD] 聆听窗 4s 未检测到人声，取消本轮并恢复待机\n");
                    silence_frames = 0;
                    xiaozhi_send_abort(client);
                    xiaozhi_audio_abort_and_release_focus(client, "未听到说话，已恢复待机");
                    continue;
                }

                int encoded_bytes = xiaozhi_opus_encode(&g_opus_instance, process_buffer, opus_buffer, 1024);
                if (encoded_bytes > 0)
                    xiaozhi_ws_send_binary(&client->ws, opus_buffer, (size_t)encoded_bytes);
            }
        }
    }

    free(process_buffer);
    free(opus_buffer);
    return NULL;
}

/* 兜底校准 T113 板载 MIC3 (ADC3) 远场增益，防止单独启动 app_ai 时漏配寄存器 */
static void configure_t113_mic_hardware(void)
{
    /* 与板端 CaptureMic 路由一致。只开 ADC3 时三通道采集帧率实测降到 1/3。 */
    (void)system("amixer -D hw:audiocodec cset name='ADC1 Input LINEINL Switch' on >/dev/null 2>&1;"
                 "amixer -D hw:audiocodec cset name='ADC2 Input LINEINR Switch' on >/dev/null 2>&1;"
                 "amixer -D hw:audiocodec cset name='ADC1 Input MIC1 Boost Switch' off >/dev/null 2>&1;"
                 "amixer -D hw:audiocodec cset name='ADC2 Input MIC2 Boost Switch' off >/dev/null 2>&1;"
                 "amixer -D hw:audiocodec cset name='MIC3 Input Select' 0 >/dev/null 2>&1;"
                 "amixer -D hw:audiocodec cset name='MIC3 gain volume' 31 >/dev/null 2>&1;"
                 "amixer -D hw:audiocodec cset name='ADC3 Input MIC3 Boost Switch' on >/dev/null 2>&1;"
                 "amixer -D hw:audiocodec cset name='ADC3 volume' 200 >/dev/null 2>&1");
}

/* ======== 生命周期与外部状态通知 ======== */
int xiaozhi_audio_init(void)
{
    int opus_ready = 0, audio_rb_ready = 0, rec_rb_ready = 0;

    configure_t113_mic_hardware();

    g_is_speaking = 0;
    g_tts_net_eof = 0;
    g_tts_stop_time = 0;
    g_tts_start_time = 0;
    g_tts_last_audio_time = 0;
    g_mic_flush_pending = 0;
    g_capture_drain_pending = 0;
    g_playback_flush_pending = 0;

    g_aec_engine = aec_engine_create(16000, 1);
    g_vad_engine = vad_engine_create("/tmp/model", 16000);

    if (xiaozhi_opus_init(&g_opus_instance) != 0) goto fail;
    opus_ready = 1;
    if (rb_init(&g_audio_buffer, AUDIO_PLAY_BUFFER_CAPACITY) != 0) goto fail;
    audio_rb_ready = 1;
    if (rb_init(&g_record_buffer, AUDIO_RECORD_BUFFER_CAPACITY) != 0) goto fail;
    rec_rb_ready = 1;

    /* 专用 KWS：microWakeWord INT8 TFLite（约 60KB，arena 约 19~23KB）。
     * 不再加载 13MB 的 Sherpa-NCNN 流式 Transducer，也不再做热词字符串匹配。 */
    const char *model_path = KWS_MODEL_PATH;
    if (access(model_path, R_OK) != 0) {
        const char *fallback = "/tmp/model/hello_computer.tflite";
        if (access(fallback, R_OK) == 0)
            model_path = fallback;
    }
    g_kws_engine = kws_engine_create(model_path, KWS_WAKE_WORD,
                                     KWS_CUTOFF_NORMAL, KWS_WINDOW_NORMAL);
    if (!g_kws_engine) {
        fprintf(stderr, "[Audio/KWS] 专用 KWS 初始化失败（检查模型文件/算子兼容性）: %s\n",
                model_path);
        goto fail;
    }
    fprintf(stderr, "[Audio/KWS] 专用 KWS 就绪: wake=\"%s\" model=%s\n",
            kws_engine_wake_word(g_kws_engine), model_path);

    g_audio_initialized = 1;
    return 0;

fail:
    if (g_kws_engine) { kws_engine_destroy(g_kws_engine); g_kws_engine = NULL; }
    if (rec_rb_ready)   rb_destroy(&g_record_buffer);
    if (audio_rb_ready) rb_destroy(&g_audio_buffer);
    if (opus_ready)     xiaozhi_opus_destroy(&g_opus_instance);
    if (g_vad_engine)   { vad_engine_destroy(g_vad_engine); g_vad_engine = NULL; }
    if (g_aec_engine)   { aec_engine_destroy(g_aec_engine); g_aec_engine = NULL; }
    g_audio_initialized = 0;
    return -1;
}

void xiaozhi_audio_on_received(const uint8_t *data, size_t len)
{
    extern xiaozhi_client_t *g_client_instance;
    if (g_client_instance && g_client_instance->state == XIAOZHI_STATE_LISTENING)
        return;

    g_tts_last_audio_time = get_current_time_ms();

    opus_int16 pcm_output[5760];
    int nsamples = xiaozhi_opus_decode(&g_opus_instance, data, len, pcm_output);
    if (nsamples > 0) {
        static opus_int16 stereo_pcm[5760 * 2];
        for (int i = 0; i < nsamples; i++) {
            stereo_pcm[i * 2]     = pcm_output[i];
            stereo_pcm[i * 2 + 1] = pcm_output[i];
        }
        rb_write(&g_audio_buffer, (const uint8_t *)stereo_pcm, (size_t)nsamples * 2 * sizeof(opus_int16));
    }
}

int xiaozhi_audio_start_threads(xiaozhi_client_t *client)
{
    if (!g_audio_initialized)
        return -1;

    g_audio_running = 1;
    g_play_thread_started = 0;
    g_record_thread_started = 0;
    g_process_thread_started = 0;

    if (pthread_create(&g_record_thread_id, NULL, audio_record_thread, NULL) != 0)
        goto fail;
    g_record_thread_started = 1;

    if (pthread_create(&g_play_thread_id, NULL, audio_play_thread, client) != 0)
        goto fail;
    g_play_thread_started = 1;

    if (pthread_create(&g_process_thread_id, NULL, audio_process_thread, client) != 0)
        goto fail;
    g_process_thread_started = 1;

    usleep(150 * 1000);
    if (!g_audio_running)
        goto fail;
    return 0;

fail:
    xiaozhi_audio_destroy();
    return -1;
}

void xiaozhi_audio_destroy(void)
{
    g_audio_running = 0;
    release_audio_focus_now();
    rb_wake_all(&g_audio_buffer);
    rb_wake_all(&g_record_buffer);

    if (g_play_thread_started)    { pthread_join(g_play_thread_id, NULL);    g_play_thread_started = 0; }
    if (g_record_thread_started)  { pthread_join(g_record_thread_id, NULL);  g_record_thread_started = 0; }
    if (g_process_thread_started) { pthread_join(g_process_thread_id, NULL); g_process_thread_started = 0; }

    if (g_audio_initialized) {
        rb_destroy(&g_audio_buffer);
        rb_destroy(&g_record_buffer);
        xiaozhi_opus_destroy(&g_opus_instance);
        g_audio_initialized = 0;
    }
    if (g_kws_engine) { kws_engine_destroy(g_kws_engine); g_kws_engine = NULL; }
    if (g_vad_engine) { vad_engine_destroy(g_vad_engine); g_vad_engine = NULL; }
    if (g_aec_engine) { aec_engine_destroy(g_aec_engine); g_aec_engine = NULL; }
}

void xiaozhi_audio_clear_play_buffer(void)
{
    clear_ring_buffer(&g_audio_buffer);
}

void xiaozhi_audio_mark_tts_start(void)
{
    pthread_mutex_lock(&turn_lock);
    if (!g_is_speaking) __atomic_add_fetch(&duplex_turn, 1, __ATOMIC_RELEASE);
    g_is_speaking = 1;
    g_tts_net_eof = 0;
    g_followup_active = 0;
    g_cloud_stream_active = 0;
    g_cloud_stream_start_ms = 0;
    g_tts_start_time = get_current_time_ms();
    pthread_mutex_unlock(&turn_lock);
}

void xiaozhi_audio_on_cloud_stt(xiaozhi_client_t *client)
{
    /* 云端 auto VAD 已提前完成整句识别时，立即停止冗余上行推流，等待 LLM/TTS 首包 */
    if (g_cloud_stream_active) {
        g_cloud_stream_active = 0;
        g_cloud_stream_start_ms = 0;
        g_ignore_audio = 0;
        if (client)
            client->state = XIAOZHI_STATE_PROCESSING;
        ipc_send_status_to_ui("思考中...");
    }
}

void xiaozhi_audio_notify_tts_eof(xiaozhi_client_t *client)
{
    (void)client;
    pthread_mutex_lock(&turn_lock);
    if (g_is_speaking) g_tts_net_eof = 1;
    pthread_mutex_unlock(&turn_lock);
    rb_wake_all(&g_audio_buffer); /* 立即唤醒播放线程检查缓冲排空并执行 drain */
}

void xiaozhi_audio_abort_and_release_focus(xiaozhi_client_t *client, const char *ui_reason)
{
    g_wake_detect_turn = 0;
    g_wake_detect_sent_ms = 0;
    g_post_greeting_listen_pending = 0;
    g_is_speaking = 0;
    g_tts_net_eof = 0;
    g_followup_active = 0;
    g_tts_stop_time = get_current_time_ms();
    g_tts_start_time = 0;
    g_tts_last_audio_time = 0;
    g_ignore_audio = 1;
    g_cloud_stream_active = 0;
    g_cloud_stream_start_ms = 0;
    g_mic_flush_pending = 1;
    g_playback_flush_pending = 1;
    clear_ring_buffer(&g_audio_buffer);
    clear_ring_buffer(&g_record_buffer);

    if (client) {
        client->listening = 0;
        client->state = XIAOZHI_STATE_WS_CONNECTED;
    }
    release_audio_focus_now();
    if (ui_reason)
        ipc_send_status_to_ui(ui_reason);
}

void xiaozhi_audio_finish_turn(xiaozhi_client_t *client)
{
    xiaozhi_audio_abort_and_release_focus(client, "等待唤醒...");
}

void xiaozhi_audio_check_turn_timeout(xiaozhi_client_t *client)
{
    xiaozhi_audio_focus_keepalive();

    uint64_t now = get_current_time_ms();

    /* 兜底保护：若服务端未对 listen detect 下发问候 TTS，2s 后自动切入主动聆听 */
    if (g_wake_detect_turn && !g_is_speaking && g_wake_detect_sent_ms > 0 &&
        now - g_wake_detect_sent_ms >= 2000) {
        printf("[Audio] 唤醒问候 2s 未返回，直接开启语音拾音\n");
        g_wake_detect_turn = 0;
        g_wake_detect_sent_ms = 0;
        g_post_greeting_listen_pending = 1;
        rb_wake_all(&g_record_buffer);
        return;
    }

    if (!client || !g_is_speaking || g_tts_net_eof)
        return;

    uint64_t last_audio = g_tts_last_audio_time;
    int buffer_empty = 1;

    if (g_audio_buffer.initialized) {
        pthread_mutex_lock(&g_audio_buffer.mutex);
        buffer_empty = (g_audio_buffer.count == 0);
        pthread_mutex_unlock(&g_audio_buffer.mutex);
    }

    if (last_audio > 0 && buffer_empty && now - last_audio >= 3000) {
        printf("[Audio] TTS stop 漏发超时，触发安全排空收尾\n");
        xiaozhi_audio_notify_tts_eof(client);
    } else if (g_tts_start_time > 0 && buffer_empty && now - g_tts_start_time >= 30000) {
        printf("[Audio] TTS 30s 无音频超时，强制释放焦点\n");
        xiaozhi_audio_abort_and_release_focus(client, "响应超时，已恢复待机");
    }
}
