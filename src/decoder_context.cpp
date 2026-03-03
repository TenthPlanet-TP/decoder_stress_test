/*
 * Decoder Context Implementation
 */

#include "decoder_context.h"
#include "nalu_generator.h"
#include <android/log.h>
#include <sys/time.h>
#include <unistd.h>
#include <pthread.h>
#include <cstring>

#define LOG_TAG "DecoderContext"
#define ALOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define ALOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace decoder_stress_test {

// 全局运行标志
volatile bool g_running = true;

// ============================================================================
// 时间工具
// ============================================================================
int64_t getTimeMs() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

// ============================================================================
// 输入线程函数
// ============================================================================
void* inputThreadFunc(void* arg) {
    DecoderContext* ctx = static_cast<DecoderContext*>(arg);
    AMediaCodec* codec = ctx->codec;
    TestParams* params = ctx->params;
    int maxFrames = 10;

    ALOGI("[Input Thread] Starting, target frames: %d, source: %s",
          maxFrames, ctx->useFileSource ? "FILE" : "SYNTHETIC");

    for (int i = 0; i < maxFrames && g_running && !ctx->hasError.load(); i++) {
        ALOGD(">>> [Input Thread] AMediaCodec_dequeueInputBuffer()");
        ssize_t index = AMediaCodec_dequeueInputBuffer(codec, 5000000);
        ALOGD("<<< [Input Thread] AMediaCodec_dequeueInputBuffer() - index=%zd", index);

        if (index >= 0) {
            size_t bufferSize = 0;
            uint8_t* buffer = AMediaCodec_getInputBuffer(codec, static_cast<size_t>(index), &bufferSize);
            if (buffer == nullptr) {
                ALOGE("[Input Thread] Failed to get input buffer at index %zd", index);
                ctx->hasError = true;
                break;
            }

            int64_t presentationTimeUs = ctx->framesSubmitted.load() * 1000000 / params->fps;
            size_t actualSize = 0;

            if (ctx->useFileSource && ctx->fileParser != nullptr) {
                // 文件数据源
                NaluUnit nalu;
                int retryCount = 0;
                while (retryCount < 10) {
                    if (ctx->fileParser->parseNextNalu(&nalu)) {
                        if (nalu.isConfig) {
                            ALOGD("[Input Thread] Skipping config NALU in file mode: type=%d", nalu.nalUnitType);
                            retryCount++;
                            continue;
                        }

                        if (nalu.data.size() <= bufferSize) {
                            std::memcpy(buffer, nalu.data.data(), nalu.data.size());
                            actualSize = nalu.data.size();
                            presentationTimeUs = nalu.presentationTimeUs;
                            ALOGD("[Input Thread] File NALU: type=%d, size=%zu",
                                  nalu.nalUnitType, actualSize);
                        } else {
                            ALOGW("[Input Thread] NALU too large: %zu > %zu, skipping",
                                  nalu.data.size(), bufferSize);
                            retryCount++;
                            continue;
                        }
                        break;
                    } else {
                        ALOGW("[Input Thread] Failed to parse NALU from file, retry %d", retryCount);
                        retryCount++;
                        usleep(10000);
                    }
                }

                if (actualSize == 0) {
                    ALOGW("[Input Thread] File read failed, falling back to synthetic data");
                    actualSize = createTestFrame(params->mimeType, buffer, bufferSize,
                                                  ctx->framesSubmitted.load(), FRAME_TYPE_IDR,
                                                  params->width, params->height);
                }
            } else {
                // 模拟数据源
                actualSize = createTestFrame(params->mimeType, buffer, bufferSize,
                                              ctx->framesSubmitted.load(), FRAME_TYPE_IDR,
                                              params->width, params->height);
            }

            ALOGD(">>> [Input Thread] AMediaCodec_queueInputBuffer()");
            media_status_t err = AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(index), 0, actualSize,
                                                               presentationTimeUs, 0);
            ALOGD("<<< [Input Thread] AMediaCodec_queueInputBuffer() - status=%d", err);

            if (err != AMEDIA_OK) {
                ALOGE("[Input Thread] Failed to queue input buffer: %d", err);
                ctx->hasError = true;
                break;
            }

            ctx->framesSubmitted++;
            ALOGI("[Input Thread] Frame %d submitted, size: %zu (buffer: %zu)",
                  ctx->framesSubmitted.load(), actualSize, bufferSize);

        } else if (index == -EAGAIN) {
            ALOGW("[Input Thread] No available input buffer, retrying...");
            usleep(10000);
            i--;
        } else {
            ALOGE("[Input Thread] Dequeue input buffer failed: %zd", index);
            ctx->hasError = true;
            break;
        }
    }

    // 发送 EOS
    if (!ctx->hasError.load() && g_running) {
        ssize_t index = AMediaCodec_dequeueInputBuffer(codec, 1000000);
        if (index >= 0) {
            AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(index), 0, 0, 0,
                                          AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
            ALOGI("[Input Thread] EOS sent");
        }
    }

    ctx->inputDone = true;
    ALOGI("[Input Thread] Finished, submitted %d frames", ctx->framesSubmitted.load());
    return nullptr;
}

// ============================================================================
// 输出线程函数
// ============================================================================
void* outputThreadFunc(void* arg) {
    DecoderContext* ctx = static_cast<DecoderContext*>(arg);
    AMediaCodec* codec = ctx->codec;

    ALOGI("[Output Thread] Starting");

    while (g_running && !ctx->hasError.load()) {
        AMediaCodecBufferInfo info;
        ALOGD(">>> [Output Thread] AMediaCodec_dequeueOutputBuffer()");
        ssize_t outIndex = AMediaCodec_dequeueOutputBuffer(codec, &info, 500000);
        ALOGD("<<< [Output Thread] AMediaCodec_dequeueOutputBuffer() - index=%zd", outIndex);

        if (outIndex >= 0) {
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                ALOGI("[Output Thread] Received EOS");
                ALOGD(">>> [Output Thread] AMediaCodec_releaseOutputBuffer()");
                AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(outIndex), false);
                ALOGD("<<< [Output Thread] AMediaCodec_releaseOutputBuffer()");
                break;
            }

            ctx->framesReceived++;
            ALOGI("[Output Thread] Frame %d received, size: %d, pts: %lld",
                  ctx->framesReceived.load(), info.size, static_cast<long long>(info.presentationTimeUs));

            ALOGD(">>> [Output Thread] AMediaCodec_releaseOutputBuffer()");
            AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(outIndex), false);
            ALOGD("<<< [Output Thread] AMediaCodec_releaseOutputBuffer()");

        } else if (outIndex == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            ALOGI("[Output Thread] Output format changed");

        } else if (outIndex == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            ALOGI("[Output Thread] Output buffers changed");

        } else if (outIndex == -EAGAIN || outIndex == -ETIMEDOUT) {
            if (ctx->inputDone.load()) {
                int waitCount = 0;
                while (waitCount < 20 && g_running) {
                    ALOGD(">>> [Output Thread] AMediaCodec_dequeueOutputBuffer() (late)");
                    outIndex = AMediaCodec_dequeueOutputBuffer(codec, &info, 500000);
                    ALOGD("<<< [Output Thread] AMediaCodec_dequeueOutputBuffer() (late) - index=%zd", outIndex);
                    if (outIndex >= 0) {
                        if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                            ALOGI("[Output Thread] Received EOS (late)");
                            ALOGD(">>> [Output Thread] AMediaCodec_releaseOutputBuffer() (late)");
                            AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(outIndex), false);
                            ALOGD("<<< [Output Thread] AMediaCodec_releaseOutputBuffer() (late)");
                            break;
                        }
                        ctx->framesReceived++;
                        ALOGD(">>> [Output Thread] AMediaCodec_releaseOutputBuffer() (late)");
                        AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(outIndex), false);
                        ALOGD("<<< [Output Thread] AMediaCodec_releaseOutputBuffer() (late)");
                    } else if (outIndex == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                        ALOGI("[Output Thread] Output format changed (late)");
                    } else {
                        waitCount++;
                    }
                }
                break;
            }
        } else {
            ALOGE("[Output Thread] Dequeue output buffer failed: %zd", outIndex);
        }
    }

    ctx->outputDone = true;
    ALOGI("[Output Thread] Finished, received %d frames", ctx->framesReceived.load());
    return nullptr;
}

// ============================================================================
// 发送配置数据辅助函数
// ============================================================================
static bool sendConfigBuffer(AMediaCodec* codec, const uint8_t* data, size_t size) {
    ssize_t index = AMediaCodec_dequeueInputBuffer(codec, 5000000);
    if (index < 0) {
        return false;
    }

    size_t bufferSize = 0;
    uint8_t* buffer = AMediaCodec_getInputBuffer(codec, static_cast<size_t>(index), &bufferSize);
    if (buffer == nullptr || size > bufferSize) {
        return false;
    }

    std::memcpy(buffer, data, size);
    media_status_t err = AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(index), 0, size, 0, 0);
    return (err == AMEDIA_OK);
}

// ============================================================================
// 单次解码器测试周期
// ============================================================================
bool testDecoderCycle(TestParams* params, int cycleNum, int* elapsedMs,
                       AnnexBParser* fileParser, bool useFileSource) {
    int64_t startTime = getTimeMs();
    AMediaCodec* codec = nullptr;
    AMediaFormat* format = nullptr;
    media_status_t err;

    ALOGI("========== Cycle %d ==========", cycleNum);
    ALOGI("Codec: %s, Size: %dx%d, Iteration: %d, Source: %s",
          params->mimeType, params->width, params->height,
          cycleNum, useFileSource ? "FILE" : "SYNTHETIC");

    // 1. 创建解码器
    ALOGI("[1] Creating decoder: %s", params->mimeType);
    codec = AMediaCodec_createDecoderByType(params->mimeType);
    if (codec == nullptr) {
        ALOGE("Failed to create codec for %s", params->mimeType);
        return false;
    }

    // 2. 配置解码器
    ALOGI("[2] Configuring decoder");
    format = AMediaFormat_new();
    if (format == nullptr) {
        ALOGE("Failed to create format");
        AMediaCodec_delete(codec);
        return false;
    }

    AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, params->mimeType);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_WIDTH, params->width);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_HEIGHT, params->height);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_STRIDE, params->width);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_SLICE_HEIGHT, params->height);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_COLOR_FORMAT, 0x15);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_MAX_WIDTH, params->width);
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_MAX_HEIGHT, params->height);

    err = AMediaCodec_configure(codec, format, nullptr, nullptr, 0);
    AMediaFormat_delete(format);
    format = nullptr;

    if (err != AMEDIA_OK) {
        ALOGE("Failed to configure codec: %d", err);
        AMediaCodec_delete(codec);
        return false;
    }

    // 3. 启动解码器
    ALOGI("[3] Starting decoder");
    ALOGD(">>> AMediaCodec_start()");
    err = AMediaCodec_start(codec);
    ALOGD("<<< AMediaCodec_start() - status=%d", err);
    if (err != AMEDIA_OK) {
        ALOGE("Failed to start codec: %d", err);
        AMediaCodec_delete(codec);
        return false;
    }

    // 4. 发送配置数据
    ALOGI("[4] Sending configuration data");

    if (useFileSource && fileParser != nullptr) {
        // 文件模式
        const std::vector<NaluUnit>& configNalus = fileParser->getConfigNalus();
        for (const auto& nalu : configNalus) {
            if (sendConfigBuffer(codec, nalu.data.data(), nalu.data.size())) {
                ALOGI("File config NALU sent: type=%d, size=%zu",
                      nalu.nalUnitType, nalu.data.size());
            }
        }
    } else {
        // 模拟模式
        bool isHevc = (params->mimeType != nullptr && std::strcmp(params->mimeType, "video/hevc") == 0);

        // 发送 VPS (仅 H.265)
        if (isHevc) {
            uint8_t vpsBuffer[256];
            size_t vpsSize = createTestFrame(params->mimeType, vpsBuffer, sizeof(vpsBuffer),
                                              0, FRAME_TYPE_VPS, params->width, params->height);
            if (sendConfigBuffer(codec, vpsBuffer, vpsSize)) {
                ALOGI("VPS data sent, size: %zu", vpsSize);
            }
        }

        // 发送 SPS
        uint8_t spsBuffer[256];
        size_t spsSize = createTestFrame(params->mimeType, spsBuffer, sizeof(spsBuffer),
                                          0, FRAME_TYPE_SPS, params->width, params->height);
        if (sendConfigBuffer(codec, spsBuffer, spsSize)) {
            ALOGI("SPS data sent, size: %zu", spsSize);
        }

        // 发送 PPS
        uint8_t ppsBuffer[256];
        size_t ppsSize = createTestFrame(params->mimeType, ppsBuffer, sizeof(ppsBuffer),
                                          0, FRAME_TYPE_PPS, params->width, params->height);
        if (sendConfigBuffer(codec, ppsBuffer, ppsSize)) {
            ALOGI("PPS data sent, size: %zu", ppsSize);
        }
    }

    // 5. 启动双线程解码
    ALOGI("[5] Starting dual-thread decoding mode");

    DecoderContext ctx;
    ctx.codec = codec;
    ctx.params = params;
    ctx.fileParser = fileParser;
    ctx.useFileSource = useFileSource;
    ctx.inputDone = false;
    ctx.outputDone = false;
    ctx.framesSubmitted = 0;
    ctx.framesReceived = 0;
    ctx.hasError = false;

    pthread_t inputThread, outputThread;
    int inputRet = pthread_create(&inputThread, nullptr, inputThreadFunc, &ctx);
    int outputRet = pthread_create(&outputThread, nullptr, outputThreadFunc, &ctx);

    if (inputRet != 0 || outputRet != 0) {
        ALOGE("Failed to create threads: input=%d, output=%d", inputRet, outputRet);
        ctx.hasError = true;
    }

    if (inputRet == 0) {
        pthread_join(inputThread, nullptr);
    }
    if (outputRet == 0) {
        pthread_join(outputThread, nullptr);
    }

    ALOGI("Decoding completed: submitted=%d, received=%d",
          ctx.framesSubmitted.load(), ctx.framesReceived.load());

    // 6. 停止解码器
    ALOGI("[6] Stopping decoder");
    ALOGD(">>> AMediaCodec_stop()");
    err = AMediaCodec_stop(codec);
    ALOGD("<<< AMediaCodec_stop() - status=%d", err);
    if (err != AMEDIA_OK) {
        ALOGE("Failed to stop codec: %d", err);
    }

    // 7. 释放解码器
    ALOGI("[7] Releasing decoder");
    ALOGD(">>> AMediaCodec_delete()");
    err = AMediaCodec_delete(codec);
    ALOGD("<<< AMediaCodec_delete() - status=%d", err);
    if (err != AMEDIA_OK) {
        ALOGE("Failed to delete codec: %d", err);
    }

    int64_t endTime = getTimeMs();
    *elapsedMs = static_cast<int>(endTime - startTime);

    ALOGI("========== Cycle %d completed in %d ms ==========", cycleNum, *elapsedMs);
    return true;
}

// ============================================================================
// 压力测试线程函数
// ============================================================================
void* stressTestThread(void* arg) {
    ThreadParams* threadParams = static_cast<ThreadParams*>(arg);
    TestParams* params = &threadParams->params;

    ALOGI("Thread %d started", threadParams->threadId);

    bool useFileSource = (params->inputFile != nullptr);
    AnnexBParser threadParser;
    AnnexBParser* fileParser = nullptr;

    if (useFileSource) {
        bool isHevc = (params->mimeType != nullptr &&
                       std::strcmp(params->mimeType, "video/hevc") == 0);

        if (!threadParser.init(params->inputFile, isHevc)) {
            ALOGE("Thread %d: Failed to init file parser, falling back to synthetic data",
                  threadParams->threadId);
            useFileSource = false;
        } else {
            fileParser = &threadParser;

            if (!threadParser.prescanForConfig()) {
                ALOGW("Thread %d: Required config NALUs not found in file", threadParams->threadId);
            }

            ALOGI("Thread %d: File parser initialized, isHevc=%d", threadParams->threadId, isHevc);
        }
    }

    for (int i = 0; i < params->testIterations && g_running; i++) {
        int elapsedMs = 0;

        if (useFileSource && fileParser != nullptr) {
            fileParser->reset();
        }

        bool success = testDecoderCycle(params, i, &elapsedMs, fileParser, useFileSource);

        if (success) {
            threadParams->successCount++;
            ALOGI("Thread %d: Cycle %d SUCCESS (%d ms)", threadParams->threadId, i, elapsedMs);

            if (elapsedMs > 5000) {
                threadParams->timeoutCount++;
                ALOGW("Thread %d: Cycle %d took too long (%d ms > 5000 ms)",
                      threadParams->threadId, i, elapsedMs);
            }
        } else {
            threadParams->failCount++;
            ALOGE("Thread %d: Cycle %d FAILED", threadParams->threadId, i);

            if (threadParams->failCount > 3) {
                ALOGE("Thread %d: Multiple failures detected, possible deadlock!", threadParams->threadId);
                g_running = false;
                break;
            }
        }

        if (params->releaseDelayMs > 0) {
            ALOGI("Thread %d: Delaying %d ms before next cycle",
                  threadParams->threadId, params->releaseDelayMs);
            usleep(static_cast<useconds_t>(params->releaseDelayMs * 1000));
        }
    }

    if (useFileSource && fileParser != nullptr) {
        threadParser.close();
    }

    ALOGI("Thread %d finished: Success=%d, Fail=%d, Timeout=%d",
          threadParams->threadId, threadParams->successCount,
          threadParams->failCount, threadParams->timeoutCount);

    return nullptr;
}

}  // namespace decoder_stress_test
