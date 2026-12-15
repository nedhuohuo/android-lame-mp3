# android-lame-mp3

基于官方 **LAME 3.100** 构建的轻量级 Android 多实例流式 PCM → MP3 编码库，提供零第三方依赖的 Kotlin / Java API、预编译 16KB 页对齐 `.so` 以及完整可复现的 C/CMake/NDK 构建脚本。

## 核心特性

- **真正的多实例与线程安全**
  - 每个编码器持有独立的 native 句柄（`LameMp3Context*`），杜绝常见封装中全局 `static lame_global_flags*` 导致的并发崩溃。
  - 修复了上游 LAME 3.100 `iteration_init()` 中共享查找表（`pow43` / `adj43` / `ipow20` / `pow20`）的并发写竞态（使用 `pthread_once` 单次初始化），并关闭非线程安全的 `USE_FAST_LOG`。
  - 经 `llvm-nm` 全量符号审计，`.so` 内无任何未受保护的全局可变状态。
- **低延迟流式编码与无间隙快照（`flushNogap`）**
  - 初始化耗时 < 1 ms，单帧编码零热路径 `malloc`、零大栈帧（< 256B JNI 封装栈占用）。
  - 输出纯 CBR MP3 帧流（关闭 Xing VBR 头与自动 ID3 标签），支持通过 `flushNogap()` 在录音中途无损刷出当前完整 MP3 帧，随后继续无缝编码。
- **现代 Android 兼容性**
  - 使用 Android NDK r27 编译，支持 `minSdk 21`（Android 5.0+）。
  - `arm64-v8a` 全 `LOAD` 段严格满足 **16KB（`0x4000`）页对齐**（适配 Android 15+ 及 Google Play 16KB 页大小要求）。
  - 严格符号隐藏（`-fvisibility=hidden` + `-Wl,--exclude-libs,ALL`），仅导出 7 个 `LameNative` JNI 符号，不与宿主中其他音视频 SDK 发生符号冲突。
  - 体积精简：`arm64-v8a` 约 **185 KB**，`armeabi-v7a` 约 **143 KB**。
- **开箱即用的 R8 / ProGuard 保护**
  - 内置 `consumer-rules.pro`，宿主 App 开启 R8 混淆时自动保留 JNI 类与 native 方法签名。

## 目录结构

```text
android-lame-mp3/
├── lame-mp3/                          # 独立 Android Library 模块（可直接作为子模块或通过 JitPack 接入）
│   ├── build.gradle
│   ├── consumer-rules.pro
│   └── src/main/
│       ├── jniLibs/
│       │   ├── arm64-v8a/liblame_mp3.so
│       │   └── armeabi-v7a/liblame_mp3.so
│       └── java/io/github/nedhuohuo/lame/
│           ├── LameNative.kt          # internal 底层 JNI 声明
│           └── LameMp3Encoder.kt      # 对外公开的线程安全编码器封装
└── native/                            # 完整原生源码、CMake 与主机端测试
    ├── CMakeLists.txt
    ├── build_android.sh               # 一键编译 arm64-v8a & armeabi-v7a .so
    ├── config/config.h
    ├── jni/
    │   ├── lame_mp3_core.h
    │   ├── lame_mp3_core.c
    │   └── lame_mp3_jni.c
    ├── test/lame_host_test.c          # 主机端单元/边界/冷启动多线程并发测试
    └── third_party/lame-3.100/        # 官方 LAME 3.100 编码器源码与 COPYING
```

## 快速接入

### 方式一：通过 JitPack 引入

在项目根目录 `settings.gradle` 中添加 JitPack 仓库：

```gradle
dependencyResolutionManagement {
    repositories {
        maven { url 'https://jitpack.io' }
    }
}
```

在模块 `build.gradle` 中添加依赖（替换为实际 Tag 或 Commit Hash）：

```gradle
dependencies {
    implementation 'com.github.nedhuohuo:android-lame-mp3:1.0.0'
}
```

### 方式二：作为本地源码模块或直接集成 `.so`

- 将本仓库的 `lame-mp3` 目录引入你的 Gradle `settings.gradle`；
- 或直接复用 `lame-mp3/src/main/jniLibs/` 与 `lame-mp3/src/main/java/io/github/nedhuohuo/lame/`（注意同步添加 `consumer-rules.pro` 中的混淆保留规则）。

## 使用示例

### Kotlin

```kotlin
import io.github.nedhuohuo.lame.LameMp3Encoder
import java.io.File
import java.io.FileOutputStream

// 创建 16kHz / 单声道 / 24kbps CBR 编码器（适用于语音场景）
val encoder = LameMp3Encoder.create(
    sampleRate = 16_000,
    channelNum = 1,
    bitRateKbps = 24,
    quality = LameMp3Encoder.DEFAULT_QUALITY // 默认 5（0=最高质量/最慢 .. 9=最快）
) ?: error("LameMp3Encoder 初始化失败")

FileOutputStream(File(outputDir, "record.mp3")).use { output ->
    encoder.use { enc ->
        // 1. 持续写入小端 16-bit PCM 数据
        val written = enc.encodePcm16(pcmBytes, output)
        if (written < 0) {
            // 负数表示错误码，见 LameMp3Encoder.ERR_*
        }

        // 2. 可选：流式录音中途需要截取可独立播放的累计快照时，刷新位池补齐当前最后一帧
        val snapshotTail = enc.flushNogap(output)
        if (snapshotTail >= 0) {
            output.flush()
            // 此时可将已写入的 record.mp3 前缀安全复制为独立快照，随后继续调用 encodePcm16
        }

        // 3. 录音结束：刷出内部剩余 PCM 与 MP3 尾帧（调用后该实例不可再继续编码）
        val finalTail = enc.flush(output)
        if (finalTail >= 0) {
            output.flush()
        }
    }
}
```

### Java

```java
LameMp3Encoder encoder = LameMp3Encoder.create(16000, 1, 24);
if (encoder != null) {
    try (LameMp3Encoder enc = encoder;
         FileOutputStream output = new FileOutputStream(targetFile)) {
        int written = enc.encodePcm16(pcmBytes, output);
        if (written >= 0) {
            enc.flush(output);
            output.flush();
        }
    }
}
```

## 支持的编码参数

编码器会严格校验采样率与码率组合，拒绝 LAME 静默重采样或码率截断：

| MPEG 版本 | 支持采样率（Hz） | 支持 CBR 码率（kbps） |
| :--- | :--- | :--- |
| MPEG-1 | `32000`, `44100`, `48000` | `32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320` |
| MPEG-2 | `16000`, `22050`, `24000` | `8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160` |
| MPEG-2.5 | `8000`, `11025`, `12000` | `8, 16, 24, 32, 40, 48, 56, 64` |

- **声道数**：`1`（单声道 `MONO`）或 `2`（交错立体声 `JOINT_STEREO`）
- **输入格式**：小端有符号 16-bit PCM（`PCM_16BIT`），输入字节数必须为 `2 * channelNum` 的整数倍
- **质量档位**：`0..9`（默认 `5`）

## 错误码说明

`encodePcm16` / `flushNogap` / `flush` 返回 `>= 0` 表示本次写入 `OutputStream` 的 MP3 字节数；返回负数表示失败：

| 常量 | 值 | 含义 |
| :--- | :--- | :--- |
| `ERR_BUFFER_TOO_SMALL` | `-1` | 输出缓冲不足 |
| `ERR_MALLOC` | `-2` | Native 内存分配失败 |
| `ERR_NOT_INITIALIZED` | `-3` | 编码器未初始化或已关闭 |
| `ERR_INTERNAL` | `-4` | LAME 内部编码错误或上下文已损坏 |
| `ERR_INVALID_ARG` | `-10` | 参数非法（越界、负数或 PCM 字节长度未按采样对齐） |
| `ERR_JNI` | `-11` | JNI 数组拷贝异常 |
| `ERR_ALREADY_FLUSHED` | `-12` | 实例已调用过 `flush()`，不可再继续编码或刷新 |
| `ERR_IO` | `-13` | 写入 `OutputStream` 抛出 `IOException` |

## 并发与生命周期注意事项

- 多实例之间完全隔离，可在不同线程并行创建、编码、刷新与释放。
- 单个 `LameMp3Encoder` 实例内部通过对象锁串行化 `encodePcm16`、`flushNogap`、`flush` 与 `close`，防止跨线程 use-after-free / double-free。
- 写入 `OutputStream` 期间会保持持有内部锁以保护复用缓冲与帧顺序，因此**不要在主线程调用 `close()`**，也不要传入与 `close()` 存在反向锁依赖的阻塞流。

## 自行重新编译 `.so` 与运行主机端测试

### 1. 重编 Android `.so`

环境要求：Android NDK r27+、CMake 3.18.1+、Ninja。

```bash
export ANDROID_NDK_HOME=/path/to/android-ndk-r27
chmod +x native/build_android.sh
./native/build_android.sh
```

脚本会自动编译 `arm64-v8a` 与 `armeabi-v7a`，执行 `llvm-strip`，并输出 ELF `LOAD` 页对齐、`NEEDED` 依赖与导出符号供核查。

### 2. 运行主机端 C 单元/并发测试（macOS / Linux）

```bash
cmake -S native -B native/build/host-test -DBUILD_HOST_TEST=ON -DCMAKE_BUILD_TYPE=Release
cmake --build native/build/host-test --target lame_host_test
./native/build/host-test/lame_host_test
```

开启 UBSan 校验：

```bash
cmake -S native -B native/build/host-ubsan \
  -DBUILD_HOST_TEST=ON \
  -DCMAKE_C_FLAGS="-fsanitize=undefined -fno-sanitize=shift-base -fno-sanitize-recover=all -fno-omit-frame-pointer -g" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=undefined"
cmake --build native/build/host-ubsan --target lame_host_test
./native/build/host-ubsan/lame_host_test
```

## 上游源码与开源协议（LGPL-2.0）

- **上游源码**：官方 LAME `3.100`（`lame-3.100.tar.gz`，SHA-256：`ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e`）。
- **源码改动说明**：
  - 仅保留编码器相关源码（排除 `mpglib_interface.c` 解码器及 x86 汇编实现）；
  - `native/third_party/lame-3.100/libmp3lame/quantize_pvt.c` 中对全局查找表初始化添加了 `pthread_once` 保护（文件头部已注明修改内容与日期）。
- **协议说明**：本仓库遵循 **GNU LGPL v2.0**（见根目录 [LICENSE](LICENSE)）。`CMakeLists.txt` 将 `lame_static` 与 JNI 封装静态合并为单个动态库 `liblame_mp3.so`（宿主 App 在运行时通过 `System.loadLibrary("lame_mp3")` 动态加载）。对外分发包含 `liblame_mp3.so` 的应用时，请按 LGPL-2.0 要求附带版权/协议声明并提供 `liblame_mp3.so` 对应的 `native/` 源码与构建脚本（或自行拆分为独立 `libmp3lame.so` 动态链接）。
