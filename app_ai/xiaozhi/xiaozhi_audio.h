#ifndef XIAOZHI_AUDIO_H
#define XIAOZHI_AUDIO_H

#include <stddef.h>
#include <stdint.h>
#include "xiaozhi_client.h"

int  xiaozhi_audio_init(void);
int  xiaozhi_audio_start_threads(xiaozhi_client_t *client);
void xiaozhi_audio_on_received(const uint8_t *data, size_t len);
void xiaozhi_audio_destroy(void);
void xiaozhi_audio_clear_play_buffer(void);
void xiaozhi_audio_finish_turn(xiaozhi_client_t *client);
void xiaozhi_audio_check_turn_timeout(xiaozhi_client_t *client);

/* 新增：按需持卡、音频焦点状态机、防误触及一键唤醒协同接口 */
void xiaozhi_audio_mark_tts_start(void);
void xiaozhi_audio_notify_tts_eof(xiaozhi_client_t *client);
void xiaozhi_audio_on_cloud_stt(xiaozhi_client_t *client);
void xiaozhi_audio_abort_and_release_focus(xiaozhi_client_t *client, const char *ui_reason);
void xiaozhi_audio_on_focus_ack(uint32_t seq, int was_playing);
void xiaozhi_audio_set_bt_streaming(int streaming);
void xiaozhi_audio_set_kws_disable_on_bt(int disable);
void xiaozhi_audio_set_focus_policy(int policy);
void xiaozhi_audio_focus_keepalive(void);
void xiaozhi_audio_set_deferred_bt_cmd(int cmd);


extern volatile int g_is_speaking;

#endif // XIAOZHI_AUDIO_H
