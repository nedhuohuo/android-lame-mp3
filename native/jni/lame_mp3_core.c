#include "lame_mp3_core.h"

#include "lame.h"

#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#ifdef __ANDROID__
#include <android/log.h>
#define LAME_MP3_LOG_TAG "LameMp3"
#endif

/*
 * All per-instance scratch buffers live inside the heap-allocated context so
 * encode/flush hot paths use < 256 bytes of native stack and perform zero mallocs.
 */
struct LameMp3Context {
    lame_global_flags *gfp;
    int sample_rate;
    int channel_num;
    int bitrate_kbps;
    int flushed;
    int broken;
    short pcm_chunk[LAME_MP3_CHUNK_SAMPLES * 2];
    uint8_t raw_scratch[LAME_MP3_CHUNK_SAMPLES * 4];
    uint8_t mp3_scratch[LAME_MP3_SCRATCH_MP3_BYTES];
};

static void lame_mp3_noop_log(const char *format, va_list ap) {
    (void)format;
    (void)ap;
}

static void lame_mp3_error_log(const char *format, va_list ap) {
#ifdef __ANDROID__
    if (format == NULL) {
        return;
    }
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
#endif
    __android_log_vprint(ANDROID_LOG_ERROR, LAME_MP3_LOG_TAG, format, ap);
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#else
    (void)format;
    (void)ap;
#endif
}

static int is_valid_sample_rate(int sample_rate) {
    switch (sample_rate) {
        case 8000:
        case 11025:
        case 12000:
        case 16000:
        case 22050:
        case 24000:
        case 32000:
        case 44100:
        case 48000:
            return 1;
        default:
            return 0;
    }
}

/* Matches LAME 3.100 bitrate_table[] across all three MPEG Layer III tiers. */
static int is_valid_bitrate(int sample_rate, int bitrate_kbps) {
    if (sample_rate >= 32000) {
        /* MPEG-1 Layer III (32 / 44.1 / 48 kHz) */
        switch (bitrate_kbps) {
            case 32:
            case 40:
            case 48:
            case 56:
            case 64:
            case 80:
            case 96:
            case 112:
            case 128:
            case 160:
            case 192:
            case 224:
            case 256:
            case 320:
                return 1;
            default:
                return 0;
        }
    }

    if (sample_rate >= 16000) {
        /* MPEG-2 Layer III (16 / 22.05 / 24 kHz) */
        switch (bitrate_kbps) {
            case 8:
            case 16:
            case 24:
            case 32:
            case 40:
            case 48:
            case 56:
            case 64:
            case 80:
            case 96:
            case 112:
            case 128:
            case 144:
            case 160:
                return 1;
            default:
                return 0;
        }
    }

    /* MPEG-2.5 Layer III (8 / 11.025 / 12 kHz): max 64 kbps in LAME bitrate_table[2] */
    switch (bitrate_kbps) {
        case 8:
        case 16:
        case 24:
        case 32:
        case 40:
        case 48:
        case 56:
        case 64:
            return 1;
        default:
            return 0;
    }
}

static void decode_pcm16_le(const uint8_t *src, int sample_count, short *dst) {
    for (int i = 0; i < sample_count; ++i) {
        const size_t offset = (size_t)i * 2u;
        const uint16_t raw = (uint16_t)src[offset] | ((uint16_t)src[offset + 1u] << 8u);
        int16_t sample;
        memcpy(&sample, &raw, sizeof(sample));
        dst[i] = (short)sample;
    }
}

const char *lame_mp3_version(void) {
    return get_lame_short_version();
}

int lame_mp3_min_buffer_size(int samples_per_channel) {
    if (samples_per_channel < 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }
    /* ceil(1.25 * samples) + 7200 = samples + (samples + 3) / 4 + 7200 */
    const int64_t required = (int64_t)samples_per_channel +
                             (((int64_t)samples_per_channel + 3) / 4) +
                             (int64_t)LAME_MP3_FLUSH_MIN_BUFFER_SIZE;
    if (required > INT_MAX) {
        return LAME_MP3_ERR_INVALID_ARG;
    }
    return (int)required;
}

int lame_mp3_channel_num(const LameMp3Context *ctx) {
    return ctx != NULL ? ctx->channel_num : 0;
}

LameMp3Context *lame_mp3_create(int sample_rate, int channel_num, int bitrate_kbps, int quality) {
    if (!is_valid_sample_rate(sample_rate) ||
        (channel_num != 1 && channel_num != 2) ||
        !is_valid_bitrate(sample_rate, bitrate_kbps) ||
        quality < 0 || quality > 9) {
        return NULL;
    }

    LameMp3Context *ctx = (LameMp3Context *)calloc(1, sizeof(LameMp3Context));
    if (ctx == NULL) {
        return NULL;
    }

    lame_global_flags *gfp = lame_init();
    if (gfp == NULL) {
        free(ctx);
        return NULL;
    }

    lame_set_errorf(gfp, lame_mp3_error_log);
    lame_set_debugf(gfp, lame_mp3_noop_log);
    lame_set_msgf(gfp, lame_mp3_noop_log);

    /* Configure deterministic CBR stream without Xing VBR header or ID3 tags. */
    if (lame_set_in_samplerate(gfp, sample_rate) < 0 ||
        lame_set_out_samplerate(gfp, sample_rate) < 0 ||
        lame_set_num_channels(gfp, channel_num) < 0 ||
        lame_set_mode(gfp, channel_num == 1 ? MONO : JOINT_STEREO) < 0 ||
        lame_set_VBR(gfp, vbr_off) < 0 ||
        lame_set_brate(gfp, bitrate_kbps) < 0 ||
        lame_set_quality(gfp, quality) < 0 ||
        lame_set_bWriteVbrTag(gfp, 0) < 0) {
        lame_close(gfp);
        free(ctx);
        return NULL;
    }
    lame_set_write_id3tag_automatic(gfp, 0);

    if (lame_init_params(gfp) < 0 ||
        lame_get_brate(gfp) != bitrate_kbps ||
        lame_get_out_samplerate(gfp) != sample_rate) {
        lame_close(gfp);
        free(ctx);
        return NULL;
    }

    ctx->gfp = gfp;
    ctx->sample_rate = sample_rate;
    ctx->channel_num = channel_num;
    ctx->bitrate_kbps = bitrate_kbps;
    ctx->flushed = 0;
    ctx->broken = 0;
    return ctx;
}

int lame_mp3_encode_pcm16(
    LameMp3Context *ctx,
    const uint8_t *pcm_bytes,
    int pcm_byte_len,
    uint8_t *mp3_out,
    int mp3_out_capacity
) {
    if (ctx == NULL || ctx->gfp == NULL) {
        return LAME_MP3_ERR_NOT_INITIALIZED;
    }
    if (ctx->flushed) {
        return LAME_MP3_ERR_ALREADY_FLUSHED;
    }
    if (ctx->broken) {
        return LAME_MP3_ERR_INTERNAL;
    }
    if (pcm_byte_len < 0 || mp3_out == NULL || mp3_out_capacity <= 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }
    if (pcm_byte_len == 0) {
        return 0;
    }
    if (pcm_bytes == NULL) {
        return LAME_MP3_ERR_INVALID_ARG;
    }

    const int frame_bytes = 2 * ctx->channel_num;
    if ((pcm_byte_len % frame_bytes) != 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }

    int remaining_samples = pcm_byte_len / frame_bytes;
    /* Upfront capacity validation prevents partial-chunk state desync and LAME mfbuf overflow. */
    const int min_out = lame_mp3_min_buffer_size(remaining_samples);
    if (min_out < 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }
    if (mp3_out_capacity < min_out) {
        return LAME_MP3_ERR_BUFFER_TOO_SMALL;
    }

    int pcm_byte_offset = 0;
    int total_written = 0;

    while (remaining_samples > 0) {
        const int remaining_out = mp3_out_capacity - total_written;
        /* Never pass 0 to LAME; mp3buf_size == 0 disables LAME's bounds checks. */
        if (remaining_out <= 0) {
            ctx->broken = 1;
            return LAME_MP3_ERR_BUFFER_TOO_SMALL;
        }

        const int chunk_samples = remaining_samples > LAME_MP3_CHUNK_SAMPLES
                                      ? LAME_MP3_CHUNK_SAMPLES
                                      : remaining_samples;
        const int total_short_count = chunk_samples * ctx->channel_num;
        decode_pcm16_le(pcm_bytes + pcm_byte_offset, total_short_count, ctx->pcm_chunk);

        int written;
        if (ctx->channel_num == 1) {
            written = lame_encode_buffer(
                ctx->gfp,
                ctx->pcm_chunk,
                NULL,
                chunk_samples,
                mp3_out + total_written,
                remaining_out
            );
        } else {
            written = lame_encode_buffer_interleaved(
                ctx->gfp,
                ctx->pcm_chunk,
                chunk_samples,
                mp3_out + total_written,
                remaining_out
            );
        }

        if (written < 0) {
            ctx->broken = 1;
            return written;
        }
        if (written > remaining_out) {
            ctx->broken = 1;
            return LAME_MP3_ERR_INTERNAL;
        }

        total_written += written;
        pcm_byte_offset += chunk_samples * frame_bytes;
        remaining_samples -= chunk_samples;
    }

    return total_written;
}

int lame_mp3_flush_nogap(
    LameMp3Context *ctx,
    uint8_t *mp3_out,
    int mp3_out_capacity
) {
    if (ctx == NULL || ctx->gfp == NULL) {
        return LAME_MP3_ERR_NOT_INITIALIZED;
    }
    if (ctx->flushed) {
        return LAME_MP3_ERR_ALREADY_FLUSHED;
    }
    if (ctx->broken) {
        return LAME_MP3_ERR_INTERNAL;
    }
    if (mp3_out == NULL || mp3_out_capacity <= 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }
    if (mp3_out_capacity < LAME_MP3_FLUSH_MIN_BUFFER_SIZE) {
        return LAME_MP3_ERR_BUFFER_TOO_SMALL;
    }
    /* Avoid LAME compute_flushbits underflow / spurious error log before frame 0 is emitted. */
    if (lame_get_frameNum(ctx->gfp) == 0) {
        return 0;
    }

    const int written = lame_encode_flush_nogap(ctx->gfp, mp3_out, mp3_out_capacity);
    if (written < 0) {
        ctx->broken = 1;
        return written;
    }
    if (written > mp3_out_capacity) {
        ctx->broken = 1;
        return LAME_MP3_ERR_INTERNAL;
    }
    return written;
}

int lame_mp3_flush(
    LameMp3Context *ctx,
    uint8_t *mp3_out,
    int mp3_out_capacity
) {
    if (ctx == NULL || ctx->gfp == NULL) {
        return LAME_MP3_ERR_NOT_INITIALIZED;
    }
    if (ctx->flushed) {
        return LAME_MP3_ERR_ALREADY_FLUSHED;
    }
    if (ctx->broken) {
        return LAME_MP3_ERR_INTERNAL;
    }
    if (mp3_out == NULL || mp3_out_capacity <= 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }
    if (mp3_out_capacity < LAME_MP3_FLUSH_MIN_BUFFER_SIZE) {
        return LAME_MP3_ERR_BUFFER_TOO_SMALL;
    }

    ctx->flushed = 1;
    const int written = lame_encode_flush(ctx->gfp, mp3_out, mp3_out_capacity);
    if (written < 0) {
        ctx->broken = 1;
        return written;
    }
    if (written > mp3_out_capacity) {
        ctx->broken = 1;
        return LAME_MP3_ERR_INTERNAL;
    }
    return written;
}

void lame_mp3_mark_broken(LameMp3Context *ctx) {
    if (ctx != NULL) {
        ctx->broken = 1;
    }
}

uint8_t *lame_mp3_raw_scratch(LameMp3Context *ctx) {
    return ctx != NULL ? ctx->raw_scratch : NULL;
}

uint8_t *lame_mp3_out_scratch(LameMp3Context *ctx) {
    return ctx != NULL ? ctx->mp3_scratch : NULL;
}

void lame_mp3_close(LameMp3Context *ctx) {
    if (ctx == NULL) {
        return;
    }
    if (ctx->gfp != NULL) {
        lame_close(ctx->gfp);
        ctx->gfp = NULL;
    }
    free(ctx);
}
