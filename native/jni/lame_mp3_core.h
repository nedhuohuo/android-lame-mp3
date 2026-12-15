#ifndef LAME_MP3_CORE_H
#define LAME_MP3_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Minimum output buffer size required by LAME flush routines (per lame.h). */
#define LAME_MP3_FLUSH_MIN_BUFFER_SIZE 7200

/* Internal chunk size in samples per channel (shared by core and JNI layer). */
#define LAME_MP3_CHUNK_SAMPLES 2048

/* Scratch MP3 buffer capacity >= ceil(1.25 * 2048) + 7200 = 9760 bytes. */
#define LAME_MP3_SCRATCH_MP3_BYTES 10240

/* Status / error codes returned by encode and flush APIs (>= 0 means bytes written). */
#define LAME_MP3_ERR_BUFFER_TOO_SMALL (-1)
#define LAME_MP3_ERR_MALLOC           (-2)
#define LAME_MP3_ERR_NOT_INITIALIZED  (-3)
#define LAME_MP3_ERR_INTERNAL         (-4)
#define LAME_MP3_ERR_INVALID_ARG      (-10)
#define LAME_MP3_ERR_JNI              (-11)
#define LAME_MP3_ERR_ALREADY_FLUSHED  (-12)

typedef struct LameMp3Context LameMp3Context;

/* Returns LAME short version string (e.g. "3.100"). */
const char *lame_mp3_version(void);

/*
 * Creates an isolated CBR MP3 encoder context (no Xing/VBR header, no ID3 tags).
 *
 * Supported parameters:
 * - sample_rate: standard MPEG-1/2/2.5 rates (8000..48000 Hz)
 * - channel_num: 1 (mono) or 2 (interleaved stereo)
 * - bitrate_kbps: valid CBR bitrate for the chosen MPEG tier:
 *     MPEG-1   (32000/44100/48000 Hz): 32..320 kbps
 *     MPEG-2   (16000/22050/24000 Hz): 8..160 kbps
 *     MPEG-2.5 (8000/11025/12000 Hz):  8..64 kbps
 * - quality: LAME algorithm quality 0 (best/slowest) .. 9 (fastest)
 *
 * Returns NULL on invalid parameters or initialization failure.
 */
LameMp3Context *lame_mp3_create(int sample_rate, int channel_num, int bitrate_kbps, int quality);

/*
 * Computes LAME's worst-case MP3 output buffer size (ceil(1.25 * samples_per_channel) + 7200).
 * Returns LAME_MP3_ERR_INVALID_ARG (-10) on invalid argument or integer overflow.
 */
int lame_mp3_min_buffer_size(int samples_per_channel);

/* Returns the configured channel count (1 or 2), or 0 if ctx is NULL. */
int lame_mp3_channel_num(const LameMp3Context *ctx);

/*
 * Encodes little-endian signed 16-bit PCM bytes into MP3 frames.
 * - pcm_byte_len must be a non-negative multiple of (2 * channel_num).
 * - When pcm_byte_len > 0, mp3_out_capacity must be >= lame_mp3_min_buffer_size(samples_per_channel)
 *   upfront so partial-chunk failures cannot desynchronize LAME state.
 *
 * Returns bytes written (>= 0) or a negative LAME_MP3_ERR_* code.
 */
int lame_mp3_encode_pcm16(
    LameMp3Context *ctx,
    const uint8_t *pcm_bytes,
    int pcm_byte_len,
    uint8_t *mp3_out,
    int mp3_out_capacity
);

/*
 * Flushes MP3 bit reservoir and pads the last frame with ancillary data so the MP3
 * prefix emitted so far is self-contained and decodable, while keeping PCM/MDCT state
 * intact so encoding can continue seamlessly.
 *
 * Returns 0 early if no MP3 frame has been emitted yet (frame_number == 0).
 * Requires mp3_out_capacity >= LAME_MP3_FLUSH_MIN_BUFFER_SIZE (7200).
 * Returns bytes written (>= 0) or a negative LAME_MP3_ERR_* code.
 */
int lame_mp3_flush_nogap(
    LameMp3Context *ctx,
    uint8_t *mp3_out,
    int mp3_out_capacity
);

/*
 * Finalizes the MP3 stream by flushing internal PCM and MP3 buffers.
 * Marks the context as flushed; subsequent encode/flush calls return LAME_MP3_ERR_ALREADY_FLUSHED.
 *
 * Requires mp3_out_capacity >= LAME_MP3_FLUSH_MIN_BUFFER_SIZE (7200).
 * Returns bytes written (>= 0) or a negative LAME_MP3_ERR_* code.
 */
int lame_mp3_flush(
    LameMp3Context *ctx,
    uint8_t *mp3_out,
    int mp3_out_capacity
);

/* Marks context broken (used by JNI wrapper on unexpected array copy failure). */
void lame_mp3_mark_broken(LameMp3Context *ctx);

/* Accessors to per-context heap scratch buffers (eliminates JNI stack bloat and malloc churn). */
uint8_t *lame_mp3_raw_scratch(LameMp3Context *ctx);
uint8_t *lame_mp3_out_scratch(LameMp3Context *ctx);

/* Releases LAME resources and frees the context. Safe to call with NULL. */
void lame_mp3_close(LameMp3Context *ctx);

#ifdef __cplusplus
}
#endif

#endif /* LAME_MP3_CORE_H */
