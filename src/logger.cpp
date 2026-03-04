/*
 * Logger Module Implementation
 * 日志模块实现 - 定义全局变量
 */

#include "logger.h"

namespace decoder_stress_test {

// ============================================================================
// 全局变量定义
// ============================================================================

// 全局运行标志
volatile bool g_running = true;

// 全局日志等级 (默认为 1，输出 Debug 及以上级别)
int g_verbosity = 1;

}  // namespace decoder_stress_test
