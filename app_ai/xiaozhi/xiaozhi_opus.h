// xiaozhi_opus.h

#ifndef XIAOZHI_OPUS_H
#define XIAOZHI_OPUS_H

#include <opus/opus.h>
#include <stdint.h>
#include <stddef.h>

// Opus编解码器配置
// 注意：现在服务器TTS输出和麦克风输入统一使用 16kHz
#define OPUS_SAMPLE_RATE 16000
#define OPUS_CHANNELS 1
#define OPUS_FRAME_MS 60
#define OPUS_FRAME_SIZE (OPUS_SAMPLE_RATE * OPUS_FRAME_MS / 1000) // 960

#define OPUS_BITRATE 16000
#define OPUS_COMPLEXITY 5

// PCM帧大小 (字节)
#define PCM_FRAME_BYTES (OPUS_FRAME_SIZE * OPUS_CHANNELS * sizeof(opus_int16)) // 1920

// Opus编解码器
typedef struct
{
    OpusEncoder *encoder;
    OpusDecoder *decoder;
} xiaozhi_opus_t;

/**
 * @brief 初始化Opus编解码器
 * @param opus 编解码器实例
 * @return 0成功, -1失败
 */
int xiaozhi_opus_init(xiaozhi_opus_t *opus);

/**
 * @brief 编码PCM数据为Opus
 * @param opus 编解码器实例
 * @param pcm_input 输入PCM数据 (960 samples = 1920 bytes)
 * @param opus_output 输出Opus数据缓冲区
 * @param max_output_size 输出缓冲区最大大小
 * @return 编码后的字节数，失败返回负值
 */
int xiaozhi_opus_encode(xiaozhi_opus_t *opus,
                        const opus_int16 *pcm_input,
                        uint8_t *opus_output,
                        size_t max_output_size);

/**
 * @brief 解码Opus数据为PCM
 * @param opus 编解码器实例
 * @param opus_input 输入Opus数据
 * @param input_size 输入数据大小
 * @param pcm_output 输出PCM数据缓冲区 (至少1920字节)
 * @return 解码后的样本数，失败返回负值
 */
int xiaozhi_opus_decode(xiaozhi_opus_t *opus,
                        const uint8_t *opus_input,
                        size_t input_size,
                        opus_int16 *pcm_output);

/**
 * @brief 销毁Opus编解码器
 * @param opus 编解码器实例
 */
void xiaozhi_opus_destroy(xiaozhi_opus_t *opus);

#endif