package io.github.nedhuohuo.lame

import android.util.Log
import java.io.Closeable
import java.io.IOException
import java.io.OutputStream

/**
 * 基于 `liblame_mp3.so`（LAME 3.100）的多实例 CBR MP3 流式编码器。
 *
 * 特性与并发契约：
 * 1. 每个实例持有独立的 native LAME 句柄，支持多会话并发编码互不干扰；
 * 2. 内部通过 [lock] 串行化单实例的编码、刷新与释放，防止跨线程 double-free / use-after-free；
 *    注意：[lock] 在 `output.write(...)` 期间保持持有以保护共享输出缓冲与帧顺序，
 *    调用方不得在主线程调用 [close]，也不应传入与 [close] 存在反向锁依赖的阻塞 [OutputStream]；
 * 3. 大块 PCM 自动按 [MAX_SAMPLES_PER_CALL] 分片编码，输出缓冲固定为 [MP3_BUFFER_SIZE] 字节，
 *    避免堆长期膨胀及 native 堆分配，并在 [close] 时释放缓冲引用。
 */
class LameMp3Encoder private constructor(
    private var nativeHandle: Long,
    private val channelNum: Int
) : Closeable {

    private val lock = Any()
    private val frameBytes = 2 * channelNum
    private var mp3Buffer = ByteArray(MP3_BUFFER_SIZE)

    /**
     * 编码一段小端 16-bit PCM 数据并写入 [output]。
     *
     * @return 写入的 MP3 字节数（>= 0），或负数错误码（见 Companion `ERR_*`）
     */
    @JvmOverloads
    fun encodePcm16(
        pcmBytes: ByteArray,
        output: OutputStream,
        offset: Int = 0,
        length: Int = pcmBytes.size - offset
    ): Int = synchronized(lock) {
        val handle = nativeHandle
        if (handle == 0L) {
            return@synchronized ERR_NOT_INITIALIZED
        }
        if (offset < 0 || length < 0 || offset > pcmBytes.size - length || length % frameBytes != 0) {
            Log.e(TAG, "encodePcm16 invalid args: arraySize=${pcmBytes.size}, offset=$offset, length=$length, frameBytes=$frameBytes")
            return@synchronized ERR_INVALID_ARG
        }
        if (length == 0) {
            // 透传至 native 以保持 flushed / broken 状态校验一致
            return@synchronized LameNative.nativeEncodePcm16(
                handle = handle,
                pcmBytes = pcmBytes,
                pcmOffset = offset,
                pcmByteLen = 0,
                mp3Out = mp3Buffer,
                mp3OutOffset = 0,
                mp3OutCapacity = mp3Buffer.size
            )
        }

        val maxChunkBytes = MAX_SAMPLES_PER_CALL * frameBytes
        var currentOffset = offset
        var remainingBytes = length
        var totalWritten = 0

        while (remainingBytes > 0) {
            val chunkBytes = minOf(remainingBytes, maxChunkBytes)
            val written = LameNative.nativeEncodePcm16(
                handle = handle,
                pcmBytes = pcmBytes,
                pcmOffset = currentOffset,
                pcmByteLen = chunkBytes,
                mp3Out = mp3Buffer,
                mp3OutOffset = 0,
                mp3OutCapacity = mp3Buffer.size
            )
            if (written < 0) {
                Log.e(TAG, "encodePcm16 failed: code=$written")
                return@synchronized written
            }
            val ioResult = writeBuffer(output, written)
            if (ioResult < 0) {
                return@synchronized ioResult
            }
            totalWritten += ioResult
            currentOffset += chunkBytes
            remainingBytes -= chunkBytes
        }

        totalWritten
    }

    /**
     * 刷新位池并将当前最后一帧补齐为完整可解码 MP3 帧，随后可继续无间隙编码后续 PCM（用于流式累计快照）。
     *
     * @return 写入的 MP3 字节数（>= 0），或负数错误码
     */
    fun flushNogap(output: OutputStream): Int = synchronized(lock) {
        val handle = nativeHandle
        if (handle == 0L) {
            return@synchronized ERR_NOT_INITIALIZED
        }
        val written = LameNative.nativeFlushNogap(
            handle = handle,
            mp3Out = mp3Buffer,
            mp3OutOffset = 0,
            mp3OutCapacity = mp3Buffer.size
        )
        if (written < 0) {
            Log.e(TAG, "flushNogap failed: code=$written")
            return@synchronized written
        }
        writeBuffer(output, written)
    }

    /**
     * 结束编码并刷出剩余内部 PCM 与 MP3 尾帧。调用成功后该实例不可再继续编码。
     *
     * @return 写入的 MP3 字节数（>= 0），或负数错误码
     */
    fun flush(output: OutputStream): Int = synchronized(lock) {
        val handle = nativeHandle
        if (handle == 0L) {
            return@synchronized ERR_NOT_INITIALIZED
        }
        val written = LameNative.nativeFlush(
            handle = handle,
            mp3Out = mp3Buffer,
            mp3OutOffset = 0,
            mp3OutCapacity = mp3Buffer.size
        )
        if (written < 0) {
            Log.e(TAG, "flush failed: code=$written")
            return@synchronized written
        }
        writeBuffer(output, written)
    }

    /** 幂等释放 native LAME 上下文与内部输出缓冲。 */
    override fun close() {
        synchronized(lock) {
            val handle = nativeHandle
            if (handle == 0L) return
            nativeHandle = 0L
            mp3Buffer = EMPTY_BYTES
            LameNative.nativeClose(handle)
        }
    }

    private fun writeBuffer(output: OutputStream, written: Int): Int {
        if (written == 0) return 0
        return try {
            output.write(mp3Buffer, 0, written)
            written
        } catch (error: IOException) {
            Log.e(TAG, "write output failed: ${error.message}")
            ERR_IO
        }
    }

    companion object {
        private const val TAG = "LameMp3Encoder"
        private const val MAX_SAMPLES_PER_CALL = 2048
        // 满足 ceil(1.25 * 2048) + 7200 = 9760 >= FLUSH_MIN_BUFFER_SIZE (7200)，与 native scratch 一致
        private const val MP3_BUFFER_SIZE = 10240
        private val EMPTY_BYTES = ByteArray(0)

        /** 语音场景默认质量档位（LAME 0=最高/最慢 .. 9=最快，5 为标准均衡档）。 */
        const val DEFAULT_QUALITY = 5

        const val ERR_BUFFER_TOO_SMALL = LameNative.ERR_BUFFER_TOO_SMALL
        const val ERR_MALLOC = LameNative.ERR_MALLOC
        const val ERR_NOT_INITIALIZED = LameNative.ERR_NOT_INITIALIZED
        const val ERR_INTERNAL = LameNative.ERR_INTERNAL
        const val ERR_INVALID_ARG = LameNative.ERR_INVALID_ARG
        const val ERR_JNI = LameNative.ERR_JNI
        const val ERR_ALREADY_FLUSHED = LameNative.ERR_ALREADY_FLUSHED
        const val ERR_IO = -13

        /** 返回底层 LAME 版本号；native 库未加载时返回 null。 */
        @JvmStatic
        fun libraryVersion(): String? {
            if (!LameNative.isLoaded()) return null
            return LameNative.nativeGetVersion()
        }

        /**
         * 创建一个独立的 CBR MP3 编码器实例；native 库未加载或参数不合法时返回 null。
         */
        @JvmStatic
        @JvmOverloads
        fun create(
            sampleRate: Int,
            channelNum: Int,
            bitRateKbps: Int,
            quality: Int = DEFAULT_QUALITY
        ): LameMp3Encoder? {
            if (!LameNative.isLoaded()) {
                Log.e(TAG, "create failed: liblame_mp3 not loaded")
                return null
            }
            val handle = LameNative.nativeCreate(sampleRate, channelNum, bitRateKbps, quality)
            if (handle == 0L) {
                Log.e(TAG, "create failed: sampleRate=$sampleRate, ch=$channelNum, bitrate=$bitRateKbps, q=$quality")
                return null
            }
            return LameMp3Encoder(handle, channelNum)
        }
    }
}
