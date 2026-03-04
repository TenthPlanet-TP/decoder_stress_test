/*
 * Logger Module
 * 统一的日志管理模块
 *
 * 日志等级控制：
 *   - verbosity = 0: I/W/E (Info 及以上)
 *   - verbosity = 1: D/I/W/E (Debug 及以上)
 *   - verbosity = 2: V/D/I/W/E (Verbose 及以上)
 *
 * 使用方式：
 *   1. 在源文件顶部定义 LOG_TAG
 *   2. 包含此头文件
 *   3. 使用 ALOGV/ALOGD/ALOGI/ALOGW/ALOGE 宏
 *
 * 示例：
 *   #define LOG_TAG "MyModule"
 *   #include "logger.h"
 *   ALOGD("Debug message: %d", value);
 */

#ifndef DECODER_STRESS_TEST_LOGGER_H_
#define DECODER_STRESS_TEST_LOGGER_H_

#include <android/log.h>

namespace decoder_stress_test {

// ============================================================================
// 全局变量声明
// ============================================================================

// 全局运行标志
extern volatile bool g_running;

// 全局日志等级
// 0 - I 及以上, 1 - D 及以上, 2 - V 及以上
extern int g_verbosity;

// ============================================================================
// 日志等级枚举
// ============================================================================
enum LogLevel {
    LOG_LEVEL_VERBOSE = ANDROID_LOG_VERBOSE,
    LOG_LEVEL_DEBUG   = ANDROID_LOG_DEBUG,
    LOG_LEVEL_INFO    = ANDROID_LOG_INFO,
    LOG_LEVEL_WARN    = ANDROID_LOG_WARN,
    LOG_LEVEL_ERROR   = ANDROID_LOG_ERROR
};

// ============================================================================
// 日志辅助函数
// ============================================================================

// 检查是否应该输出该级别的日志
inline bool shouldLog(int level) {
    // V=2, D=3, I=4, W=5, E=6
    // verbosity=0 -> level >= 4 (I)
    // verbosity=1 -> level >= 3 (D)
    // verbosity=2 -> level >= 2 (V)
    return level >= (4 - g_verbosity);
}

}  // namespace decoder_stress_test

// ============================================================================
// 日志宏定义
// ============================================================================

// Verbose 级别 (仅 verbosity >= 2 时输出)
#define ALOGV(...) \
    do { \
        if (decoder_stress_test::shouldLog(ANDROID_LOG_VERBOSE)) { \
            __android_log_print(ANDROID_LOG_VERBOSE, LOG_TAG, __VA_ARGS__); \
        } \
    } while(0)

// Debug 级别 (仅 verbosity >= 1 时输出)
#define ALOGD(...) \
    do { \
        if (decoder_stress_test::shouldLog(ANDROID_LOG_DEBUG)) { \
            __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__); \
        } \
    } while(0)

// Info 级别 (始终输出)
#define ALOGI(...) \
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

// Warning 级别 (始终输出)
#define ALOGW(...) \
    __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

// Error 级别 (始终输出)
#define ALOGE(...) \
    __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#endif  // DECODER_STRESS_TEST_LOGGER_H_
