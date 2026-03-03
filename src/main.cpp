/*
 * MediaCodec Decoder Stress Test (NDK Version)
 * 用于复现 OMX IL 解码器卡死问题
 *
 * 编译命令：
 * cd jni && ndk-build -j20
 *
 * 运行命令：
 * adb push ../libs/arm64-v8a/decoder_stress_test /data/local/tmp/
 * adb shell /data/local/tmp/decoder_stress_test -c video/avc -w 720 -h 1280 -i 1000 -t 2 -d 5
 */

#include "decoder_context.h"
#include "test_params.h"
#include <android/log.h>
#include <signal.h>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#define LOG_TAG "DecoderStressTest"
#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define ALOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

using namespace decoder_stress_test;

// 信号处理
void signalHandler(int sig) {
    ALOGI("Received signal %d, stopping test...", sig);
    g_running = false;
}

// 打印使用说明
void printUsage(const char* prog) {
    std::printf("Usage: %s [OPTIONS]\n", prog);
    std::printf("\nOptions:\n");
    std::printf("  -c <codec>      Codec mime type (default: video/avc)\n");
    std::printf("  -w <width>      Video width (default: 1920)\n");
    std::printf("  -h <height>     Video height (default: 1080)\n");
    std::printf("  -i <iterations> Test iterations (default: 100)\n");
    std::printf("  -t <threads>    Number of threads (default: 1)\n");
    std::printf("  -d <delay>      Delay between cycles in ms (default: 10)\n");
    std::printf("  -v <level>      Verbosity level (0-2, default: 1)\n");
    std::printf("  -f <file>       Input H264/H265 Annex-B raw stream file\n");
    std::printf("\nExamples:\n");
    std::printf("  # Use real H.264 stream file\n");
    std::printf("  %s -f /sdcard/test.h264 -c video/avc -i 50\n", prog);
    std::printf("\n  # Use real H.265 stream file with multi-thread\n");
    std::printf("  %s -f /sdcard/test.h265 -c video/hevc -t 2 -i 100\n", prog);
    std::printf("\n  # Synthetic data test (no file)\n");
    std::printf("  %s -c video/avc -i 100\n", prog);
    std::printf("\n  # Multi-thread stress test\n");
    std::printf("  %s -c video/avc -i 200 -t 3 -d 5\n", prog);
    std::printf("\n");
}

int main(int argc, char* argv[]) {
    TestParams params;
    int numThreads = 1;
    int verbosity = 1;

    // 解析命令行参数
    int opt;
    while ((opt = getopt(argc, argv, "c:w:h:i:t:d:v:f:")) != -1) {
        switch (opt) {
            case 'c':
                params.mimeType = optarg;
                break;
            case 'w':
                params.width = std::atoi(optarg);
                break;
            case 'h':
                params.height = std::atoi(optarg);
                break;
            case 'i':
                params.testIterations = std::atoi(optarg);
                break;
            case 't':
                numThreads = std::atoi(optarg);
                break;
            case 'd':
                params.releaseDelayMs = std::atoi(optarg);
                break;
            case 'v':
                verbosity = std::atoi(optarg);
                break;
            case 'f':
                params.inputFile = optarg;
                break;
            default:
                printUsage(argv[0]);
                return 1;
        }
    }

    // 注册信号处理
    signal(SIGINT, signalHandler);
    signal(SIGTERM, signalHandler);

    (void)verbosity;  // 暂未使用

    ALOGI("========== Decoder Stress Test Started ==========");
    ALOGI("Codec: %s", params.mimeType);
    ALOGI("Resolution: %dx%d", params.width, params.height);
    ALOGI("Iterations: %d", params.testIterations);
    ALOGI("Threads: %d", numThreads);
    ALOGI("Delay: %d ms", params.releaseDelayMs);
    if (params.inputFile != nullptr) {
        ALOGI("Input File: %s", params.inputFile);
    }
    ALOGI("==========================================\n");

    // 创建测试线程
    std::vector<pthread_t> threads(static_cast<size_t>(numThreads));
    std::vector<ThreadParams> threadParams(static_cast<size_t>(numThreads));

    for (int i = 0; i < numThreads; i++) {
        threadParams[i].threadId = i;
        threadParams[i].params = params;
        threadParams[i].successCount = 0;
        threadParams[i].failCount = 0;
        threadParams[i].timeoutCount = 0;

        int ret = pthread_create(&threads[static_cast<size_t>(i)], nullptr,
                                 stressTestThread, &threadParams[i]);
        if (ret != 0) {
            ALOGE("Failed to create thread %d: %d", i, ret);
            numThreads = i;
            break;
        }
    }

    int64_t testStartTime = getTimeMs();

    // 等待所有线程完成
    for (int i = 0; i < numThreads; i++) {
        pthread_join(threads[static_cast<size_t>(i)], nullptr);
    }

    int64_t testEndTime = getTimeMs();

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
    float avgTimeMs = totalSuccess > 0 ? static_cast<float>(totalElapsedMs) / totalSuccess : 0;

    ALOGI("\n========== Test Results ==========");
    ALOGI("Total cycles: %d", totalSuccess + totalFail);
    ALOGI("Success: %d", totalSuccess);
    ALOGI("Failed: %d", totalFail);
    ALOGI("Timeouts: %d", totalTimeout);
    ALOGI("Success rate: %.2f%%",
          totalSuccess + totalFail > 0 ?
          static_cast<float>(totalSuccess) / (totalSuccess + totalFail) * 100.0f : 0.0f);
    ALOGI("Average time per cycle: %.2f ms", avgTimeMs);
    ALOGI("Total test time: %ld ms", static_cast<long>(totalElapsedMs));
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
}
