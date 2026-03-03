/*
 * H.264 NALU Generator Implementation
 */

#include "nalu_generator.h"
#include "bit_writer.h"
#include <algorithm>

namespace decoder_stress_test {

// ============================================================================
// H.264 SPS 生成
// ============================================================================
std::vector<uint8_t> generateSpsH264(int width, int height) {
    BitWriter bw;

    // profile_idc = 100 (High Profile) - 更好的兼容性
    bw.writeBits(100, 8);
    // constraint_set flags - High Profile 的约束标志
    bw.writeBits(0x00, 8);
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

// ============================================================================
// H.264 PPS 生成
// ============================================================================
std::vector<uint8_t> generatePpsH264() {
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

// ============================================================================
// H.264 IDR Slice 生成 (使用 I_PCM 模式)
// ============================================================================
std::vector<uint8_t> generateIdrSliceH264(int width, int height, int frameNum, int idrPicId) {
    BitWriter bw;

    // Slice header
    // first_mb_in_slice = 0
    bw.writeUE(0);

    // slice_type = 2 (I slice - 标准 I 帧)
    bw.writeUE(2);

    // pic_parameter_set_id = 0
    bw.writeUE(0);

    // frame_num (根据 log2_max_frame_num_minus4=0，使用 4 位)
    bw.writeBits(frameNum & 0x0F, 4);

    // idr_pic_id
    bw.writeUE(idrPicId);

    // dec_ref_pic_marking
    // 对于 IDR 帧，需要 no_output_of_prior_pics_flag 和 long_term_reference_flag
    bw.writeBit(0);  // no_output_of_prior_pics_flag = 0
    bw.writeBit(0);  // long_term_reference_flag = 0

    // slice_qp_delta = 0 (QP = pic_init_qp_minus26 + 26 = 26)
    bw.writeSE(0);

    // deblocking_filter_control: disable_deblocking_filter_idc = 1 (禁用)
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

// ============================================================================
// 写入 H.264 NALU 到缓冲区
// ============================================================================
size_t writeNaluH264ToBuffer(uint8_t* data, size_t maxSize,
                              const std::vector<uint8_t>& naluData, int nalUnitType) {
    size_t totalSize = 4 + 1 + naluData.size();  // start code + NALU header + RBSP

    if (totalSize > maxSize) {
        totalSize = maxSize;
    }

    size_t offset = 0;

    // Start code: 0x00 0x00 0x00 0x01
    data[offset++] = 0x00;
    data[offset++] = 0x00;
    data[offset++] = 0x00;
    data[offset++] = 0x01;

    // NALU header: forbidden_zero_bit(1) + nal_ref_idc(2) + nal_unit_type(5)
    int nalRefIdc = (nalUnitType == NALU_TYPE_SPS ||
                     nalUnitType == NALU_TYPE_PPS ||
                     nalUnitType == NALU_TYPE_IDR) ? 3 : 0;
    data[offset++] = static_cast<uint8_t>((nalRefIdc << 5) | nalUnitType);

    // RBSP 数据
    size_t copyLen = std::min(naluData.size(), maxSize - offset);
    std::memcpy(data + offset, naluData.data(), copyLen);

    return totalSize;
}

// ============================================================================
// 创建完整的 H.264 测试帧
// ============================================================================
size_t createTestFrameH264(uint8_t* data, size_t size, int frameNum,
                            FrameType frameType, int width, int height) {
    std::memset(data, 0, size);
    size_t outSize = 0;

    switch (frameType) {
        case FRAME_TYPE_SPS: {
            std::vector<uint8_t> spsData = generateSpsH264(width, height);
            outSize = writeNaluH264ToBuffer(data, size, spsData, NALU_TYPE_SPS);
            break;
        }

        case FRAME_TYPE_PPS: {
            std::vector<uint8_t> ppsData = generatePpsH264();
            outSize = writeNaluH264ToBuffer(data, size, ppsData, NALU_TYPE_PPS);
            break;
        }

        case FRAME_TYPE_IDR:
        case FRAME_TYPE_P:
        default: {
            std::vector<uint8_t> sliceData = generateIdrSliceH264(width, height, frameNum, frameNum);
            outSize = writeNaluH264ToBuffer(data, size, sliceData, NALU_TYPE_IDR);
            break;
        }
    }

    return outSize;
}

}  // namespace decoder_stress_test
