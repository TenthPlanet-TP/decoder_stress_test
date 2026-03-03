/*
 * MediaCodec Decoder Stress Test (NDK Version)
 * 用于复现 Rockchip OMX IL 解码器卡死问题
 *
 * 编译命令:
 * cd jni && ndk-build -j20
 *
 * 运行命令:
 * adb push ../libs/arm64-v8a/decoder_stress_test /data/local/tmp/
 * adb shell /data/local/tmp/decoder_stress_test
 */

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaError.h>
#include <android/log.h>
#include <sys/time.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <signal.h>
#include <vector>
#include <future>
#include <functional>

#define LOG_TAG "DecoderStressTest"
#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define ALOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

// 全局标志,用于控制测试
static volatile bool g_running = true;
static volatile int g_testCount = 0;
static volatile int g_errorCount = 0;
static volatile int g_timeoutCount = 0;

// API 超时配置 (毫秒)
static int g_apiTimeoutMs = 10000;  // 默认 10 秒超时

// 超时保护结果
typedef struct {
    bool timedOut;          // 是否超时
    media_status_t status;  // API 返回状态
} TimeoutResult;

// 带超时保护的 API 调用包装
template<typename Func>
static TimeoutResult call_with_timeout(Func func, int timeoutMs) {
    TimeoutResult result;
    result.timedOut = false;
    result.status = AMEDIA_OK;

    std::future<media_status_t> future = std::async(std::launch::async, func);

    std::future_status status = future.wait_for(std::chrono::milliseconds(timeoutMs));

    if (status == std::future_status::timeout) {
        result.timedOut = true;
        ALOGE("API call timed out after %d ms", timeoutMs);
    } else {
        result.status = future.get();
    }

    return result;
}

// 带超时保护的 AMediaCodec_start
static TimeoutResult codec_start_with_timeout(AMediaCodec *codec, int timeoutMs) {
    return call_with_timeout([codec]() {
        return AMediaCodec_start(codec);
    }, timeoutMs);
}

// 带超时保护的 AMediaCodec_stop
static TimeoutResult codec_stop_with_timeout(AMediaCodec *codec, int timeoutMs) {
    return call_with_timeout([codec]() {
        return AMediaCodec_stop(codec);
    }, timeoutMs);
}

// 带超时保护的 AMediaCodec_delete
static TimeoutResult codec_delete_with_timeout(AMediaCodec *codec, int timeoutMs) {
    return call_with_timeout([codec]() {
        return AMediaCodec_delete(codec);
    }, timeoutMs);
}

// 信号处理
void signal_handler(int sig) {
    ALOGI("Received signal %d, stopping test...", sig);
    g_running = false;
}

// 获取当前时间(毫秒)
static int64_t get_time_ms() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

// 解码器测试参数
typedef struct {
    const char *codecName;
    const char *mimeType;
    int width;
    int height;
    int width_cif;
    int height_cif;
    int fps;
    int testIterations;
    int releaseDelayMs;
} TestParams;

// 线程参数
typedef struct {
    int threadId;
    TestParams params;
    int successCount;
    int failCount;
    int timeoutCount;
} ThreadParams;

// H.264 NALU 类型定义
#define NALU_TYPE_SLICE    0x01  // Non-IDR slice
#define NALU_TYPE_IDR      0x05  // IDR slice
#define NALU_TYPE_SEI      0x06  // Supplemental Enhancement Information
#define NALU_TYPE_SPS      0x07  // Sequence Parameter Set
#define NALU_TYPE_PPS      0x08  // Picture Parameter Set

// H.265 (HEVC) NALU 类型定义
#define HEVC_NALU_TYPE_VPS    32  // Video Parameter Set
#define HEVC_NALU_TYPE_SPS    33  // Sequence Parameter Set
#define HEVC_NALU_TYPE_PPS    34  // Picture Parameter Set
#define HEVC_NALU_TYPE_IDR    19  // IDR_W_RADL
#define HEVC_NALU_TYPE_P      1   // TRAIL_R (trailing picture)

// 帧类型定义
typedef enum {
    FRAME_TYPE_VPS = 0,  // H.265 VPS
    FRAME_TYPE_SPS,
    FRAME_TYPE_PPS,
    FRAME_TYPE_IDR,
    FRAME_TYPE_P
} FrameType;

// 创建输入缓冲区(模拟 H.264 帧)
static void create_test_h264_frame(uint8_t *data, size_t size, int frameNum, FrameType frameType) {
    memset(data, 0, size);

    if (size < 5) {
        return;
    }

    // Start code: 0x00 0x00 0x00 0x01
    data[0] = 0x00;
    data[1] = 0x00;
    data[2] = 0x00;
    data[3] = 0x01;

    size_t headerSize = 4;

    switch (frameType) {
        case FRAME_TYPE_SPS: {
            // SPS NALU (type 0x07)
            // 生成一个简化的 SPS，基于指定的分辨率
            // profile_idc=66 (Baseline), level_idc=30
            data[4] = (NALU_TYPE_SPS << 1) | 0x00;  // forbidden_zero_bit=0, nal_ref_idc=0, nal_unit_type=7
            headerSize = 5;

            // 简化的 SPS 数据 (实际解码器可能需要更精确的数据)
            // profile_idc (Baseline = 66)
            if (size > 5) data[5] = 0x42;  // Baseline profile
            // constraint_set flags
            if (size > 6) data[6] = 0x80;
            // level_idc (3.0 = 30)
            if (size > 7) data[7] = 0x1E;

            // 填充剩余数据
            for (size_t i = 8; i < size; i++) {
                data[i] = (uint8_t)(i % 256);
            }
            break;
        }

        case FRAME_TYPE_PPS: {
            // PPS NALU (type 0x08)
            data[4] = (NALU_TYPE_PPS << 1) | 0x00;  // forbidden_zero_bit=0, nal_ref_idc=0, nal_unit_type=8
            headerSize = 5;

            // 填充剩余数据
            for (size_t i = 5; i < size; i++) {
                data[i] = (uint8_t)(i % 256);
            }
            break;
        }

        case FRAME_TYPE_IDR: {
            // IDR Frame (I-frame, type 0x05)
            // nal_ref_idc=3 (重要的参考帧)
            data[4] = (NALU_TYPE_IDR << 1) | 0x03;  // forbidden_zero_bit=0, nal_ref_idc=3, nal_unit_type=5
            headerSize = 5;

            // 简化的 slice header
            // first_mb_in_slice=0, slice_type=7 (I slice)
            if (size > 5) {
                data[5] = 0x88;  // first_mb_in_slice=0, slice_type=I
                data[6] = 0x80;  // pps_id=0
            }

            // 填充模拟的宏块数据
            for (size_t i = 7; i < size; i++) {
                data[i] = (uint8_t)((i + frameNum) % 256);
            }
            break;
        }

        case FRAME_TYPE_P: {
            // P Frame (type 0x01)
            data[4] = (NALU_TYPE_SLICE << 1) | 0x02;  // forbidden_zero_bit=0, nal_ref_idc=1, nal_unit_type=1
            headerSize = 5;

            // 简化的 slice header
            if (size > 5) {
                data[5] = 0x88;  // first_mb_in_slice=0, slice_type=P
                data[6] = 0x80;  // pps_id=0
            }

            // 填充模拟的宏块数据
            for (size_t i = 7; i < size; i++) {
                data[i] = (uint8_t)((i + frameNum) % 256);
            }
            break;
        }

        case FRAME_TYPE_VPS:
        default: {
            // H.264 没有 VPS，对于未知类型，生成 P 帧数据
            data[4] = (NALU_TYPE_SLICE << 1) | 0x02;
            headerSize = 5;
            for (size_t i = 5; i < size; i++) {
                data[i] = (uint8_t)(i % 256);
            }
            break;
        }
    }
}

// 保留旧函数签名以兼容
static void create_test_h264_frame(uint8_t *data, size_t size, int frameNum) {
    // 默认生成 P 帧
    FrameType frameType = (frameNum == 0) ? FRAME_TYPE_IDR : FRAME_TYPE_P;
    create_test_h264_frame(data, size, frameNum, frameType);
}

// 创建 H.265 (HEVC) 测试帧
static void create_test_hevc_frame(uint8_t *data, size_t size, int frameNum, FrameType frameType) {
    memset(data, 0, size);

    if (size < 6) {
        return;
    }

    // Start code: 0x00 0x00 0x00 0x01
    data[0] = 0x00;
    data[1] = 0x00;
    data[2] = 0x00;
    data[3] = 0x01;

    // H.265 NALU Header: 2 字节
    // Byte 1: forbidden_zero_bit(1) + nal_unit_type(6) + nuh_layer_id_hi(1)
    // Byte 2: nuh_layer_id_lo(5) + nuh_temporal_id_plus1(3)

    switch (frameType) {
        case FRAME_TYPE_VPS: {
            // VPS NALU (type 32)
            // forbidden_zero_bit=0, nal_unit_type=32, nuh_layer_id=0, nuh_temporal_id_plus1=1
            data[4] = (HEVC_NALU_TYPE_VPS << 1);  // type=32, layer_id hi bit=0
            data[5] = 0x01;  // layer_id lo=0, temporal_id_plus1=1

            // 填充 VPS 数据
            if (size > 6) data[6] = 0x0C;  // vps_video_parameter_set_id=0, vps_max_layers=1
            if (size > 7) data[7] = 0x01;  // vps_max_sub_layers=1
            for (size_t i = 8; i < size; i++) {
                data[i] = (uint8_t)(i % 256);
            }
            break;
        }

        case FRAME_TYPE_SPS: {
            // SPS NALU (type 33)
            data[4] = (HEVC_NALU_TYPE_SPS << 1);
            data[5] = 0x01;

            // 填充 SPS 数据
            if (size > 6) data[6] = 0x01;  // sps_video_parameter_set_id=0
            if (size > 7) data[7] = 0x01;  // sps_max_sub_layers=1
            for (size_t i = 8; i < size; i++) {
                data[i] = (uint8_t)(i % 256);
            }
            break;
        }

        case FRAME_TYPE_PPS: {
            // PPS NALU (type 34)
            data[4] = (HEVC_NALU_TYPE_PPS << 1);
            data[5] = 0x01;

            // 填充 PPS 数据
            for (size_t i = 6; i < size; i++) {
                data[i] = (uint8_t)(i % 256);
            }
            break;
        }

        case FRAME_TYPE_IDR: {
            // IDR Frame (type 19)
            data[4] = (HEVC_NALU_TYPE_IDR << 1) | 0x01;  // type=19, layer_id hi=0
            data[5] = 0x01;  // layer_id lo=0, temporal_id_plus1=1

            // 填充 slice 数据
            if (size > 6) {
                data[6] = 0x80;  // slice_segment_address
            }
            for (size_t i = 7; i < size; i++) {
                data[i] = (uint8_t)((i + frameNum) % 256);
            }
            break;
        }

        case FRAME_TYPE_P: {
            // P Frame (type 1 - TRAIL_R)
            data[4] = (HEVC_NALU_TYPE_P << 1) | 0x01;  // type=1, layer_id hi=0
            data[5] = 0x01;  // layer_id lo=0, temporal_id_plus1=1

            // 填充 slice 数据
            if (size > 6) {
                data[6] = 0x80;
            }
            for (size_t i = 7; i < size; i++) {
                data[i] = (uint8_t)((i + frameNum) % 256);
            }
            break;
        }
    }
}

// 统一的帧创建入口，根据 mimeType 选择 H.264 或 H.265 格式
static void create_test_frame(const char *mimeType, uint8_t *data, size_t size,
                              int frameNum, FrameType frameType) {
    if (mimeType != NULL && strcmp(mimeType, "video/hevc") == 0) {
        create_test_hevc_frame(data, size, frameNum, frameType);
    } else {
        create_test_h264_frame(data, size, frameNum, frameType);
    }
}

// 单次解码器测试
static bool test_decoder_cycle(TestParams *params, int cycleNum, int *elapsedMs) {
    int64_t startTime = get_time_ms();
    AMediaCodec *codec = NULL;
    AMediaFormat *format = NULL;
    media_status_t err;

    ALOGI("========== Cycle %d ==========", cycleNum);
    ALOGI("Codec: %s, Size: %dx%d, Iteration: %d/%d",
          params->codecName, params->width, params->height,
          cycleNum, params->testIterations);

    // 1. 创建解码器
    ALOGI("[1] Creating decoder: %s", params->mimeType);
    codec = AMediaCodec_createDecoderByType(params->mimeType);

    if (codec == NULL) {
        ALOGE("Failed to create codec for %s", params->mimeType);
        return false;
    }

    ALOGI("Codec created successfully");

    // 2. 配置解码器
    ALOGI("[2] Configuring decoder");
    format = AMediaFormat_new();
    if (format == NULL) {
        ALOGE("Failed to create format");
        AMediaCodec_delete(codec);
        return false;
    }

    AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, params->mimeType);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_WIDTH, params->width);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_HEIGHT, params->height);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_STRIDE, params->width);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_SLICE_HEIGHT, params->height);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_COLOR_FORMAT, 0x15); // OMX_COLOR_FormatYUV420Planar
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_MAX_WIDTH, params->width);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_MAX_HEIGHT, params->height);

    err = AMediaCodec_configure(codec, format, NULL, NULL, 0);
    AMediaFormat_delete(format);
    format = NULL;

    if (err != AMEDIA_OK) {
        ALOGE("Failed to configure codec: %d", err);
        AMediaCodec_delete(codec);
        return false;
    }

    ALOGI("Codec configured successfully");

    // 3. 启动解码器 (带超时保护)
    ALOGI("[3] Starting decoder (timeout: %d ms)", g_apiTimeoutMs);
    TimeoutResult startResult = codec_start_with_timeout(codec, g_apiTimeoutMs);
    if (startResult.timedOut) {
        ALOGE("!!! START TIMEOUT: AMediaCodec_start timed out after %d ms !!!", g_apiTimeoutMs);
        // 超时时不应该继续操作，直接返回失败
        // 注意：此时 codec 可能处于不确定状态，无法安全释放
        return false;
    }
    if (startResult.status != AMEDIA_OK) {
        ALOGE("Failed to start codec: %d", startResult.status);
        AMediaCodec_delete(codec);
        return false;
    }

    ALOGI("Codec started successfully");

    // 4. 先发送配置数据 (VPS/SPS/PPS)
    ALOGI("[4] Sending configuration data");

    // 发送 VPS (仅 H.265)
    if (params->mimeType != NULL && strcmp(params->mimeType, "video/hevc") == 0) {
        ssize_t vpsIndex = AMediaCodec_dequeueInputBuffer(codec, 5000000);
        if (vpsIndex >= 0) {
            size_t bufferSize = 0;
            uint8_t *buffer = AMediaCodec_getInputBuffer(codec, (size_t)vpsIndex, &bufferSize);
            if (buffer != NULL) {
                create_test_frame(params->mimeType, buffer, bufferSize, 0, FRAME_TYPE_VPS);
                AMediaCodec_queueInputBuffer(codec, (size_t)vpsIndex, 0, bufferSize, 0, 0);
                ALOGI("VPS data sent");
            }
        }
    }

    // 发送 SPS
    ssize_t spsIndex = AMediaCodec_dequeueInputBuffer(codec, 5000000);
    if (spsIndex >= 0) {
        size_t bufferSize = 0;
        uint8_t *buffer = AMediaCodec_getInputBuffer(codec, (size_t)spsIndex, &bufferSize);
        if (buffer != NULL) {
            create_test_frame(params->mimeType, buffer, bufferSize, 0, FRAME_TYPE_SPS);
            AMediaCodec_queueInputBuffer(codec, (size_t)spsIndex, 0, bufferSize, 0, 0);
            ALOGI("SPS data sent");
        }
    }

    // 发送 PPS
    ssize_t ppsIndex = AMediaCodec_dequeueInputBuffer(codec, 5000000);
    if (ppsIndex >= 0) {
        size_t bufferSize = 0;
        uint8_t *buffer = AMediaCodec_getInputBuffer(codec, (size_t)ppsIndex, &bufferSize);
        if (buffer != NULL) {
            create_test_frame(params->mimeType, buffer, bufferSize, 0, FRAME_TYPE_PPS);
            AMediaCodec_queueInputBuffer(codec, (size_t)ppsIndex, 0, bufferSize, 0, 0);
            ALOGI("PPS data sent");
        }
    }

    // 5. 模拟解码几帧
    ALOGI("[5] Simulating decoding");
    int frameCount = 0;
    int maxFrames = 10;

    for (int i = 0; i < maxFrames && g_running; i++) {
        // 提交输入缓冲区
        ssize_t index = AMediaCodec_dequeueInputBuffer(codec, 5000000); // 5秒超时
        if (index >= 0) {
            size_t bufferSize = 0;
            uint8_t *buffer = AMediaCodec_getInputBuffer(codec, (size_t)index, &bufferSize);
            if (buffer == NULL) {
                ALOGE("Failed to get input buffer at index %zd", index);
                break;
            }

            size_t offset = 0;
            size_t size = bufferSize;
            int64_t presentationTimeUs = i * 1000000 / params->fps;

            // 第一帧使用 IDR，其余使用 P 帧
            FrameType frameType = (i == 0) ? FRAME_TYPE_IDR : FRAME_TYPE_P;
            create_test_frame(params->mimeType, buffer, bufferSize, i, frameType);

            err = AMediaCodec_queueInputBuffer(codec, (size_t)index, offset, size, presentationTimeUs, 0);
            if (err != AMEDIA_OK) {
                ALOGE("Failed to queue input buffer: %d", err);
                break;
            }
            frameCount++;
        } else if (index == -EAGAIN) {
            ALOGW("No available input buffer");
        } else {
            ALOGE("Dequeue input buffer failed: %zd", index);
            break;
        }

        // 获取输出缓冲区
        AMediaCodecBufferInfo info;
        ssize_t outIndex = AMediaCodec_dequeueOutputBuffer(codec, &info, 5000000);
        if (outIndex >= 0) {
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                ALOGI("Received EOS");
                AMediaCodec_releaseOutputBuffer(codec, (size_t)outIndex, false);
                break;
            }
            // 释放输出缓冲区
            AMediaCodec_releaseOutputBuffer(codec, (size_t)outIndex, false);
        } else if (outIndex == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            ALOGI("Output format changed");
        } else if (outIndex != -EAGAIN && outIndex != -ETIMEDOUT) {
            ALOGE("Dequeue output buffer failed: %zd", outIndex);
        }
    }

    ALOGI("Decoded %d frames", frameCount);

    // 6. 停止解码器 (带超时保护)
    ALOGI("[6] Stopping decoder (timeout: %d ms)", g_apiTimeoutMs);
    TimeoutResult stopResult = codec_stop_with_timeout(codec, g_apiTimeoutMs);
    if (stopResult.timedOut) {
        ALOGE("!!! STOP TIMEOUT: AMediaCodec_stop timed out after %d ms !!!", g_apiTimeoutMs);
        // 超时时无法安全继续，直接返回失败
        // 注意：codec 可能处于不确定状态
        *elapsedMs = (int)(get_time_ms() - startTime);
        return false;
    }
    if (stopResult.status != AMEDIA_OK) {
        ALOGE("Failed to stop codec: %d", stopResult.status);
    }

    ALOGI("Codec stopped");

    // 7. 释放解码器 (带超时保护)
    ALOGI("[7] Releasing decoder (timeout: %d ms)", g_apiTimeoutMs);
    TimeoutResult deleteResult = codec_delete_with_timeout(codec, g_apiTimeoutMs);
    if (deleteResult.timedOut) {
        ALOGE("!!! DELETE TIMEOUT: AMediaCodec_delete timed out after %d ms !!!", g_apiTimeoutMs);
        // 超时时 codec 可能泄漏，但测试程序需要继续
        *elapsedMs = (int)(get_time_ms() - startTime);
        return false;
    }
    if (deleteResult.status != AMEDIA_OK) {
        ALOGE("Failed to delete codec: %d", deleteResult.status);
    } else {
        ALOGI("Codec released");
    }

    // 计算耗时
    int64_t endTime = get_time_ms();
    *elapsedMs = (int)(endTime - startTime);

    ALOGI("========== Cycle %d completed in %d ms ==========", cycleNum, *elapsedMs);

    return true;
}

// 压力测试函数
static void *stress_test_thread(void *arg) {
    ThreadParams *threadParams = (ThreadParams *)arg;
    TestParams *params = &threadParams->params;

    ALOGI("Thread %d started", threadParams->threadId);

    for (int i = 0; i < params->testIterations && g_running; i++) {
        int elapsedMs = 0;

        bool success = test_decoder_cycle(params, i, &elapsedMs);

        if (success) {
            threadParams->successCount++;
            ALOGI("Thread %d: Cycle %d SUCCESS (%d ms)", threadParams->threadId, i, elapsedMs);

            // 记录超时的周期
            if (elapsedMs > 5000) {
                threadParams->timeoutCount++;
                ALOGW("Thread %d: Cycle %d took too long (%d ms > 5000 ms)",
                      threadParams->threadId, i, elapsedMs);
            }
        } else {
            threadParams->failCount++;
            ALOGE("Thread %d: Cycle %d FAILED", threadParams->threadId, i);

            // 连续失败多次可能表示已经卡死
            if (threadParams->failCount > 3) {
                ALOGE("Thread %d: Multiple failures detected, possible deadlock!", threadParams->threadId);
                g_running = false;
                break;
            }
        }

        // 延迟后继续下一个测试
        if (params->releaseDelayMs > 0) {
            ALOGI("Thread %d: Delaying %d ms before next cycle",
                  threadParams->threadId, params->releaseDelayMs);
            usleep(params->releaseDelayMs * 1000);
        }
    }

    ALOGI("Thread %d finished: Success=%d, Fail=%d, Timeout=%d",
          threadParams->threadId, threadParams->successCount,
          threadParams->failCount, threadParams->timeoutCount);

    return NULL;
}

// 打印使用说明
static void print_usage(const char *prog) {
    printf("Usage: %s [OPTIONS]\n", prog);
    printf("\nOptions:\n");
    printf("  -c <codec>      Codec mime type (default: video/avc)\n");
    printf("  -w <width>      Video width (default: 1920)\n");
    printf("  -h <height>     Video height (default: 1080)\n");
    printf("  -i <iterations>  Test iterations (default: 100)\n");
    printf("  -t <threads>     Number of threads (default: 1)\n");
    printf("  -d <delay>       Delay between cycles in ms (default: 10)\n");
    printf("  -o <timeout>     API timeout in ms (default: 10000)\n");
    printf("  -v <level>       Verbosity level (0-2, default: 1)\n");
    printf("\nExamples:\n");
    printf("  # Basic test\n");
    printf("  %s -c video/avc -i 50\n", prog);
    printf("\n  # Multi-thread stress test\n");
    printf("  %s -c video/avc -i 200 -t 3 -d 5\n", prog);
    printf("\n  # Quick test with fast switching\n");
    printf("  %s -c video/avc -i 1000 -d 2\n", prog);
    printf("\n  # Test with custom API timeout (5 seconds)\n");
    printf("  %s -c video/avc -i 50 -o 5000\n", prog);
    printf("\n");
}

int main(int argc, char *argv[]) {
    TestParams params;
    memset(&params, 0, sizeof(params));

    // 默认参数
    params.codecName = "OMX.rk.video_decoder.avc";
    params.mimeType = "video/avc";
    params.width = 1920;
    params.height = 1080;
    params.width_cif = 352;
    params.height_cif = 288;
    params.fps = 30;
    params.testIterations = 100;
    params.releaseDelayMs = 10;

    int numThreads = 1;
    int verbosity = 1;

    // 解析命令行参数
    int opt;
    while ((opt = getopt(argc, argv, "c:w:h:i:t:d:o:v:")) != -1) {
        switch (opt) {
            case 'c':
                params.mimeType = optarg;
                if (strcmp(optarg, "video/hevc") == 0) {
                    params.codecName = "OMX.rk.video_decoder.hevc";
                } else {
                    params.codecName = "OMX.rk.video_decoder.avc";
                }
                break;
            case 'w':
                params.width = atoi(optarg);
                break;
            case 'h':
                params.height = atoi(optarg);
                break;
            case 'i':
                params.testIterations = atoi(optarg);
                break;
            case 't':
                numThreads = atoi(optarg);
                break;
            case 'd':
                params.releaseDelayMs = atoi(optarg);
                break;
            case 'o':
                g_apiTimeoutMs = atoi(optarg);
                break;
            case 'v':
                verbosity = atoi(optarg);
                break;
            default:
                print_usage(argv[0]);
                return 1;
        }
    }

    // 注册信号处理
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    // NDK 不需要 Binder 初始化

    ALOGI("========== Decoder Stress Test Started ==========");
    ALOGI("Codec: %s (%s)", params.codecName, params.mimeType);
    ALOGI("Resolution: %dx%d", params.width, params.height);
    ALOGI("Iterations: %d", params.testIterations);
    ALOGI("Threads: %d", numThreads);
    ALOGI("Delay: %d ms", params.releaseDelayMs);
    ALOGI("==========================================\n");

    // 创建测试线程 (使用 vector 自动管理内存)
    std::vector<pthread_t> threads(numThreads);
    std::vector<ThreadParams> threadParams(numThreads);

    for (int i = 0; i < numThreads; i++) {
        threadParams[i].threadId = i;
        threadParams[i].params = params;
        threadParams[i].successCount = 0;
        threadParams[i].failCount = 0;
        threadParams[i].timeoutCount = 0;

        int ret = pthread_create(&threads[i], NULL, stress_test_thread, &threadParams[i]);
        if (ret != 0) {
            ALOGE("Failed to create thread %d: %d", i, ret);
            numThreads = i;
            break;
        }
    }

    int64_t testStartTime = get_time_ms();

    // 等待所有线程完成
    for (int i = 0; i < numThreads; i++) {
        pthread_join(threads[i], NULL);
    }

    int64_t testEndTime = get_time_ms();

    // 统计结果
    int totalSuccess = 0;
    int totalFail = 0;
    int totalTimeout = 0;

    for (int i = 0; i < numThreads; i++) {
        totalSuccess += threadParams[i].successCount;
        totalFail += threadParams[i].failCount;
        totalTimeout += threadParams[i].timeoutCount;
    }

    int64_t totalElapsedMs = testEndTime - testStartTime;
    float avgTimeMs = totalSuccess > 0 ? (float)totalElapsedMs / totalSuccess : 0;

    ALOGI("\n========== Test Results ==========");
    ALOGI("Total cycles: %d", totalSuccess + totalFail);
    ALOGI("Success: %d", totalSuccess);
    ALOGI("Failed: %d", totalFail);
    ALOGI("Timeouts: %d", totalTimeout);
    ALOGI("Success rate: %.2f%%",
          totalSuccess + totalFail > 0 ?
          (float)totalSuccess / (totalSuccess + totalFail) * 100.0f : 0.0f);
    ALOGI("Average time per cycle: %.2f ms", avgTimeMs);
    ALOGI("Total test time: %ld ms", (long)totalElapsedMs);
    ALOGI("================================");

    // 判断结果
    if (totalFail > 0) {
        ALOGE("\n!!! TEST FAILED: Detected %d failures !!!", totalFail);
        ALOGE("This may indicate the deadlock bug in the decoder.");
        return 1;
    } else if (totalTimeout > totalSuccess / 10) {
        ALOGW("\n!!! WARNING: High timeout rate detected !!!");
        ALOGW("This may indicate performance issues or near-deadlock conditions.");
        return 2;
    } else {
        ALOGI("\n!!! TEST PASSED: All cycles completed successfully !!!");
        return 0;
    }
    // vector 自动释放内存，无需手动 delete
}
