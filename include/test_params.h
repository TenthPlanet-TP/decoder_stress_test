/*
 * Test Parameters Definition
 * 测试参数结构定义
 */

#ifndef DECODER_STRESS_TEST_TEST_PARAMS_H_
#define DECODER_STRESS_TEST_TEST_PARAMS_H_

#include <atomic>

namespace decoder_stress_test {

// ============================================================================
// 解码器测试参数
// ============================================================================
struct TestParams {
    const char* mimeType = "video/avc";
    int width = 1920;
    int height = 1080;
    int fps = 30;
    int testIterations = 100;
    int releaseDelayMs = 10;
    const char* inputFile = nullptr;  // Annex B 裸流文件路径
};

// ============================================================================
// 线程参数
// ============================================================================
struct ThreadParams {
    int threadId = 0;
    TestParams params;
    int successCount = 0;
    int failCount = 0;
    int timeoutCount = 0;
};

// ============================================================================
// 错误统计
// ============================================================================
struct ErrorStats {
    std::atomic<int> decodeErrors{0};
    std::atomic<int> timeoutErrors{0};
    std::atomic<int> codecErrors{0};
    std::atomic<int> deadlockSuspected{0};
};

}  // namespace decoder_stress_test

#endif  // DECODER_STRESS_TEST_TEST_PARAMS_H_
