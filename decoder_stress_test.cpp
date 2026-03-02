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

#define LOG_TAG "DecoderStressTest"
#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define ALOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

// 全局标志,用于控制测试
static volatile bool g_running = true;
static volatile int g_testCount = 0;
static volatile int g_errorCount = 0;
static volatile int g_timeoutCount = 0;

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

// 创建输入缓冲区(模拟 H.264 帧)
static void create_test_h264_frame(uint8_t *data, size_t size, int frameNum) {
    memset(data, 0, size);

    // 简单的 H.264 NALU 头
    // Start code: 0x00 0x00 0x00 0x01
    if (size >= 4) {
        data[0] = 0x00;
        data[1] = 0x00;
        data[2] = 0x00;
        data[3] = 0x01;
    }

    // P-frame NALU type
    if (size >= 5) {
        data[4] = 0x21; // P-frame
    }

    // 填充一些模拟数据
    for (size_t i = 5; i < size; i++) {
        data[i] = (uint8_t)(i % 256);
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

    // 3. 启动解码器
    ALOGI("[3] Starting decoder");
    err = AMediaCodec_start(codec);
    if (err != AMEDIA_OK) {
        ALOGE("Failed to start codec: %d", err);
        AMediaCodec_delete(codec);
        return false;
    }

    ALOGI("Codec started successfully");

    // 4. 模拟解码几帧
    ALOGI("[4] Simulating decoding");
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

            create_test_h264_frame(buffer, bufferSize, i);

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

    // 5. 停止解码器
    ALOGI("[5] Stopping decoder");
    err = AMediaCodec_stop(codec);
    if (err != AMEDIA_OK) {
        ALOGE("Failed to stop codec: %d", err);
    }

    ALOGI("Codec stopped");

    // 6. 释放解码器
    ALOGI("[6] Releasing decoder");
    err = AMediaCodec_delete(codec);
    if (err != AMEDIA_OK) {
        ALOGE("Failed to delete codec: %d", err);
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
    printf("  -v <level>       Verbosity level (0-2, default: 1)\n");
    printf("\nExamples:\n");
    printf("  # Basic test\n");
    printf("  %s -c video/avc -i 50\n", prog);
    printf("\n  # Multi-thread stress test\n");
    printf("  %s -c video/avc -i 200 -t 3 -d 5\n", prog);
    printf("\n  # Quick test with fast switching\n");
    printf("  %s -c video/avc -i 1000 -d 2\n", prog);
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
    while ((opt = getopt(argc, argv, "c:w:h:i:t:d:v:")) != -1) {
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

    // 创建测试线程
    pthread_t *threads = new pthread_t[numThreads];
    ThreadParams *threadParams = new ThreadParams[numThreads];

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

    delete[] threads;
    delete[] threadParams;
}
