/*
 * H.265 (HEVC) NALU Generator Implementation
 */

#include "nalu_generator.h"
#include "bit_writer.h"
#include <algorithm>

namespace decoder_stress_test {

// ============================================================================
// H.265 VPS 生成
// ============================================================================
std::vector<uint8_t> generateVpsHevc() {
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

// ============================================================================
// H.265 SPS 生成
// ============================================================================
std::vector<uint8_t> generateSpsHevc(int width, int height) {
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

// ============================================================================
// H.265 PPS 生成
// ============================================================================
std::vector<uint8_t> generatePpsHevc() {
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

// ============================================================================
// H.265 IDR Slice 生成 (简化版本)
// ============================================================================
std::vector<uint8_t> generateIdrSliceHevc(int width, int height, int frameNum) {
    BitWriter bw;
    (void)frameNum;  // 未使用
    (void)width;     // 未使用
    (void)height;    // 未使用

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
    for (size_t i = 0; i < 1024; i++) {
        bw.writeBits(0, 8);
    }

    return bw.getData();
}

// ============================================================================
// 写入 H.265 NALU 到缓冲区
// ============================================================================
size_t writeNaluHevcToBuffer(uint8_t* data, size_t maxSize,
                              const std::vector<uint8_t>& naluData, int nalUnitType) {
    size_t totalSize = 4 + 2 + naluData.size();  // start code + NALU header (2 bytes) + RBSP

    if (totalSize > maxSize) {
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
    data[offset++] = static_cast<uint8_t>((nalUnitType << 1) | ((layerId >> 5) & 1));
    data[offset++] = static_cast<uint8_t>(((layerId & 0x1F) << 3) | temporalIdPlus1);

    // RBSP 数据
    size_t copyLen = std::min(naluData.size(), maxSize - offset);
    std::memcpy(data + offset, naluData.data(), copyLen);

    return totalSize;
}

// ============================================================================
// 创建完整的 H.265 测试帧
// ============================================================================
size_t createTestFrameHevc(uint8_t* data, size_t size, int frameNum,
                            FrameType frameType, int width, int height) {
    std::memset(data, 0, size);
    size_t outSize = 0;

    switch (frameType) {
        case FRAME_TYPE_VPS: {
            std::vector<uint8_t> vpsData = generateVpsHevc();
            outSize = writeNaluHevcToBuffer(data, size, vpsData, HEVC_NALU_TYPE_VPS);
            break;
        }

        case FRAME_TYPE_SPS: {
            std::vector<uint8_t> spsData = generateSpsHevc(width, height);
            outSize = writeNaluHevcToBuffer(data, size, spsData, HEVC_NALU_TYPE_SPS);
            break;
        }

        case FRAME_TYPE_PPS: {
            std::vector<uint8_t> ppsData = generatePpsHevc();
            outSize = writeNaluHevcToBuffer(data, size, ppsData, HEVC_NALU_TYPE_PPS);
            break;
        }

        case FRAME_TYPE_IDR:
        case FRAME_TYPE_P:
        default: {
            std::vector<uint8_t> sliceData = generateIdrSliceHevc(width, height, frameNum);
            outSize = writeNaluHevcToBuffer(data, size, sliceData, HEVC_NALU_TYPE_IDR);
            break;
        }
    }

    return outSize;
}

}  // namespace decoder_stress_test
