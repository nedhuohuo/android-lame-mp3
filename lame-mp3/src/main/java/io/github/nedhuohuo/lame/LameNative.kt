package io.github.nedhuohuo.lame

import android.util.Log

/**
 * `liblame_mp3.so`（基于官方 LAME 3.100 封装）的底层 JNI 入口。
 *
 * 所有 native 方法均为多实例句柄语义（由 `handle` 标识独立编码器上下文），
 * 外部请通过线程安全、带生命周期保护的 [LameMp3Encoder] 调用。
 */
internal object LameNative {

    private const val TAG = "LameNative"
    private const val LIB_NAME = "lame_mp3"

    const val FLUSH_MIN_BUFFER_SIZE = 7200

    const val ERR_BUFFER_TOO_SMALL = -1
    const val ERR_MALLOC = -2
    const val ERR_NOT_INITIALIZED = -3
    const val ERR_INTERNAL = -4
    const val ERR_INVALID_ARG = -10
    const val ERR_JNI = -11
    const val ERR_ALREADY_FLUSHED = -12

    @Volatile
    private var loaded: Boolean = false

    init {
        loaded = try {
            System.loadLibrary(LIB_NAME)
            true
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "loadLibrary($LIB_NAME) failed: ${error.message}")
            false
        }
    }

    fun isLoaded(): Boolean = loaded

    external fun nativeGetVersion(): String

    external fun nativeCreate(
        sampleRate: Int,
        channelNum: Int,
        bitRateKbps: Int,
        quality: Int
    ): Long

    external fun nativeMinMp3BufferSize(samplesPerChannel: Int): Int

    external fun nativeEncodePcm16(
        handle: Long,
        pcmBytes: ByteArray,
        pcmOffset: Int,
        pcmByteLen: Int,
        mp3Out: ByteArray,
        mp3OutOffset: Int,
        mp3OutCapacity: Int
    ): Int

    external fun nativeFlushNogap(
        handle: Long,
        mp3Out: ByteArray,
        mp3OutOffset: Int,
        mp3OutCapacity: Int
    ): Int

    external fun nativeFlush(
        handle: Long,
        mp3Out: ByteArray,
        mp3OutOffset: Int,
        mp3OutCapacity: Int
    ): Int

    external fun nativeClose(handle: Long)
}
