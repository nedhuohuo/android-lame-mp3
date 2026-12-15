#include "lame_mp3_core.h"

#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} ByteVec;

static void vec_append(ByteVec *v, const uint8_t *src, size_t n) {
    if (n == 0) {
        return;
    }
    if (v->len + n > v->cap) {
        size_t next_cap = v->cap == 0 ? 16384 : v->cap * 2;
        while (next_cap < v->len + n) {
            next_cap *= 2;
        }
        uint8_t *next = (uint8_t *)realloc(v->data, next_cap);
        CHECK(next != NULL);
        v->data = next;
        v->cap = next_cap;
    }
    memcpy(v->data + v->len, src, n);
    v->len += n;
}

static void vec_free(ByteVec *v) {
    free(v->data);
    v->data = NULL;
    v->len = 0;
    v->cap = 0;
}

/* Generates a 440Hz sine wave as little-endian signed 16-bit PCM. */
static void fill_sine_pcm16_le(
    uint8_t *buf,
    int samples_per_channel,
    int sample_rate,
    int channel_num,
    int start_sample_index
) {
    for (int i = 0; i < samples_per_channel; ++i) {
        const double t = (double)(start_sample_index + i) / (double)sample_rate;
        const int16_t s = (int16_t)(16000.0 * sin(2.0 * M_PI * 440.0 * t));
        uint16_t u;
        memcpy(&u, &s, sizeof(u));
        for (int ch = 0; ch < channel_num; ++ch) {
            const size_t idx = ((size_t)i * (size_t)channel_num + (size_t)ch) * 2u;
            buf[idx] = (uint8_t)(u & 0xFFu);
            buf[idx + 1u] = (uint8_t)((u >> 8u) & 0xFFu);
        }
    }
}

/*
 * Walks every MP3 frame in a pure CBR MPEG-1/2/2.5 Layer III stream and verifies:
 * 1. Exact frame sync (11 bits = 0x7FF)
 * 2. Layer III, expected sample rate, bitrate, channel mode
 * 3. Stream ends cleanly on an exact frame boundary (no truncated/corrupt tail bytes)
 * 4. No Xing/Info header or ID3 tag was emitted
 */
static int verify_cbr_mp3_frames(
    const uint8_t *data,
    size_t len,
    int expected_sample_rate,
    int expected_bitrate_kbps,
    int expected_channels
) {
    static const int mpeg1_bitrates[16] = {
        0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0
    };
    static const int mpeg2_bitrates[16] = {
        0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0
    };
    static const int mpeg25_bitrates[16] = {
        0, 8, 16, 24, 32, 40, 48, 56, 64, 0, 0, 0, 0, 0, 0, 0
    };
    static const int mpeg1_rates[4] = {44100, 48000, 32000, 0};
    static const int mpeg2_rates[4] = {22050, 24000, 16000, 0};
    static const int mpeg25_rates[4] = {11025, 12000, 8000, 0};

    CHECK(len >= 4);
    CHECK(!(data[0] == 'I' && data[1] == 'D' && data[2] == '3'));

    size_t pos = 0;
    int frame_count = 0;
    while (pos < len) {
        CHECK(pos + 4 <= len);
        const uint8_t b0 = data[pos];
        const uint8_t b1 = data[pos + 1];
        const uint8_t b2 = data[pos + 2];
        const uint8_t b3 = data[pos + 3];

        CHECK(b0 == 0xFF && (b1 & 0xE0) == 0xE0);

        const int version_id = (b1 >> 3) & 0x03;
        const int layer = (b1 >> 1) & 0x03;
        CHECK(layer == 1);

        const int bitrate_idx = (b2 >> 4) & 0x0F;
        const int sr_idx = (b2 >> 2) & 0x03;
        const int padding = (b2 >> 1) & 0x01;
        const int ch_mode = (b3 >> 6) & 0x03;

        int bitrate = 0;
        int sr = 0;
        int coeff = 0;
        if (version_id == 3) {
            bitrate = mpeg1_bitrates[bitrate_idx];
            sr = mpeg1_rates[sr_idx];
            coeff = 144;
        } else if (version_id == 2) {
            bitrate = mpeg2_bitrates[bitrate_idx];
            sr = mpeg2_rates[sr_idx];
            coeff = 72;
        } else if (version_id == 0) {
            bitrate = mpeg25_bitrates[bitrate_idx];
            sr = mpeg25_rates[sr_idx];
            coeff = 72;
        } else {
            CHECK(0 && "invalid MPEG version");
        }

        CHECK(sr == expected_sample_rate);
        CHECK(bitrate == expected_bitrate_kbps);
        if (expected_channels == 1) {
            CHECK(ch_mode == 3);
        } else {
            CHECK(ch_mode != 3);
        }

        const size_t frame_size = (size_t)((coeff * bitrate * 1000) / sr + padding);
        CHECK(frame_size > 4);
        CHECK(pos + frame_size <= len);

        if (frame_count == 0) {
            for (size_t k = pos + 4; k + 4 <= pos + frame_size; ++k) {
                CHECK(!(memcmp(data + k, "Xing", 4) == 0 || memcmp(data + k, "Info", 4) == 0));
            }
        }

        pos += frame_size;
        frame_count++;
    }

    CHECK(pos == len);
    CHECK(frame_count > 0);
    return frame_count;
}

typedef struct {
    int id;
    int sample_rate;
    int channels;
    int bitrate_kbps;
} WorkerConfig;

static void *concurrent_worker(void *arg) {
    const WorkerConfig *cfg = (const WorkerConfig *)arg;
    for (int iter = 0; iter < 4; ++iter) {
        LameMp3Context *ctx = lame_mp3_create(cfg->sample_rate, cfg->channels, cfg->bitrate_kbps, 5);
        CHECK(ctx != NULL);

        const int samples_per_frame = cfg->sample_rate / 50;
        const int pcm_bytes_len = samples_per_frame * 2 * cfg->channels;
        uint8_t *pcm = (uint8_t *)malloc((size_t)pcm_bytes_len);
        const int out_cap = lame_mp3_min_buffer_size(samples_per_frame);
        uint8_t *out = (uint8_t *)malloc((size_t)out_cap);
        CHECK(pcm != NULL && out != NULL);

        ByteVec mp3 = {0};
        for (int f = 0; f < 40; ++f) {
            fill_sine_pcm16_le(pcm, samples_per_frame, cfg->sample_rate, cfg->channels,
                               cfg->id * 10000 + f * samples_per_frame);
            const int n = lame_mp3_encode_pcm16(ctx, pcm, pcm_bytes_len, out, out_cap);
            CHECK(n >= 0);
            vec_append(&mp3, out, (size_t)n);
            if (f == 19) {
                const int s = lame_mp3_flush_nogap(ctx, out, out_cap);
                CHECK(s >= 0);
                vec_append(&mp3, out, (size_t)s);
            }
        }
        const int tail = lame_mp3_flush(ctx, out, out_cap);
        CHECK(tail >= 0);
        vec_append(&mp3, out, (size_t)tail);

        const int frames = verify_cbr_mp3_frames(
            mp3.data, mp3.len, cfg->sample_rate, cfg->bitrate_kbps, cfg->channels
        );
        CHECK(frames >= 10);

        lame_mp3_close(ctx);
        vec_free(&mp3);
        free(out);
        free(pcm);
    }
    return NULL;
}

static void test_cold_start_multi_instance_concurrency(void) {
    static const WorkerConfig configs[8] = {
        {0, 16000, 1, 24},
        {1, 16000, 1, 32},
        {2, 8000,  1, 32},
        {3, 44100, 2, 128},
        {4, 16000, 1, 24},
        {5, 22050, 1, 48},
        {6, 32000, 1, 64},
        {7, 48000, 2, 160}
    };
    pthread_t threads[8];
    for (int i = 0; i < 8; ++i) {
        CHECK(pthread_create(&threads[i], NULL, concurrent_worker, (void *)&configs[i]) == 0);
    }
    for (int i = 0; i < 8; ++i) {
        CHECK(pthread_join(threads[i], NULL) == 0);
    }
}

static void test_parameter_and_bounds_validation(void) {
    CHECK(strcmp(lame_mp3_version(), "3.100") == 0);

    CHECK(lame_mp3_create(0, 1, 24, 5) == NULL);
    CHECK(lame_mp3_create(15000, 1, 24, 5) == NULL);
    CHECK(lame_mp3_create(16000, 0, 24, 5) == NULL);
    CHECK(lame_mp3_create(16000, 3, 24, 5) == NULL);
    CHECK(lame_mp3_create(16000, 1, 25, 5) == NULL);
    CHECK(lame_mp3_create(44100, 1, 24, 5) == NULL);
    CHECK(lame_mp3_create(8000, 1, 80, 5) == NULL);
    CHECK(lame_mp3_create(11025, 1, 128, 5) == NULL);
    CHECK(lame_mp3_create(12000, 1, 160, 5) == NULL);
    CHECK(lame_mp3_create(16000, 1, 24, -1) == NULL);
    CHECK(lame_mp3_create(16000, 1, 24, 10) == NULL);

    CHECK(lame_mp3_min_buffer_size(INT_MIN) == LAME_MP3_ERR_INVALID_ARG);
    CHECK(lame_mp3_min_buffer_size(-1) == LAME_MP3_ERR_INVALID_ARG);
    CHECK(lame_mp3_min_buffer_size(0) == 7200);
    CHECK(lame_mp3_min_buffer_size(320) == 7600);
    CHECK(lame_mp3_min_buffer_size(1717981157) == INT_MAX);
    CHECK(lame_mp3_min_buffer_size(1717981158) == LAME_MP3_ERR_INVALID_ARG);
    CHECK(lame_mp3_min_buffer_size(INT_MAX) == LAME_MP3_ERR_INVALID_ARG);

    uint8_t pcm[16] = {0};
    uint8_t out[10240];
    CHECK(lame_mp3_encode_pcm16(NULL, pcm, 4, out, (int)sizeof(out)) == LAME_MP3_ERR_NOT_INITIALIZED);
    CHECK(lame_mp3_flush_nogap(NULL, out, (int)sizeof(out)) == LAME_MP3_ERR_NOT_INITIALIZED);
    CHECK(lame_mp3_flush(NULL, out, (int)sizeof(out)) == LAME_MP3_ERR_NOT_INITIALIZED);

    LameMp3Context *ctx = lame_mp3_create(16000, 1, 24, 5);
    CHECK(ctx != NULL);

    CHECK(lame_mp3_encode_pcm16(ctx, NULL, 4, out, (int)sizeof(out)) == LAME_MP3_ERR_INVALID_ARG);
    CHECK(lame_mp3_encode_pcm16(ctx, NULL, 0, out, (int)sizeof(out)) == 0);
    CHECK(lame_mp3_encode_pcm16(ctx, pcm, 4, NULL, (int)sizeof(out)) == LAME_MP3_ERR_INVALID_ARG);
    CHECK(lame_mp3_encode_pcm16(ctx, pcm, -1, out, (int)sizeof(out)) == LAME_MP3_ERR_INVALID_ARG);
    CHECK(lame_mp3_encode_pcm16(ctx, pcm, INT_MIN, out, (int)sizeof(out)) == LAME_MP3_ERR_INVALID_ARG);
    CHECK(lame_mp3_encode_pcm16(ctx, pcm, 4, out, 0) == LAME_MP3_ERR_INVALID_ARG);
    CHECK(lame_mp3_encode_pcm16(ctx, pcm, 4, out, -1) == LAME_MP3_ERR_INVALID_ARG);
    CHECK(lame_mp3_encode_pcm16(ctx, pcm, 5, out, (int)sizeof(out)) == LAME_MP3_ERR_INVALID_ARG);

    CHECK(lame_mp3_flush_nogap(ctx, out, 7200) == 0);
    CHECK(lame_mp3_flush_nogap(ctx, out, 7199) == LAME_MP3_ERR_BUFFER_TOO_SMALL);
    CHECK(lame_mp3_flush(ctx, out, 7199) == LAME_MP3_ERR_BUFFER_TOO_SMALL);

    const int multi_chunk_samples = 4096;
    const int multi_chunk_bytes = multi_chunk_samples * 2;
    uint8_t *big_pcm = (uint8_t *)malloc((size_t)multi_chunk_bytes);
    CHECK(big_pcm != NULL);
    fill_sine_pcm16_le(big_pcm, multi_chunk_samples, 16000, 1, 0);
    const int needed = lame_mp3_min_buffer_size(multi_chunk_samples);
    uint8_t *big_out = (uint8_t *)malloc((size_t)needed);
    CHECK(big_out != NULL);

    CHECK(lame_mp3_encode_pcm16(ctx, big_pcm, multi_chunk_bytes, big_out, needed - 1)
          == LAME_MP3_ERR_BUFFER_TOO_SMALL);
    const int encoded = lame_mp3_encode_pcm16(ctx, big_pcm, multi_chunk_bytes, big_out, needed);
    CHECK(encoded > 0);
    const int flushed = lame_mp3_flush(ctx, out, 7200);
    CHECK(flushed >= 0);

    ByteVec mp3 = {0};
    vec_append(&mp3, big_out, (size_t)encoded);
    vec_append(&mp3, out, (size_t)flushed);
    verify_cbr_mp3_frames(mp3.data, mp3.len, 16000, 24, 1);

    CHECK(lame_mp3_encode_pcm16(ctx, pcm, 0, out, (int)sizeof(out)) == LAME_MP3_ERR_ALREADY_FLUSHED);
    CHECK(lame_mp3_encode_pcm16(ctx, pcm, 4, out, (int)sizeof(out)) == LAME_MP3_ERR_ALREADY_FLUSHED);
    CHECK(lame_mp3_flush_nogap(ctx, out, 7200) == LAME_MP3_ERR_ALREADY_FLUSHED);
    CHECK(lame_mp3_flush(ctx, out, 7200) == LAME_MP3_ERR_ALREADY_FLUSHED);

    vec_free(&mp3);
    free(big_out);
    free(big_pcm);
    lame_mp3_close(ctx);
    lame_mp3_close(NULL);

    LameMp3Context *stereo = lame_mp3_create(44100, 2, 128, 5);
    CHECK(stereo != NULL);
    CHECK(lame_mp3_encode_pcm16(stereo, pcm, 2, out, (int)sizeof(out)) == LAME_MP3_ERR_INVALID_ARG);
    lame_mp3_close(stereo);
}

static void test_mono_16k_streaming_snapshots_and_extreme_pcm(void) {
    LameMp3Context *ctx = lame_mp3_create(16000, 1, 24, 5);
    CHECK(ctx != NULL);

    ByteVec mp3 = {0};
    uint8_t pcm[640];
    uint8_t out[10240];

    for (int i = 0; i < 320; ++i) {
        const int mod = i % 4;
        if (mod == 0) {
            pcm[i * 2] = 0x00;
            pcm[i * 2 + 1] = 0x80;
        } else if (mod == 1) {
            pcm[i * 2] = 0xFF;
            pcm[i * 2 + 1] = 0x7F;
        } else if (mod == 2) {
            pcm[i * 2] = 0xFF;
            pcm[i * 2 + 1] = 0xFF;
        } else {
            pcm[i * 2] = 0x00;
            pcm[i * 2 + 1] = 0x00;
        }
    }
    const int n0 = lame_mp3_encode_pcm16(ctx, pcm, (int)sizeof(pcm), out, (int)sizeof(out));
    CHECK(n0 >= 0);
    vec_append(&mp3, out, (size_t)n0);

    for (int frame = 1; frame < 150; ++frame) {
        fill_sine_pcm16_le(pcm, 320, 16000, 1, frame * 320);
        const int written = lame_mp3_encode_pcm16(ctx, pcm, (int)sizeof(pcm), out, (int)sizeof(out));
        CHECK(written >= 0);
        vec_append(&mp3, out, (size_t)written);

        if (frame == 49 || frame == 99) {
            const int snap1 = lame_mp3_flush_nogap(ctx, out, (int)sizeof(out));
            CHECK(snap1 >= 0);
            vec_append(&mp3, out, (size_t)snap1);
            const int snap2 = lame_mp3_flush_nogap(ctx, out, (int)sizeof(out));
            CHECK(snap2 == 0);
            const int snap_frames = verify_cbr_mp3_frames(mp3.data, mp3.len, 16000, 24, 1);
            CHECK(snap_frames >= (frame == 49 ? 20 : 45));
        }
    }

    const int tail = lame_mp3_flush(ctx, out, (int)sizeof(out));
    CHECK(tail >= 0);
    vec_append(&mp3, out, (size_t)tail);

    const int total_frames = verify_cbr_mp3_frames(mp3.data, mp3.len, 16000, 24, 1);
    CHECK(total_frames >= 80 && total_frames <= 92);

    lame_mp3_close(ctx);
    vec_free(&mp3);
}

static void test_mpeg25_and_mpeg1_max_frame_size(void) {
    {
        LameMp3Context *ctx = lame_mp3_create(8000, 1, 64, 5);
        CHECK(ctx != NULL);
        const int samples = 8000;
        uint8_t *pcm = (uint8_t *)malloc((size_t)(samples * 2));
        const int out_cap = lame_mp3_min_buffer_size(samples);
        uint8_t *out = (uint8_t *)malloc((size_t)out_cap);
        CHECK(pcm != NULL && out != NULL);

        fill_sine_pcm16_le(pcm, samples, 8000, 1, 0);
        ByteVec mp3 = {0};
        const int n = lame_mp3_encode_pcm16(ctx, pcm, samples * 2, out, out_cap);
        CHECK(n > 0);
        vec_append(&mp3, out, (size_t)n);
        uint8_t flush_buf[7200];
        const int tail = lame_mp3_flush(ctx, flush_buf, 7200);
        CHECK(tail >= 0);
        vec_append(&mp3, flush_buf, (size_t)tail);

        const int frames = verify_cbr_mp3_frames(mp3.data, mp3.len, 8000, 64, 1);
        CHECK(frames >= 13 && frames <= 18);

        lame_mp3_close(ctx);
        vec_free(&mp3);
        free(out);
        free(pcm);
    }

    {
        LameMp3Context *ctx = lame_mp3_create(32000, 2, 320, 5);
        CHECK(ctx != NULL);
        const int samples = 32000;
        uint8_t *pcm = (uint8_t *)malloc((size_t)(samples * 4));
        const int out_cap = lame_mp3_min_buffer_size(samples);
        uint8_t *out = (uint8_t *)malloc((size_t)out_cap);
        CHECK(pcm != NULL && out != NULL);

        fill_sine_pcm16_le(pcm, samples, 32000, 2, 0);
        ByteVec mp3 = {0};
        const int n = lame_mp3_encode_pcm16(ctx, pcm, samples * 4, out, out_cap);
        CHECK(n > 0);
        vec_append(&mp3, out, (size_t)n);
        uint8_t flush_buf[7200];
        const int tail = lame_mp3_flush(ctx, flush_buf, 7200);
        CHECK(tail >= 0);
        vec_append(&mp3, flush_buf, (size_t)tail);

        const int frames = verify_cbr_mp3_frames(mp3.data, mp3.len, 32000, 320, 2);
        CHECK(frames >= 26 && frames <= 32);

        lame_mp3_close(ctx);
        vec_free(&mp3);
        free(out);
        free(pcm);
    }
}

int main(int argc, char **argv) {
    test_cold_start_multi_instance_concurrency();
    test_parameter_and_bounds_validation();
    test_mono_16k_streaming_snapshots_and_extreme_pcm();
    test_mpeg25_and_mpeg1_max_frame_size();

    if (argc >= 2) {
        LameMp3Context *ctx = lame_mp3_create(16000, 1, 24, 5);
        CHECK(ctx != NULL);
        FILE *fp = fopen(argv[1], "wb");
        CHECK(fp != NULL);
        uint8_t pcm[640];
        uint8_t out[10240];
        for (int f = 0; f < 100; ++f) {
            fill_sine_pcm16_le(pcm, 320, 16000, 1, f * 320);
            const int n = lame_mp3_encode_pcm16(ctx, pcm, (int)sizeof(pcm), out, (int)sizeof(out));
            CHECK(n >= 0);
            if (n > 0) {
                CHECK(fwrite(out, 1, (size_t)n, fp) == (size_t)n);
            }
            if (f == 49) {
                const int s = lame_mp3_flush_nogap(ctx, out, (int)sizeof(out));
                CHECK(s >= 0);
                if (s > 0) {
                    CHECK(fwrite(out, 1, (size_t)s, fp) == (size_t)s);
                }
            }
        }
        const int tail = lame_mp3_flush(ctx, out, (int)sizeof(out));
        CHECK(tail >= 0);
        if (tail > 0) {
            CHECK(fwrite(out, 1, (size_t)tail, fp) == (size_t)tail);
        }
        fclose(fp);
        lame_mp3_close(ctx);
    }

    printf("ALL LAME HOST TESTS PASSED\n");
    return 0;
}
