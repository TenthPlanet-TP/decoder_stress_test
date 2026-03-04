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
#include <functional>
#include <atomic>
#include <mutex>
#include <condition_variable>

#define LOG_TAG "DecoderStressTest"
#define ALOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define ALOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

// 全局标志，用于控制测试
static volatile bool g_running = true;
static volatile int g_testCount = 0;
static volatile int g_errorCount = 0;
static volatile int g_timeoutCount = 0;

// 信号处理
void signal_handler(int sig) {
    ALOGI("Received signal %d, stopping test...", sig);
    g_running = false;
}

// 获取当前时间 (毫秒)
static int64_t get_time_ms() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

// 解码器测试参数
typedef struct {
    const char *mimeType;
    int width;
    int height;
    int fps;
    int testIterations;
    int releaseDelayMs;
    const char *inputFile;  // 输入文件路径 (Annex B 裸流)
} TestParams;

// 线程参数
typedef struct {
    int threadId;
    TestParams params;
    int successCount;
    int failCount;
    int timeoutCount;
} ThreadParams;

// ============================================================================
// BitWriter 类 - 位写入器，支持 Exp-Golomb 编码
// ============================================================================
class BitWriter {
private:
    std::vector<uint8_t> buffer;
    uint32_t currentByte = 0;
    int bitPosition = 7;  // 从最高位开始

public:
    void writeBit(int bit) {
        if (bit) currentByte |= (1 << bitPosition);
        bitPosition--;
        if (bitPosition < 0) {
            buffer.push_back(currentByte);
            currentByte = 0;
            bitPosition = 7;
        }
    }

    void writeBits(uint32_t value, int numBits) {
        for (int i = numBits - 1; i >= 0; i--) {
            writeBit((value >> i) & 1);
        }
    }

    // 无符号 Exp-Golomb 编码 (ue(v))
    void writeUE(uint32_t value) {
        uint32_t code = value + 1;
        int leadingZeros = 0;
        while ((code >> (leadingZeros + 1)) != 0) leadingZeros++;

        for (int i = 0; i < leadingZeros; i++) writeBit(0);
        writeBits(code, leadingZeros + 1);
    }

    // 有符号 Exp-Golomb 编码 (se(v))
    void writeSE(int value) {
        writeUE(value <= 0 ? (uint32_t)(-2 * value) : (uint32_t)(2 * value - 1));
    }

    void byteAlign() {
        if (bitPosition != 7) {
            buffer.push_back(currentByte);
            currentByte = 0;
            bitPosition = 7;
        }
    }

    void appendByte(uint8_t byte) {
        byteAlign();
        buffer.push_back(byte);
    }

    void appendBytes(const uint8_t* data, size_t len) {
        byteAlign();
        buffer.insert(buffer.end(), data, data + len);
    }

    size_t size() const {
        return buffer.size();
    }

    std::vector<uint8_t> getData() {
        byteAlign();
        return buffer;
    }

    void clear() {
        buffer.clear();
        currentByte = 0;
        bitPosition = 7;
    }
};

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

// ============================================================================
// Annex B 文件解析器相关结构
// ============================================================================

// NALU 缓存单元
typedef struct {
    std::vector<uint8_t> data;  // 完整 NALU 数据（含 start code）
    int nalUnitType;            // NALU 类型
    bool isConfig;              // 是否为配置数据 (SPS/PPS/VPS)
    int64_t presentationTimeUs; // 显示时间戳
} NaluUnit;

// 文件解析器状态
typedef struct {
    FILE *file;                     // 文件句柄
    std::string filePath;           // 文件路径
    bool isHevc;                    // 是否为 HEVC

    // 读取缓冲区
    std::vector<uint8_t> readBuffer;  // 文件读取缓冲区
    size_t bufferSize;                // 缓冲区大小
    size_t bufferPos;                 // 当前读取位置
    size_t dataInBuffer;              // 缓冲区中有效数据量

    // 配置数据缓存 (SPS/PPS/VPS)
    std::vector<NaluUnit> configNalus;
    bool hasVps;
    bool hasSps;
    bool hasPps;

    // 统计信息
    int totalFramesRead;            // 总帧数计数
    int fileLoopCount;              // 文件重读次数

    // 错误状态
    bool hasError;
} FileParserContext;

// ============================================================================
// 解码器上下文 - 用于输入输出分离的双线程模式
// ============================================================================
typedef struct {
    AMediaCodec *codec;
    TestParams *params;
    FileParserContext *fileParser;  // 文件解析器指针
    bool useFileSource;             // 是否使用文件数据源

    std::atomic<bool> inputDone;
    std::atomic<bool> outputDone;
    std::atomic<int> framesSubmitted;
    std::atomic<int> framesReceived;
    std::atomic<bool> hasError;
    std::mutex mutex;
    std::condition_variable cv;
} DecoderContext;

// 错误类型枚举
typedef enum {
    DECODE_ERROR_NONE = 0,
    DECODE_ERROR_INVALID_DATA,    // 数据不合法
    DECODE_ERROR_TIMEOUT,         // 操作超时
    DECODE_ERROR_CODEC_ERROR,     // 解码器内部错误
    DECODE_ERROR_DEADLOCK         // 可能的死锁
} DecodeErrorType;

// 错误统计结构
struct ErrorStats {
    std::atomic<int> decodeErrors{0};      // 解码错误
    std::atomic<int> timeoutErrors{0};     // 超时错误
    std::atomic<int> codecErrors{0};       // 解码器错误
    std::atomic<int> deadlockSuspected{0}; // 疑似死锁
};

// ============================================================================
// H.264 合法帧数据生成函数
// ============================================================================

// 生成 H.264 SPS (Sequence Parameter Set)
static std::vector<uint8_t> generate_sps_h264(int width, int height) {
    BitWriter bw;

    // profile_idc = 100 (High Profile) - 更好的兼容性
    bw.writeBits(100, 8);
    // constraint_set flags - High Profile 的约束标志
    bw.writeBits(0x00, 8);  // constraint_set0-5_flag = 0
    // level_idc = 30 (Level 3.0)
    bw.writeBits(30, 8);

    // seq_parameter_set_id = 0
    bw.writeUE(0);

    // High Profile 特有字段
    // chroma_format_idc = 1 (4:2:0)
    bw.writeUE(1);
    // bit_depth_luma_minus8 = 0
    bw.writeUE(0);
    // bit_depth_chroma_minus8 = 0
    bw.writeUE(0);
    // qpprime_y_zero_transform_bypass_flag = 0
    bw.writeBit(0);
    // seq_scaling_matrix_present_flag = 0
    bw.writeBit(0);

    // log2_max_frame_num_minus4 = 0 (frame_num 使用 4 位)
    bw.writeUE(0);

    // pic_order_cnt_type = 2 (不使用 POC，最简单)
    bw.writeUE(2);

    // max_num_ref_frames = 1
    bw.writeUE(1);

    // gaps_in_frame_num_value_allowed_flag = 0
    bw.writeBit(0);

    // pic_width_in_mbs_minus1
    bw.writeUE((width / 16) - 1);

    // pic_height_in_map_units_minus1
    bw.writeUE((height / 16) - 1);

    // frame_mbs_only_flag = 1 (逐行扫描)
    bw.writeBit(1);

    // direct_8x8_inference_flag = 1
    bw.writeBit(1);

    // frame_cropping_flag = 0
    bw.writeBit(0);

    // vui_parameters_present_flag = 0
    bw.writeBit(0);

    // RBSP trailing bits
    bw.writeBit(1);
    bw.byteAlign();

    return bw.getData();
}

// 生成 H.264 PPS (Picture Parameter Set)
static std::vector<uint8_t> generate_pps_h264() {
    BitWriter bw;

    // pic_parameter_set_id = 0
    bw.writeUE(0);

    // seq_parameter_set_id = 0
    bw.writeUE(0);

    // entropy_coding_mode_flag = 1 (CABAC - High Profile 需要)
    bw.writeBit(1);

    // bottom_field_pic_order_in_frame_present_flag = 0
    bw.writeBit(0);

    // num_slice_groups_minus1 = 0
    bw.writeUE(0);

    // num_ref_idx_l0_default_active_minus1 = 0
    bw.writeUE(0);

    // num_ref_idx_l1_default_active_minus1 = 0
    bw.writeUE(0);

    // weighted_pred_flag = 0
    bw.writeBit(0);

    // weighted_bipred_idc = 0
    bw.writeBits(0, 2);

    // pic_init_qp_minus26 = 0
    bw.writeSE(0);

    // pic_init_qs_minus26 = 0
    bw.writeSE(0);

    // chroma_qp_index_offset = 0
    bw.writeSE(0);

    // deblocking_filter_control_present_flag = 1 (需要)
    bw.writeBit(1);

    // constrained_intra_pred_flag = 0
    bw.writeBit(0);

    // redundant_pic_cnt_present_flag = 0
    bw.writeBit(0);

    // RBSP trailing bits
    bw.writeBit(1);
    bw.byteAlign();

    return bw.getData();
}

// 生成 H.264 IDR Slice (使用 I_PCM 模式)
static std::vector<uint8_t> generate_idr_slice_h264(int width, int height, int frame_num, int idr_pic_id) {
    BitWriter bw;

    // Slice header
    // first_mb_in_slice = 0
    bw.writeUE(0);

    // slice_type = 2 (I slice - 标准 I 帧，不是 7)
    bw.writeUE(2);

    // pic_parameter_set_id = 0
    bw.writeUE(0);

    // frame_num (根据 log2_max_frame_num_minus4=0，使用 4 位)
    bw.writeBits(frame_num & 0x0F, 4);

    // idr_pic_id
    bw.writeUE(idr_pic_id);

    // dec_ref_pic_marking (no_output_of_prior_pics_flag, long_term_reference_flag)
    // 对于 IDR 帧，需要 no_output_of_prior_pics_flag 和 long_term_reference_flag
    bw.writeBit(0);  // no_output_of_prior_pics_flag = 0
    bw.writeBit(0);  // long_term_reference_flag = 0

    // slice_qp_delta = 0 (QP = pic_init_qp_minus26 + 26 = 26)
    bw.writeSE(0);

    // deblocking_filter_control: disable_deblocking_filter_idc = 1 (禁用)
    // 因为 deblocking_filter_control_present_flag = 1
    bw.writeUE(1);

    // Slice header 结束，字节对齐
    bw.writeBit(1);
    bw.byteAlign();

    // 宏块数据：I_PCM 模式
    int numMBs = (width / 16) * (height / 16);

    for (int mb = 0; mb < numMBs; mb++) {
        // mb_type = 25 (I_PCM in High profile)
        bw.writeUE(25);

        // I_PCM 需要字节对齐
        bw.byteAlign();

        // PCM 像素数据：YUV420 格式
        // Y: 16x16 = 256 字节
        for (int i = 0; i < 256; i++) {
            bw.writeBits(128, 8);  // 灰色填充 (Y=128)
        }
        // Cb: 8x8 = 64 字节
        for (int i = 0; i < 64; i++) {
            bw.writeBits(128, 8);  // 灰色填充 (Cb=128)
        }
        // Cr: 8x8 = 64 字节
        for (int i = 0; i < 64; i++) {
            bw.writeBits(128, 8);  // 灰色填充 (Cr=128)
        }
    }

    return bw.getData();
}

// 将 NALU 添加 start code 并写入缓冲区
static void write_nalu_to_buffer(uint8_t *data, size_t maxSize, size_t *outSize,
                                  const std::vector<uint8_t>& naluData, int nalUnitType) {
    size_t totalSize = 4 + 1 + naluData.size();  // start code + NALU header + RBSP

    if (totalSize > maxSize) {
        ALOGW("Buffer too small for NALU, need %zu, have %zu", totalSize, maxSize);
        totalSize = maxSize;
    }

    size_t offset = 0;

    // Start code: 0x00 0x00 0x00 0x01
    data[offset++] = 0x00;
    data[offset++] = 0x00;
    data[offset++] = 0x00;
    data[offset++] = 0x01;

    // NALU header: forbidden_zero_bit(1) + nal_ref_idc(2) + nal_unit_type(5)
    int nalRefIdc = (nalUnitType == NALU_TYPE_SPS || nalUnitType == NALU_TYPE_PPS ||
                     nalUnitType == NALU_TYPE_IDR) ? 3 : 0;
    data[offset++] = (nalRefIdc << 5) | nalUnitType;

    // RBSP 数据
    size_t copyLen = std::min(naluData.size(), maxSize - offset);
    memcpy(data + offset, naluData.data(), copyLen);
    offset += copyLen;

    *outSize = offset;
}

// 创建 H.264 测试帧（新版本，使用合法数据）
static size_t create_test_h264_frame(uint8_t *data, size_t size, int frameNum, FrameType frameType,
                                    int width, int height) {
    memset(data, 0, size);
    size_t outSize = 0;

    switch (frameType) {
        case FRAME_TYPE_SPS: {
            std::vector<uint8_t> spsData = generate_sps_h264(width, height);
            write_nalu_to_buffer(data, size, &outSize, spsData, NALU_TYPE_SPS);
            break;
        }

        case FRAME_TYPE_PPS: {
            std::vector<uint8_t> ppsData = generate_pps_h264();
            write_nalu_to_buffer(data, size, &outSize, ppsData, NALU_TYPE_PPS);
            break;
        }

        case FRAME_TYPE_IDR: {
            std::vector<uint8_t> sliceData = generate_idr_slice_h264(width, height, frameNum, frameNum);
            write_nalu_to_buffer(data, size, &outSize, sliceData, NALU_TYPE_IDR);
            break;
        }

        case FRAME_TYPE_P:
        case FRAME_TYPE_VPS:
        default: {
            // 不再支持 P 帧，全部使用 IDR 帧
            std::vector<uint8_t> sliceData = generate_idr_slice_h264(width, height, frameNum, frameNum);
            write_nalu_to_buffer(data, size, &outSize, sliceData, NALU_TYPE_IDR);
            break;
        }
    }

    return outSize;
}

// 旧版本兼容接口（使用默认分辨率）
static size_t create_test_h264_frame(uint8_t *data, size_t size, int frameNum, FrameType frameType) {
    // 默认使用 720p
    return create_test_h264_frame(data, size, frameNum, frameType, 1280, 720);
}

// 保留旧函数签名以兼容
static size_t create_test_h264_frame(uint8_t *data, size_t size, int frameNum) {
    // 全部使用 IDR 帧
    return create_test_h264_frame(data, size, frameNum, FRAME_TYPE_IDR, 1280, 720);
}

// ============================================================================
// H.265 合法帧数据生成函数
// ============================================================================

// 生成 H.265 VPS (Video Parameter Set)
static std::vector<uint8_t> generate_vps_hevc() {
    BitWriter bw;

    // vps_video_parameter_set_id = 0
    bw.writeBits(0, 4);
    // vps_base_layer_internal_flag = 1
    bw.writeBit(1);
    // vps_base_layer_available_flag = 1
    bw.writeBit(1);
    // vps_max_layers_minus1 = 0
    bw.writeBits(0, 6);
    // vps_max_sub_layers_minus1 = 0
    bw.writeBits(0, 3);
    // vps_temporal_id_nesting_flag = 1
    bw.writeBit(1);
    // vps_reserved_0xffff_16bits
    bw.writeBits(0xFFFF, 16);

    // profile_tier_level (简化)
    // general_profile_space = 0
    bw.writeBits(0, 2);
    // general_tier_flag = 0
    bw.writeBit(0);
    // general_profile_idc = 1 (Main)
    bw.writeBits(1, 5);
    // general_profile_compatibility_flag[32]
    bw.writeBits(0x40000000, 32);
    // general_progressive_source_flag = 1
    bw.writeBit(1);
    // general_interlaced_source_flag = 0
    bw.writeBit(0);
    // general_non_packed_constraint_flag = 0
    bw.writeBit(0);
    // general_frame_only_constraint_flag = 1
    bw.writeBit(1);
    // general_reserved_zero_44bits
    bw.writeBits(0, 44);
    // general_level_idc = 90 (Level 3.0)
    bw.writeBits(90, 8);

    // vps_sub_layer_ordering_info_present_flag = 1
    bw.writeBit(1);
    // vps_max_dec_pic_buffering_minus1[0] = 0
    bw.writeUE(0);
    // vps_max_num_reorder_pics[0] = 0
    bw.writeUE(0);
    // vps_max_latency_increase_plus1[0] = 0
    bw.writeUE(0);

    // vps_max_layer_id = 0
    bw.writeBits(0, 6);
    // vps_num_layer_sets_minus1 = 0
    bw.writeUE(0);

    // vps_timing_info_present_flag = 0
    bw.writeBit(0);

    // RBSP trailing bits
    bw.writeBit(1);
    bw.byteAlign();

    return bw.getData();
}

// 生成 H.265 SPS (Sequence Parameter Set)
static std::vector<uint8_t> generate_sps_hevc(int width, int height) {
    BitWriter bw;

    // sps_video_parameter_set_id = 0
    bw.writeBits(0, 4);
    // sps_max_sub_layers_minus1 = 0
    bw.writeBits(0, 3);
    // sps_temporal_id_nesting_flag = 1
    bw.writeBit(1);

    // profile_tier_level (简化，同 VPS)
    bw.writeBits(0, 2);  // general_profile_space
    bw.writeBit(0);      // general_tier_flag
    bw.writeBits(1, 5);  // general_profile_idc (Main)
    bw.writeBits(0x40000000, 32);  // profile_compatibility
    bw.writeBit(1);      // progressive_source
    bw.writeBit(0);      // interlaced_source
    bw.writeBit(0);      // non_packed_constraint
    bw.writeBit(1);      // frame_only_constraint
    bw.writeBits(0, 44); // reserved_zero_44bits
    bw.writeBits(90, 8); // level_idc

    // sps_seq_parameter_set_id = 0
    bw.writeUE(0);
    // chroma_format_idc = 1 (4:2:0)
    bw.writeUE(1);

    // pic_width_in_luma_samples
    bw.writeUE(width);
    // pic_height_in_luma_samples
    bw.writeUE(height);

    // conformance_window_flag = 0
    bw.writeBit(0);

    // bit_depth_luma_minus8 = 0
    bw.writeUE(0);
    // bit_depth_chroma_minus8 = 0
    bw.writeUE(0);

    // log2_max_pic_order_cnt_lsb_minus4 = 0
    bw.writeUE(0);

    // sps_sub_layer_ordering_info_present_flag = 1
    bw.writeBit(1);
    // sps_max_dec_pic_buffering_minus1[0] = 0
    bw.writeUE(0);
    // sps_max_num_reorder_pics[0] = 0
    bw.writeUE(0);
    // sps_max_latency_increase_plus1[0] = 0
    bw.writeUE(0);

    // log2_min_luma_coding_block_size_minus3 = 0
    bw.writeUE(0);
    // log2_diff_max_min_luma_coding_block_size = 3 (CB size = 64)
    bw.writeUE(3);
    // log2_min_luma_transform_block_size_minus2 = 0
    bw.writeUE(0);
    // log2_diff_max_min_luma_transform_block_size = 3
    bw.writeUE(3);
    // max_transform_hierarchy_depth_inter = 0
    bw.writeUE(0);
    // max_transform_hierarchy_depth_intra = 0
    bw.writeUE(0);

    // scaling_list_enabled_flag = 0
    bw.writeBit(0);
    // amp_enabled_flag = 0
    bw.writeBit(0);
    // sample_adaptive_offset_enabled_flag = 0
    bw.writeBit(0);
    // pcm_enabled_flag = 0
    bw.writeBit(0);

    // num_short_term_ref_pic_sets = 0
    bw.writeUE(0);

    // long_term_ref_pics_present_flag = 0
    bw.writeBit(0);

    // sps_temporal_mvp_enabled_flag = 0
    bw.writeBit(0);

    // strong_intra_smoothing_enabled_flag = 0
    bw.writeBit(0);

    // vui_parameters_present_flag = 0
    bw.writeBit(0);

    // RBSP trailing bits
    bw.writeBit(1);
    bw.byteAlign();

    return bw.getData();
}

// 生成 H.265 PPS (Picture Parameter Set)
static std::vector<uint8_t> generate_pps_hevc() {
    BitWriter bw;

    // pps_pic_parameter_set_id = 0
    bw.writeUE(0);
    // pps_seq_parameter_set_id = 0
    bw.writeUE(0);
    // dependent_slice_segments_enabled_flag = 0
    bw.writeBit(0);
    // output_flag_present_flag = 0
    bw.writeBit(0);
    // num_extra_slice_header_bits = 0
    bw.writeBits(0, 3);
    // sign_data_hiding_enabled_flag = 0
    bw.writeBit(0);
    // cabac_init_present_flag = 0
    bw.writeBit(0);
    // num_ref_idx_l0_default_active_minus1 = 0
    bw.writeUE(0);
    // num_ref_idx_l1_default_active_minus1 = 0
    bw.writeUE(0);
    // init_qp_minus26 = 0
    bw.writeSE(0);
    // constrained_intra_pred_flag = 0
    bw.writeBit(0);
    // transform_skip_enabled_flag = 0
    bw.writeBit(0);
    // cu_qp_delta_enabled_flag = 0
    bw.writeBit(0);
    // pps_cb_qp_offset = 0
    bw.writeSE(0);
    // pps_cr_qp_offset = 0
    bw.writeSE(0);
    // pps_slice_chroma_qp_offsets_present_flag = 0
    bw.writeBit(0);
    // weighted_pred_flag = 0
    bw.writeBit(0);
    // weighted_bipred_flag = 0
    bw.writeBit(0);
    // transquant_bypass_enabled_flag = 0
    bw.writeBit(0);
    // tiles_enabled_flag = 0
    bw.writeBit(0);
    // entropy_coding_sync_enabled_flag = 0
    bw.writeBit(0);
    // pps_loop_filter_across_slices_enabled_flag = 0
    bw.writeBit(0);
    // deblocking_filter_control_present_flag = 0
    bw.writeBit(0);
    // pps_scaling_list_data_present_flag = 0
    bw.writeBit(0);
    // lists_modification_present_flag = 0
    bw.writeBit(0);
    // log2_parallel_merge_level_minus2 = 0
    bw.writeUE(0);
    // slice_segment_header_extension_present_flag = 0
    bw.writeBit(0);
    // pps_extension_present_flag = 0
    bw.writeBit(0);

    // RBSP trailing bits
    bw.writeBit(1);
    bw.byteAlign();

    return bw.getData();
}

// 生成 H.265 IDR Slice (简化版本)
static std::vector<uint8_t> generate_idr_slice_hevc(int width, int height, int frame_num) {
    BitWriter bw;

    // Slice header (简化)
    // first_slice_segment_in_pic_flag = 1
    bw.writeBit(1);
    // no_output_of_prior_pics_flag = 0
    bw.writeBit(0);
    // slice_pic_parameter_set_id = 0
    bw.writeUE(0);

    // slice_type = 2 (I slice)
    bw.writeUE(2);

    // slice_qp_delta = 0
    bw.writeSE(0);

    // 字节对齐
    bw.writeBit(1);
    bw.byteAlign();

    // 简化的 slice 数据 - 填充一些数据
    // 实际 H.265 需要更复杂的编码，这里简化处理
    for (size_t i = 0; i < 1024; i++) {
        bw.writeBits(0, 8);
    }

    return bw.getData();
}

// 将 H.265 NALU 添加 start code 并写入缓冲区
static void write_nalu_hevc_to_buffer(uint8_t *data, size_t maxSize, size_t *outSize,
                                       const std::vector<uint8_t>& naluData, int nalUnitType) {
    size_t totalSize = 4 + 2 + naluData.size();  // start code + NALU header (2 bytes) + RBSP

    if (totalSize > maxSize) {
        ALOGW("Buffer too small for HEVC NALU, need %zu, have %zu", totalSize, maxSize);
        totalSize = maxSize;
    }

    size_t offset = 0;

    // Start code: 0x00 0x00 0x00 0x01
    data[offset++] = 0x00;
    data[offset++] = 0x00;
    data[offset++] = 0x00;
    data[offset++] = 0x01;

    // H.265 NALU header (2 bytes):
    // forbidden_zero_bit(1) + nal_unit_type(6) + nuh_layer_id_hi(1)
    // nuh_layer_id_lo(5) + nuh_temporal_id_plus1(3)
    int layerId = 0;
    int temporalIdPlus1 = 1;
    data[offset++] = (nalUnitType << 1) | ((layerId >> 5) & 1);
    data[offset++] = ((layerId & 0x1F) << 3) | temporalIdPlus1;

    // RBSP 数据
    size_t copyLen = std::min(naluData.size(), maxSize - offset);
    memcpy(data + offset, naluData.data(), copyLen);
    offset += copyLen;

    *outSize = offset;
}

// 创建 H.265 测试帧（新版本，使用合法数据）
static size_t create_test_hevc_frame(uint8_t *data, size_t size, int frameNum, FrameType frameType,
                                    int width, int height) {
    memset(data, 0, size);
    size_t outSize = 0;

    switch (frameType) {
        case FRAME_TYPE_VPS: {
            std::vector<uint8_t> vpsData = generate_vps_hevc();
            write_nalu_hevc_to_buffer(data, size, &outSize, vpsData, HEVC_NALU_TYPE_VPS);
            break;
        }

        case FRAME_TYPE_SPS: {
            std::vector<uint8_t> spsData = generate_sps_hevc(width, height);
            write_nalu_hevc_to_buffer(data, size, &outSize, spsData, HEVC_NALU_TYPE_SPS);
            break;
        }

        case FRAME_TYPE_PPS: {
            std::vector<uint8_t> ppsData = generate_pps_hevc();
            write_nalu_hevc_to_buffer(data, size, &outSize, ppsData, HEVC_NALU_TYPE_PPS);
            break;
        }

        case FRAME_TYPE_IDR:
        case FRAME_TYPE_P:
        default: {
            std::vector<uint8_t> sliceData = generate_idr_slice_hevc(width, height, frameNum);
            write_nalu_hevc_to_buffer(data, size, &outSize, sliceData, HEVC_NALU_TYPE_IDR);
            break;
        }
    }

    return outSize;
}

// 旧版本兼容接口
static size_t create_test_hevc_frame(uint8_t *data, size_t size, int frameNum, FrameType frameType) {
    return create_test_hevc_frame(data, size, frameNum, frameType, 1280, 720);
}

// 统一的帧创建入口（新版本，带分辨率参数）
static size_t create_test_frame(const char *mimeType, uint8_t *data, size_t size,
                              int frameNum, FrameType frameType, int width, int height) {
    if (mimeType != NULL && strcmp(mimeType, "video/hevc") == 0) {
        return create_test_hevc_frame(data, size, frameNum, frameType, width, height);
    } else {
        return create_test_h264_frame(data, size, frameNum, frameType, width, height);
    }
}

// 旧版本兼容接口
static size_t create_test_frame(const char *mimeType, uint8_t *data, size_t size,
                              int frameNum, FrameType frameType) {
    return create_test_frame(mimeType, data, size, frameNum, frameType, 1280, 720);
}

// ============================================================================
// Annex B 裸流解析器
// ============================================================================

// 查找 start code (0x00 0x00 0x01 或 0x00 0x00 0x00 0x01)
// 返回 start code 起始位置，若未找到返回 -1
static ssize_t find_start_code(const uint8_t *data, size_t size, size_t startPos) {
    for (size_t i = startPos; i + 2 < size; i++) {
        if (data[i] == 0 && data[i+1] == 0) {
            if (data[i+2] == 1) {
                return i;  // 3 字节 start code
            }
            if (i + 3 < size && data[i+2] == 0 && data[i+3] == 1) {
                return i;  // 4 字节 start code
            }
        }
    }
    return -1;
}

// 获取 start code 长度 (3 或 4)
static int get_start_code_length(const uint8_t *data, size_t pos) {
    if (pos + 3 < 10000 && data[pos] == 0 && data[pos+1] == 0 &&
        data[pos+2] == 0 && data[pos+3] == 1) {
        return 4;
    }
    return 3;
}

// 解析 NALU 类型
static void parse_nalu_type(const uint8_t *naluHeader, bool isHevc,
                           int *outNalType, int *outNalRefIdc) {
    if (isHevc) {
        // H.265: NALU header 2 字节
        // (forbidden_zero_bit << 15) | (nal_unit_type << 9) | ...
        *outNalType = (naluHeader[0] >> 1) & 0x3F;
        *outNalRefIdc = 0;
    } else {
        // H.264: NALU header 1 字节
        // forbidden_zero_bit(1) + nal_ref_idc(2) + nal_unit_type(5)
        *outNalRefIdc = (naluHeader[0] >> 5) & 0x03;
        *outNalType = naluHeader[0] & 0x1F;
    }
}

// 判断是否为配置 NALU
static bool is_config_nalu(int nalType, bool isHevc) {
    if (isHevc) {
        return (nalType == HEVC_NALU_TYPE_VPS ||
                nalType == HEVC_NALU_TYPE_SPS ||
                nalType == HEVC_NALU_TYPE_PPS);
    } else {
        return (nalType == NALU_TYPE_SPS || nalType == NALU_TYPE_PPS);
    }
}

// 初始化文件解析器
static bool file_parser_init(FileParserContext *ctx, const char *filePath, bool isHevc) {
    memset(ctx, 0, sizeof(FileParserContext));

    ctx->file = fopen(filePath, "rb");
    if (ctx->file == NULL) {
        ALOGE("Failed to open file: %s", filePath);
        ctx->hasError = true;
        return false;
    }

    ctx->filePath = filePath;
    ctx->isHevc = isHevc;
    ctx->bufferSize = 1024 * 1024;  // 1MB 读取缓冲区
    ctx->readBuffer.resize(ctx->bufferSize);
    ctx->bufferPos = 0;
    ctx->dataInBuffer = 0;
    ctx->hasVps = false;
    ctx->hasSps = false;
    ctx->hasPps = false;
    ctx->hasError = false;

    ALOGI("File parser initialized: %s, isHevc=%d", filePath, isHevc);
    return true;
}

// 关闭文件解析器
static void file_parser_close(FileParserContext *ctx) {
    if (ctx->file != NULL) {
        fclose(ctx->file);
        ctx->file = NULL;
    }
    ctx->readBuffer.clear();
    ctx->configNalus.clear();
}

// 重置文件解析器到文件开头
static bool file_parser_reset(FileParserContext *ctx) {
    if (ctx->file == NULL) {
        return false;
    }

    fseek(ctx->file, 0, SEEK_SET);
    ctx->bufferPos = 0;
    ctx->dataInBuffer = 0;
    ctx->totalFramesRead = 0;
    ctx->fileLoopCount++;
    ctx->hasError = false;

    ALOGI("File parser reset, loop count: %d", ctx->fileLoopCount);
    return true;
}

// 从文件读取数据到缓冲区
static bool refill_buffer(FileParserContext *ctx) {
    // 移动剩余数据到缓冲区开头
    if (ctx->bufferPos > 0 && ctx->dataInBuffer > ctx->bufferPos) {
        size_t remaining = ctx->dataInBuffer - ctx->bufferPos;
        memmove(ctx->readBuffer.data(), ctx->readBuffer.data() + ctx->bufferPos, remaining);
        ctx->dataInBuffer = remaining;
        ctx->bufferPos = 0;
    } else if (ctx->bufferPos >= ctx->dataInBuffer) {
        ctx->bufferPos = 0;
        ctx->dataInBuffer = 0;
    }

    // 读取新数据
    size_t freeSpace = ctx->bufferSize - ctx->dataInBuffer;
    if (freeSpace == 0) {
        ALOGW("Buffer full, cannot read more data");
        return true;  // 缓冲区已满，不算错误
    }

    size_t bytesRead = fread(ctx->readBuffer.data() + ctx->dataInBuffer, 1, freeSpace, ctx->file);

    if (bytesRead == 0) {
        // 到达文件末尾，重新打开文件
        if (feof(ctx->file)) {
            ALOGI("EOF reached, reopening file (loop %d)", ctx->fileLoopCount + 1);
            fclose(ctx->file);
            ctx->file = fopen(ctx->filePath.c_str(), "rb");
            if (ctx->file == NULL) {
                ALOGE("Failed to reopen file");
                ctx->hasError = true;
                return false;
            }
            ctx->fileLoopCount++;

            // 重新读取
            bytesRead = fread(ctx->readBuffer.data() + ctx->dataInBuffer, 1, freeSpace, ctx->file);
            if (bytesRead == 0) {
                ALOGE("Failed to read after reopen");
                ctx->hasError = true;
                return false;
            }
        } else {
            ALOGE("File read error");
            ctx->hasError = true;
            return false;
        }
    }

    ctx->dataInBuffer += bytesRead;
    return true;
}

// 解析下一个 NALU
static bool parse_next_nalu(FileParserContext *ctx, NaluUnit *outNalu) {
    if (ctx->hasError) {
        return false;
    }

    // 确保缓冲区有足够数据
    while (ctx->dataInBuffer - ctx->bufferPos < 6) {
        if (!refill_buffer(ctx)) {
            return false;
        }
        if (ctx->dataInBuffer - ctx->bufferPos < 6 && feof(ctx->file)) {
            // 文件末尾，无法继续
            return false;
        }
    }

    // 查找第一个 start code
    ssize_t start1 = find_start_code(ctx->readBuffer.data(), ctx->dataInBuffer, ctx->bufferPos);
    if (start1 < 0) {
        // 未找到，需要更多数据
        if (!refill_buffer(ctx)) {
            return false;
        }
        start1 = find_start_code(ctx->readBuffer.data(), ctx->dataInBuffer, ctx->bufferPos);
        if (start1 < 0) {
            ALOGW("No start code found, skipping data");
            ctx->bufferPos = ctx->dataInBuffer > 4 ? ctx->dataInBuffer - 4 : 0;
            return false;
        }
    }

    int startCodeLen = get_start_code_length(ctx->readBuffer.data(), start1);

    // 查找下一个 start code (确定当前 NALU 边界)
    ssize_t start2 = find_start_code(ctx->readBuffer.data(), ctx->dataInBuffer,
                                      start1 + startCodeLen);

    size_t naluEnd;
    if (start2 >= 0) {
        naluEnd = start2;
    } else {
        // 未找到下一个 start code，需要更多数据
        if (!refill_buffer(ctx)) {
            // 文件可能以最后一个 NALU 结束
            naluEnd = ctx->dataInBuffer;
        } else {
            start2 = find_start_code(ctx->readBuffer.data(), ctx->dataInBuffer,
                                    start1 + startCodeLen);
            naluEnd = (start2 >= 0) ? start2 : ctx->dataInBuffer;
        }
    }

    // 提取 NALU 数据 (包含 start code)
    size_t naluSize = naluEnd - start1;
    outNalu->data.assign(ctx->readBuffer.data() + start1,
                        ctx->readBuffer.data() + naluEnd);

    // 解析 NALU 类型
    const uint8_t *naluHeader = ctx->readBuffer.data() + start1 + startCodeLen;
    int nalRefIdc = 0;
    parse_nalu_type(naluHeader, ctx->isHevc, &outNalu->nalUnitType, &nalRefIdc);
    outNalu->isConfig = is_config_nalu(outNalu->nalUnitType, ctx->isHevc);
    outNalu->presentationTimeUs = ctx->totalFramesRead * 33333;  // 假设 30fps

    // 更新缓冲区位置
    ctx->bufferPos = naluEnd;

    // 缓存配置数据
    if (outNalu->isConfig) {
        if (ctx->isHevc) {
            if (outNalu->nalUnitType == HEVC_NALU_TYPE_VPS) ctx->hasVps = true;
            if (outNalu->nalUnitType == HEVC_NALU_TYPE_SPS) ctx->hasSps = true;
            if (outNalu->nalUnitType == HEVC_NALU_TYPE_PPS) ctx->hasPps = true;
        } else {
            if (outNalu->nalUnitType == NALU_TYPE_SPS) ctx->hasSps = true;
            if (outNalu->nalUnitType == NALU_TYPE_PPS) ctx->hasPps = true;
        }

        // 检查是否已缓存相同类型的配置
        bool alreadyCached = false;
        for (const auto &cached : ctx->configNalus) {
            if (cached.nalUnitType == outNalu->nalUnitType) {
                alreadyCached = true;
                // 更新为最新的配置数据
                const_cast<NaluUnit&>(cached).data = outNalu->data;
                break;
            }
        }

        if (!alreadyCached) {
            ctx->configNalus.push_back(*outNalu);
            ALOGI("Cached config NALU: type=%d, size=%zu",
                  outNalu->nalUnitType, outNalu->data.size());
        }
    } else {
        ctx->totalFramesRead++;
    }

    return true;
}

// 获取配置数据 (VPS/SPS/PPS)
static void get_config_nalus(FileParserContext *ctx, std::vector<NaluUnit> *outConfigs) {
    *outConfigs = ctx->configNalus;
}

// 检查是否已收集到必要配置
static bool has_required_config(FileParserContext *ctx) {
    if (ctx->isHevc) {
        return ctx->hasVps && ctx->hasSps && ctx->hasPps;
    } else {
        return ctx->hasSps && ctx->hasPps;
    }
}

// 预扫描文件获取配置数据
static bool prescan_for_config(FileParserContext *ctx) {
    int scanCount = 0;
    int maxScan = 1000;  // 最多扫描 1000 个 NALU

    while (!has_required_config(ctx) && scanCount < maxScan) {
        NaluUnit nalu;
        if (!parse_next_nalu(ctx, &nalu)) {
            break;
        }
        scanCount++;

        if (has_required_config(ctx)) {
            ALOGI("Config NALUs found after scanning %d NALUs", scanCount);
            return true;
        }
    }

    if (!has_required_config(ctx)) {
        ALOGW("Required config NALUs not found after scanning %d NALUs", scanCount);
    }
    return has_required_config(ctx);
}

// 单次解码器测试

// ============================================================================
// 输入线程函数 - 负责向解码器提交帧数据
// ============================================================================
static void* input_thread_func(void* arg) {
    DecoderContext* ctx = (DecoderContext*)arg;
    AMediaCodec* codec = ctx->codec;
    TestParams* params = ctx->params;
    int maxFrames = 10;  // 每次测试周期解码 10 帧

    ALOGI("[Input Thread] Starting, target frames: %d, source: %s",
          maxFrames, ctx->useFileSource ? "FILE" : "SYNTHETIC");

    for (int i = 0; i < maxFrames && g_running && !ctx->hasError; i++) {
        // 获取输入缓冲区
        ALOGD(">>> [Input Thread] AMediaCodec_dequeueInputBuffer() - 可能阻塞的调用");
        ssize_t index = AMediaCodec_dequeueInputBuffer(codec, 5000000); // 5 秒超时
        ALOGD("<<< [Input Thread] AMediaCodec_dequeueInputBuffer() - 调用完成，index=%zd", index);
        if (index >= 0) {
            size_t bufferSize = 0;
            uint8_t* buffer = AMediaCodec_getInputBuffer(codec, (size_t)index, &bufferSize);
            if (buffer == NULL) {
                ALOGE("[Input Thread] Failed to get input buffer at index %zd", index);
                ctx->hasError = true;
                break;
            }

            // 使用缓冲区最大容量作为输入，函数返回实际帧大小
            int64_t presentationTimeUs = ctx->framesSubmitted * 1000000 / params->fps;
            size_t actualSize = 0;

            if (ctx->useFileSource && ctx->fileParser != NULL) {
                // ========== 文件数据源 ==========
                NaluUnit nalu;
                int retryCount = 0;
                while (retryCount < 10) {
                    if (parse_next_nalu(ctx->fileParser, &nalu)) {
                        // 跳过配置数据（已在 test_decoder_cycle 中发送）
                        if (nalu.isConfig) {
                            ALOGD("[Input Thread] Skipping config NALU in file mode: type=%d", nalu.nalUnitType);
                            retryCount++;
                            continue;
                        }

                        if (nalu.data.size() <= bufferSize) {
                            memcpy(buffer, nalu.data.data(), nalu.data.size());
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
                    // 文件读取失败，使用模拟数据作为后备
                    ALOGW("[Input Thread] File read failed, falling back to synthetic data");
                    actualSize = create_test_frame(params->mimeType, buffer, bufferSize,
                                                  ctx->framesSubmitted, FRAME_TYPE_IDR,
                                                  params->width, params->height);
                }
            } else {
                // ========== 模拟数据源（原有逻辑）==========
                actualSize = create_test_frame(params->mimeType, buffer, bufferSize,
                                              ctx->framesSubmitted, FRAME_TYPE_IDR,
                                              params->width, params->height);
            }

            ALOGD(">>> [Input Thread] AMediaCodec_queueInputBuffer() - 可能阻塞的调用");
            media_status_t err = AMediaCodec_queueInputBuffer(codec, (size_t)index, 0, actualSize,
                                                              presentationTimeUs, 0);
            ALOGD("<<< [Input Thread] AMediaCodec_queueInputBuffer() - 调用完成，status=%d", err);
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
            usleep(10000);  // 10ms 后重试
            i--;  // 重试当前帧
        } else {
            ALOGE("[Input Thread] Dequeue input buffer failed: %zd", index);
            ctx->hasError = true;
            break;
        }
    }

    // 发送 EOS
    if (!ctx->hasError && g_running) {
        ssize_t index = AMediaCodec_dequeueInputBuffer(codec, 1000000);  // 1 秒超时
        if (index >= 0) {
            AMediaCodec_queueInputBuffer(codec, (size_t)index, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
            ALOGI("[Input Thread] EOS sent");
        }
    }

    ctx->inputDone = true;
    ALOGI("[Input Thread] Finished, submitted %d frames", ctx->framesSubmitted.load());
    return NULL;
}

// ============================================================================
// 输出线程函数 - 负责从解码器获取输出帧
// ============================================================================
static void* output_thread_func(void* arg) {
    DecoderContext* ctx = (DecoderContext*)arg;
    AMediaCodec* codec = ctx->codec;

    ALOGI("[Output Thread] Starting");

    while (g_running && !ctx->hasError) {
        AMediaCodecBufferInfo info;
        ALOGD(">>> [Output Thread] AMediaCodec_dequeueOutputBuffer() - 可能阻塞的调用");
        ssize_t outIndex = AMediaCodec_dequeueOutputBuffer(codec, &info, 500000);  // 500ms 超时
        ALOGD("<<< [Output Thread] AMediaCodec_dequeueOutputBuffer() - 调用完成，index=%zd", outIndex);

        if (outIndex >= 0) {
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                ALOGI("[Output Thread] Received EOS");
                ALOGD(">>> [Output Thread] AMediaCodec_releaseOutputBuffer() - 可能阻塞的调用");
                AMediaCodec_releaseOutputBuffer(codec, (size_t)outIndex, false);
                ALOGD("<<< [Output Thread] AMediaCodec_releaseOutputBuffer() - 调用完成");
                break;
            }

            ctx->framesReceived++;
            ALOGI("[Output Thread] Frame %d received, size: %d, pts: %lld",
                  ctx->framesReceived.load(), info.size, (long long)info.presentationTimeUs);

            // 释放输出缓冲区
            ALOGD(">>> [Output Thread] AMediaCodec_releaseOutputBuffer() - 可能阻塞的调用");
            AMediaCodec_releaseOutputBuffer(codec, (size_t)outIndex, false);
            ALOGD("<<< [Output Thread] AMediaCodec_releaseOutputBuffer() - 调用完成");

        } else if (outIndex == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            ALOGI("[Output Thread] Output format changed");

        } else if (outIndex == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            ALOGI("[Output Thread] Output buffers changed");

        } else if (outIndex == -EAGAIN || outIndex == -ETIMEDOUT) {
            // 暂时无输出，检查是否输入已完成
            if (ctx->inputDone) {
                // 输入已完成，再等待一段时间后退出
                int waitCount = 0;
                while (waitCount < 20 && g_running) {  // 最多等待 10 秒
                    ALOGD(">>> [Output Thread] AMediaCodec_dequeueOutputBuffer() (late) - 可能阻塞的调用");
                    outIndex = AMediaCodec_dequeueOutputBuffer(codec, &info, 500000);
                    ALOGD("<<< [Output Thread] AMediaCodec_dequeueOutputBuffer() (late) - 调用完成，index=%zd", outIndex);
                    if (outIndex >= 0) {
                        if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                            ALOGI("[Output Thread] Received EOS (late)");
                            ALOGD(">>> [Output Thread] AMediaCodec_releaseOutputBuffer() (late) - 可能阻塞的调用");
                            AMediaCodec_releaseOutputBuffer(codec, (size_t)outIndex, false);
                            ALOGD("<<< [Output Thread] AMediaCodec_releaseOutputBuffer() (late) - 调用完成");
                            break;
                        }
                        ctx->framesReceived++;
                        ALOGD(">>> [Output Thread] AMediaCodec_releaseOutputBuffer() (late) - 可能阻塞的调用");
                        AMediaCodec_releaseOutputBuffer(codec, (size_t)outIndex, false);
                        ALOGD("<<< [Output Thread] AMediaCodec_releaseOutputBuffer() (late) - 调用完成");
                    } else if (outIndex == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                        ALOGI("[Output Thread] Output format changed (late)");
                    } else {
                        waitCount++;
                    }
                }
                break;
            }
            // 否则继续等待

        } else {
            ALOGE("[Output Thread] Dequeue output buffer failed: %zd", outIndex);
            // 解码错误不中断，继续尝试获取输出
        }
    }

    ctx->outputDone = true;
    ALOGI("[Output Thread] Finished, received %d frames", ctx->framesReceived.load());
    return NULL;
}

// ============================================================================
// 单次解码器测试（使用双线程模式）
// ============================================================================
static bool test_decoder_cycle(TestParams *params, int cycleNum, int *elapsedMs,
                               FileParserContext *fileParser, bool useFileSource) {
    int64_t startTime = get_time_ms();
    AMediaCodec *codec = NULL;
    AMediaFormat *format = NULL;
    media_status_t err;

    ALOGI("========== Cycle %d ==========", cycleNum);
    ALOGI("Codec: %s, Size: %dx%d, Iteration: %d/%d, Source: %s",
          params->mimeType, params->width, params->height,
          cycleNum, params->testIterations,
          useFileSource ? "FILE" : "SYNTHETIC");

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
    ALOGD(">>> AMediaCodec_start() - 可能阻塞的调用");
    err = AMediaCodec_start(codec);
    ALOGD("<<< AMediaCodec_start() - 调用完成，status=%d", err);
    if (err != AMEDIA_OK) {
        ALOGE("Failed to start codec: %d", err);
        ALOGD(">>> AMediaCodec_delete() - 可能阻塞的调用");
        AMediaCodec_delete(codec);
        ALOGD("<<< AMediaCodec_delete() - 调用完成");
        return false;
    }

    ALOGI("Codec started successfully");

    // 4. 先发送配置数据 (VPS/SPS/PPS)
    ALOGI("[4] Sending configuration data");

    if (useFileSource && fileParser != NULL) {
        // ========== 文件模式：使用文件中的配置数据 ==========
        ALOGI("Using config NALUs from file");
        std::vector<NaluUnit> configNalus;
        get_config_nalus(fileParser, &configNalus);

        for (const auto &nalu : configNalus) {
            ssize_t idx = AMediaCodec_dequeueInputBuffer(codec, 5000000);
            if (idx >= 0) {
                size_t bufSize = 0;
                uint8_t *buf = AMediaCodec_getInputBuffer(codec, (size_t)idx, &bufSize);
                if (buf != NULL && nalu.data.size() <= bufSize) {
                    memcpy(buf, nalu.data.data(), nalu.data.size());
                    AMediaCodec_queueInputBuffer(codec, (size_t)idx, 0,
                                                nalu.data.size(), 0, 0);
                    ALOGI("File config NALU sent: type=%d, size=%zu",
                          nalu.nalUnitType, nalu.data.size());
                } else {
                    ALOGW("Failed to send config NALU: type=%d, size=%zu, bufSize=%zu",
                          nalu.nalUnitType, nalu.data.size(), bufSize);
                }
            }
        }
    } else {
        // ========== 模拟模式：使用生成的配置数据 ==========
        // 发送 VPS (仅 H.265)
        if (params->mimeType != NULL && strcmp(params->mimeType, "video/hevc") == 0) {
            ssize_t vpsIndex = AMediaCodec_dequeueInputBuffer(codec, 5000000);
            if (vpsIndex >= 0) {
                size_t bufferSize = 0;
                uint8_t *buffer = AMediaCodec_getInputBuffer(codec, (size_t)vpsIndex, &bufferSize);
                if (buffer != NULL) {
                    size_t actualSize = create_test_frame(params->mimeType, buffer, bufferSize, 0, FRAME_TYPE_VPS);
                    AMediaCodec_queueInputBuffer(codec, (size_t)vpsIndex, 0, actualSize, 0, 0);
                    ALOGI("VPS data sent, size: %zu", actualSize);
                }
            }
        }

        // 发送 SPS
        ssize_t spsIndex = AMediaCodec_dequeueInputBuffer(codec, 5000000);
        if (spsIndex >= 0) {
            size_t bufferSize = 0;
            uint8_t *buffer = AMediaCodec_getInputBuffer(codec, (size_t)spsIndex, &bufferSize);
            if (buffer != NULL) {
                size_t actualSize = create_test_frame(params->mimeType, buffer, bufferSize, 0, FRAME_TYPE_SPS,
                                 params->width, params->height);
                AMediaCodec_queueInputBuffer(codec, (size_t)spsIndex, 0, actualSize, 0, 0);
                ALOGI("SPS data sent, size: %zu", actualSize);
            }
        }

        // 发送 PPS
        ssize_t ppsIndex = AMediaCodec_dequeueInputBuffer(codec, 5000000);
        if (ppsIndex >= 0) {
            size_t bufferSize = 0;
            uint8_t *buffer = AMediaCodec_getInputBuffer(codec, (size_t)ppsIndex, &bufferSize);
            if (buffer != NULL) {
                size_t actualSize = create_test_frame(params->mimeType, buffer, bufferSize, 0, FRAME_TYPE_PPS,
                                 params->width, params->height);
                AMediaCodec_queueInputBuffer(codec, (size_t)ppsIndex, 0, actualSize, 0, 0);
                ALOGI("PPS data sent, size: %zu", actualSize);
            }
        }
    }

    // 5. 创建解码器上下文并启动双线程模式
    ALOGI("[5] Starting dual-thread decoding mode");

    DecoderContext ctx;
    ctx.codec = codec;
    ctx.params = params;
    ctx.fileParser = fileParser;      // 新增
    ctx.useFileSource = useFileSource; // 新增
    ctx.inputDone = false;
    ctx.outputDone = false;
    ctx.framesSubmitted = 0;
    ctx.framesReceived = 0;
    ctx.hasError = false;

    // 创建输入输出线程
    pthread_t inputThread, outputThread;
    int inputRet = pthread_create(&inputThread, NULL, input_thread_func, &ctx);
    int outputRet = pthread_create(&outputThread, NULL, output_thread_func, &ctx);

    if (inputRet != 0 || outputRet != 0) {
        ALOGE("Failed to create threads: input=%d, output=%d", inputRet, outputRet);
        ctx.hasError = true;
    }

    // 等待线程完成
    if (inputRet == 0) {
        pthread_join(inputThread, NULL);
    }
    if (outputRet == 0) {
        pthread_join(outputThread, NULL);
    }

    ALOGI("Decoding completed: submitted=%d, received=%d",
          ctx.framesSubmitted.load(), ctx.framesReceived.load());

    // 6. 停止解码器
    ALOGI("[6] Stopping decoder");
    ALOGD(">>> AMediaCodec_stop() - 可能阻塞的调用");
    err = AMediaCodec_stop(codec);
    ALOGD("<<< AMediaCodec_stop() - 调用完成，status=%d", err);
    if (err != AMEDIA_OK) {
        ALOGE("Failed to stop codec: %d", err);
    }

    ALOGI("Codec stopped");

    // 7. 释放解码器
    ALOGI("[7] Releasing decoder");
    ALOGD(">>> AMediaCodec_delete() - 可能阻塞的调用");
    err = AMediaCodec_delete(codec);
    ALOGD("<<< AMediaCodec_delete() - 调用完成，status=%d", err);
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

// 压力测试线程函数
static void *stress_test_thread(void *arg) {
    ThreadParams *threadParams = (ThreadParams *)arg;
    TestParams *params = &threadParams->params;

    ALOGI("Thread %d started", threadParams->threadId);

    // 判断是否使用文件数据源
    bool useFileSource = (params->inputFile != NULL);
    FileParserContext threadParser;
    FileParserContext *fileParser = NULL;

    if (useFileSource) {
        // 根据 MIME 类型判断是否 HEVC
        bool isHevc = (params->mimeType != NULL &&
                      strcmp(params->mimeType, "video/hevc") == 0);

        // 初始化文件解析器（每个线程独立）
        if (!file_parser_init(&threadParser, params->inputFile, isHevc)) {
            ALOGE("Thread %d: Failed to init file parser, falling back to synthetic data",
                  threadParams->threadId);
            useFileSource = false;
        } else {
            fileParser = &threadParser;

            // 预扫描获取配置数据
            if (!prescan_for_config(&threadParser)) {
                ALOGW("Thread %d: Required config NALUs not found in file", threadParams->threadId);
            }

            ALOGI("Thread %d: File parser initialized, isHevc=%d", threadParams->threadId, isHevc);
        }
    }

    for (int i = 0; i < params->testIterations && g_running; i++) {
        int elapsedMs = 0;

        // 文件模式：每个周期从头重新读取
        if (useFileSource && fileParser != NULL) {
            file_parser_reset(fileParser);
        }

        bool success = test_decoder_cycle(params, i, &elapsedMs, fileParser, useFileSource);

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

    // 清理文件解析器
    if (useFileSource && fileParser != NULL) {
        file_parser_close(fileParser);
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
    printf("  -i <iterations> Test iterations (default: 100)\n");
    printf("  -t <threads>    Number of threads (default: 1)\n");
    printf("  -d <delay>      Delay between cycles in ms (default: 10)\n");
    printf("  -v <level>      Verbosity level (0-2, default: 1)\n");
    printf("  -f <file>       Input H264/H265 Annex-B raw stream file\n");
    printf("\nExamples:\n");
    printf("  # Use real H.264 stream file\n");
    printf("  %s -f /sdcard/test.h264 -c video/avc -i 50\n", prog);
    printf("\n  # Use real H.265 stream file with multi-thread\n");
    printf("  %s -f /sdcard/test.h265 -c video/hevc -t 2 -i 100\n", prog);
    printf("\n  # Synthetic data test (no file)\n");
    printf("  %s -c video/avc -i 100\n", prog);
    printf("\n  # Multi-thread stress test\n");
    printf("  %s -c video/avc -i 200 -t 3 -d 5\n", prog);
    printf("\n");
}

int main(int argc, char *argv[]) {
    TestParams params;
    memset(&params, 0, sizeof(params));

    // 默认参数
    params.mimeType = "video/avc";
    params.width = 1920;
    params.height = 1080;
    params.fps = 30;
    params.testIterations = 100;
    params.releaseDelayMs = 10;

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
            case 'f':
                params.inputFile = optarg;
                break;
            default:
                print_usage(argv[0]);
                return 1;
        }
    }

    // 注册信号处理
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    ALOGI("========== Decoder Stress Test Started ==========");
    ALOGI("Codec: %s", params.mimeType);
    ALOGI("Resolution: %dx%d", params.width, params.height);
    ALOGI("Iterations: %d", params.testIterations);
    ALOGI("Threads: %d", numThreads);
    ALOGI("Delay: %d ms", params.releaseDelayMs);
    if (params.inputFile != NULL) {
        ALOGI("Input File: %s", params.inputFile);
    }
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
}
