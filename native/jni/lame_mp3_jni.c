#include "lame_mp3_core.h"

#include <jni.h>
#include <stdint.h>
#include <stdlib.h>

static LameMp3Context *from_handle(jlong handle) {
    if (handle == 0) {
        return NULL;
    }
    /* Reject upper-bit truncation on 32-bit ABIs while allowing 64-bit ARM TBI tagged pointers. */
    const uint64_t raw = (uint64_t)handle;
    if (raw > (uint64_t)UINTPTR_MAX) {
        return NULL;
    }
    return (LameMp3Context *)(uintptr_t)raw;
}

static int validate_slice(jsize array_len, jint offset, jint length) {
    if (offset < 0 || length < 0 || array_len < 0) {
        return 0;
    }
    /* Subtraction avoids signed integer overflow on offset + length. */
    return offset <= array_len && length <= (array_len - offset);
}

JNIEXPORT jstring JNICALL
Java_io_github_nedhuohuo_lame_LameNative_nativeGetVersion(
    JNIEnv *env,
    jobject thiz
) {
    (void)thiz;
    const char *version = lame_mp3_version();
    return (*env)->NewStringUTF(env, version != NULL ? version : "");
}

JNIEXPORT jlong JNICALL
Java_io_github_nedhuohuo_lame_LameNative_nativeCreate(
    JNIEnv *env,
    jobject thiz,
    jint sample_rate,
    jint channel_num,
    jint bitrate_kbps,
    jint quality
) {
    (void)env;
    (void)thiz;
    LameMp3Context *ctx = lame_mp3_create(
        (int)sample_rate,
        (int)channel_num,
        (int)bitrate_kbps,
        (int)quality
    );
    return (jlong)(uintptr_t)ctx;
}

JNIEXPORT jint JNICALL
Java_io_github_nedhuohuo_lame_LameNative_nativeMinMp3BufferSize(
    JNIEnv *env,
    jobject thiz,
    jint samples_per_channel
) {
    (void)env;
    (void)thiz;
    return (jint)lame_mp3_min_buffer_size((int)samples_per_channel);
}

JNIEXPORT jint JNICALL
Java_io_github_nedhuohuo_lame_LameNative_nativeEncodePcm16(
    JNIEnv *env,
    jobject thiz,
    jlong handle,
    jbyteArray pcm_bytes,
    jint pcm_offset,
    jint pcm_byte_len,
    jbyteArray mp3_out,
    jint mp3_out_offset,
    jint mp3_out_capacity
) {
    (void)thiz;
    LameMp3Context *ctx = from_handle(handle);
    if (ctx == NULL) {
        return LAME_MP3_ERR_NOT_INITIALIZED;
    }
    if (pcm_bytes == NULL || mp3_out == NULL || mp3_out_capacity <= 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }

    const jsize pcm_array_len = (*env)->GetArrayLength(env, pcm_bytes);
    const jsize mp3_array_len = (*env)->GetArrayLength(env, mp3_out);
    if (!validate_slice(pcm_array_len, pcm_offset, pcm_byte_len) ||
        !validate_slice(mp3_array_len, mp3_out_offset, mp3_out_capacity)) {
        return LAME_MP3_ERR_INVALID_ARG;
    }

    uint8_t *raw_scratch = lame_mp3_raw_scratch(ctx);
    uint8_t *mp3_scratch = lame_mp3_out_scratch(ctx);

    if (pcm_byte_len == 0) {
        /* Delegate to core so flushed/broken state checks stay single-source-of-truth. */
        return (jint)lame_mp3_encode_pcm16(ctx, NULL, 0, mp3_scratch, 1);
    }

    const int channel_num = lame_mp3_channel_num(ctx);
    const int frame_bytes = 2 * channel_num;
    if (frame_bytes <= 0 || (pcm_byte_len % frame_bytes) != 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }

    int remaining_samples = (int)pcm_byte_len / frame_bytes;
    const int min_out = lame_mp3_min_buffer_size(remaining_samples);
    if (min_out < 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }
    if (mp3_out_capacity < min_out) {
        return LAME_MP3_ERR_BUFFER_TOO_SMALL;
    }

    /* Stream in bounded chunks using per-context heap scratch: zero mallocs, <256B stack. */
    jint current_pcm_offset = pcm_offset;
    jint total_written = 0;

    while (remaining_samples > 0) {
        const int chunk_samples = remaining_samples > LAME_MP3_CHUNK_SAMPLES
                                      ? LAME_MP3_CHUNK_SAMPLES
                                      : remaining_samples;
        const jint chunk_bytes = (jint)(chunk_samples * frame_bytes);

        (*env)->GetByteArrayRegion(env, pcm_bytes, current_pcm_offset, chunk_bytes, (jbyte *)raw_scratch);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            if (total_written > 0) {
                lame_mp3_mark_broken(ctx);
            }
            return LAME_MP3_ERR_JNI;
        }

        const int written = lame_mp3_encode_pcm16(
            ctx,
            raw_scratch,
            (int)chunk_bytes,
            mp3_scratch,
            LAME_MP3_SCRATCH_MP3_BYTES
        );
        if (written < 0) {
            return (jint)written;
        }
        if (written > (mp3_out_capacity - total_written)) {
            lame_mp3_mark_broken(ctx);
            return LAME_MP3_ERR_BUFFER_TOO_SMALL;
        }

        if (written > 0) {
            (*env)->SetByteArrayRegion(
                env,
                mp3_out,
                mp3_out_offset + total_written,
                (jsize)written,
                (const jbyte *)mp3_scratch
            );
            if ((*env)->ExceptionCheck(env)) {
                (*env)->ExceptionClear(env);
                lame_mp3_mark_broken(ctx);
                return LAME_MP3_ERR_JNI;
            }
            total_written += (jint)written;
        }

        current_pcm_offset += chunk_bytes;
        remaining_samples -= chunk_samples;
    }

    return total_written;
}

static jint jni_flush_common(
    JNIEnv *env,
    jlong handle,
    jbyteArray mp3_out,
    jint mp3_out_offset,
    jint mp3_out_capacity,
    int is_nogap
) {
    LameMp3Context *ctx = from_handle(handle);
    if (ctx == NULL) {
        return LAME_MP3_ERR_NOT_INITIALIZED;
    }
    if (mp3_out == NULL || mp3_out_capacity <= 0) {
        return LAME_MP3_ERR_INVALID_ARG;
    }

    const jsize mp3_array_len = (*env)->GetArrayLength(env, mp3_out);
    if (!validate_slice(mp3_array_len, mp3_out_offset, mp3_out_capacity)) {
        return LAME_MP3_ERR_INVALID_ARG;
    }
    if (mp3_out_capacity < LAME_MP3_FLUSH_MIN_BUFFER_SIZE) {
        return LAME_MP3_ERR_BUFFER_TOO_SMALL;
    }

    uint8_t *mp3_scratch = lame_mp3_out_scratch(ctx);
    const int scratch_cap = mp3_out_capacity < LAME_MP3_SCRATCH_MP3_BYTES
                                ? (int)mp3_out_capacity
                                : LAME_MP3_SCRATCH_MP3_BYTES;

    int result = is_nogap
                     ? lame_mp3_flush_nogap(ctx, mp3_scratch, scratch_cap)
                     : lame_mp3_flush(ctx, mp3_scratch, scratch_cap);
    if (result > 0) {
        (*env)->SetByteArrayRegion(env, mp3_out, mp3_out_offset, (jsize)result, (const jbyte *)mp3_scratch);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            lame_mp3_mark_broken(ctx);
            return LAME_MP3_ERR_JNI;
        }
    }
    return (jint)result;
}

JNIEXPORT jint JNICALL
Java_io_github_nedhuohuo_lame_LameNative_nativeFlushNogap(
    JNIEnv *env,
    jobject thiz,
    jlong handle,
    jbyteArray mp3_out,
    jint mp3_out_offset,
    jint mp3_out_capacity
) {
    (void)thiz;
    return jni_flush_common(env, handle, mp3_out, mp3_out_offset, mp3_out_capacity, 1);
}

JNIEXPORT jint JNICALL
Java_io_github_nedhuohuo_lame_LameNative_nativeFlush(
    JNIEnv *env,
    jobject thiz,
    jlong handle,
    jbyteArray mp3_out,
    jint mp3_out_offset,
    jint mp3_out_capacity
) {
    (void)thiz;
    return jni_flush_common(env, handle, mp3_out, mp3_out_offset, mp3_out_capacity, 0);
}

JNIEXPORT void JNICALL
Java_io_github_nedhuohuo_lame_LameNative_nativeClose(
    JNIEnv *env,
    jobject thiz,
    jlong handle
) {
    (void)env;
    (void)thiz;
    lame_mp3_close(from_handle(handle));
}
