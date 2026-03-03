/*
 * Decoder Context
 * 解码器上下文和线程同步管理
 */

#ifndef DECODER_STRESS_TEST_DECODER_CONTEXT_H_
#define DECODER_STRESS_TEST_DECODER_CONTEXT_H_

#include "test_params.h"
#include "annexb_parser.h"
#include "nalu_types.h"
#include <media/NdkMediaCodec.h>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <cstdint>

namespace decoder_stress_test {

// ============================================================================
// 解码器上下文
// ============================================================================
struct DecoderContext {
    AMediaCodec* codec = nullptr;
    TestParams* params = nullptr;
    AnnexBParser* fileParser = nullptr;
    bool useFileSource = false;

    std::atomic<bool> inputDone{false};
    std::atomic<bool> outputDone{false};
    std::atomic<int> framesSubmitted{0};
    std::atomic<int> framesReceived{0};
    std::atomic<bool> hasError{false};
    std::mutex mutex;
    std::condition_variable cv;
};

// ============================================================================
// 公开函数
// ============================================================================

// 输入线程函数
void* inputThreadFunc(void* arg);

// 输出线程函数
void* outputThreadFunc(void* arg);

// 执行单次解码器测试周期
bool testDecoderCycle(TestParams* params, int cycleNum, int* elapsedMs,
                       AnnexBParser* fileParser, bool useFileSource);

// 压力测试线程函数
void* stressTestThread(void* arg);

// 获取当前时间 (毫秒)
int64_t getTimeMs();

// 全局运行标志（外部可修改）
extern volatile bool g_running;

}  // namespace decoder_stress_test

#endif  // DECODER_STRESS_TEST_DECODER_CONTEXT_H_
