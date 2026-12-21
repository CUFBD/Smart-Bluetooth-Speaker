// xiaozhi_opus.c

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xiaozhi_opus.h"

int xiaozhi_opus_init(xiaozhi_opus_t *opus)
{
    int error;

    memset(opus, 0, sizeof(xiaozhi_opus_t));

    // 创建编码器
    opus->encoder = opus_encoder_create(
        OPUS_SAMPLE_RATE,
        OPUS_CHANNELS,
        OPUS_APPLICATION_VOIP, // 语音应用
        &error);

    if (error != OPUS_OK)
    {
        printf("[Opus] Encoder create failed: %s\n", opus_strerror(error));
        return -1;
    }

    // 设置编码参数
    opus_encoder_ctl(opus->encoder, OPUS_SET_BITRATE(OPUS_BITRATE));
    opus_encoder_ctl(opus->encoder, OPUS_SET_COMPLEXITY(OPUS_COMPLEXITY));
    opus_encoder_ctl(opus->encoder, OPUS_SET_VBR(1)); // 可变比特率

    // 创建解码器
    opus->decoder = opus_decoder_create(
        OPUS_SAMPLE_RATE,
        OPUS_CHANNELS,
        &error);

    if (error != OPUS_OK)
    {
        printf("[Opus] Decoder create failed: %s\n", opus_strerror(error));
        opus_encoder_destroy(opus->encoder);
        return -1;
    }

    printf("[Opus] Initialized: samplerate=%dHz, frame_size=%d\n", OPUS_SAMPLE_RATE, OPUS_FRAME_SIZE);

    return 0;
}

int xiaozhi_opus_encode(xiaozhi_opus_t *opus,
                        const opus_int16 *pcm_input,
                        uint8_t *opus_output,
                        size_t max_output_size)
{
  
    int nbytes = opus_encode(
        opus->encoder,
        pcm_input,
        OPUS_FRAME_SIZE,
        opus_output,
        max_output_size);

    // DBG print removed

    if (nbytes < 0)
    {
        printf("[Opus] Encode failed: %s\n", opus_strerror(nbytes));
        return -1;
    }

    return nbytes;
}

int xiaozhi_opus_decode(xiaozhi_opus_t *opus,
                        const uint8_t *opus_input,
                        size_t input_size,
                        opus_int16 *pcm_output)
{
    if (!opus->decoder)
    {
        return -1;
    }

    int nsamples = opus_decode(
        opus->decoder,
        opus_input,
        input_size,
        pcm_output,
        5760,
        0
    );

    if (nsamples < 0)
    {
        printf("[Opus] Decode failed: %s\n", opus_strerror(nsamples));
        return -1;
    }

    return nsamples;
}

void xiaozhi_opus_destroy(xiaozhi_opus_t *opus)
{
    if (opus->encoder)
    {
        opus_encoder_destroy(opus->encoder);
        opus->encoder = NULL;
    }
    if (opus->decoder)
    {
        opus_decoder_destroy(opus->decoder);
        opus->decoder = NULL;
    }
}