/*
 * NALU Types Definition
 * H.264/H.265 NALU 类型定义
 */

#ifndef DECODER_STRESS_TEST_NALU_TYPES_H_
#define DECODER_STRESS_TEST_NALU_TYPES_H_

namespace decoder_stress_test {

// ============================================================================
// H.264 NALU 类型定义
// ============================================================================
enum NaluTypeH264 {
    NALU_TYPE_SLICE    = 0x01,  // Non-IDR slice
    NALU_TYPE_IDR      = 0x05,  // IDR slice
    NALU_TYPE_SEI      = 0x06,  // Supplemental Enhancement Information
    NALU_TYPE_SPS      = 0x07,  // Sequence Parameter Set
    NALU_TYPE_PPS      = 0x08,  // Picture Parameter Set
};

// ============================================================================
// H.265 (HEVC) NALU 类型定义
// ============================================================================
enum NaluTypeHEVC {
    HEVC_NALU_TYPE_VPS    = 32,  // Video Parameter Set
    HEVC_NALU_TYPE_SPS    = 33,  // Sequence Parameter Set
    HEVC_NALU_TYPE_PPS    = 34,  // Picture Parameter Set
    HEVC_NALU_TYPE_IDR    = 19,  // IDR_W_RADL
    HEVC_NALU_TYPE_P      = 1,   // TRAIL_R (trailing picture)
};

// ============================================================================
// 帧类型定义（通用）
// ============================================================================
enum FrameType {
    FRAME_TYPE_VPS = 0,  // H.265 VPS
    FRAME_TYPE_SPS,
    FRAME_TYPE_PPS,
    FRAME_TYPE_IDR,
    FRAME_TYPE_P
};

// ============================================================================
// 解码错误类型
// ============================================================================
enum DecodeErrorType {
    DECODE_ERROR_NONE = 0,
    DECODE_ERROR_INVALID_DATA,    // 数据不合法
    DECODE_ERROR_TIMEOUT,         // 操作超时
    DECODE_ERROR_CODEC_ERROR,     // 解码器内部错误
    DECODE_ERROR_DEADLOCK         // 可能的死锁
};

// ============================================================================
// 配置 NALU 判断函数
// ============================================================================

// 判断是否为 H.264 配置 NALU (SPS/PPS)
inline bool isH264ConfigNalu(int nalType) {
    return (nalType == NALU_TYPE_SPS || nalType == NALU_TYPE_PPS);
}

// 判断是否为 H.265 配置 NALU (VPS/SPS/PPS)
inline bool isHevcConfigNalu(int nalType) {
    return (nalType == HEVC_NALU_TYPE_VPS ||
            nalType == HEVC_NALU_TYPE_SPS ||
            nalType == HEVC_NALU_TYPE_PPS);
}

}  // namespace decoder_stress_test

#endif  // DECODER_STRESS_TEST_NALU_TYPES_H_
