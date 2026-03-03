/*
 * NALU Generator
 * H.264/H.265 测试帧数据生成器接口
 */

#ifndef DECODER_STRESS_TEST_NALU_GENERATOR_H_
#define DECODER_STRESS_TEST_NALU_GENERATOR_H_

#include "nalu_types.h"
#include <vector>
#include <cstdint>
#include <cstring>

namespace decoder_stress_test {

// ============================================================================
// H.264 生成函数
// ============================================================================

// 生成 H.264 SPS (Sequence Parameter Set)
std::vector<uint8_t> generateSpsH264(int width, int height);

// 生成 H.264 PPS (Picture Parameter Set)
std::vector<uint8_t> generatePpsH264();

// 生成 H.264 IDR Slice (使用 I_PCM 模式)
std::vector<uint8_t> generateIdrSliceH264(int width, int height, int frameNum, int idrPicId);

// 写入 H.264 NALU 到缓冲区
size_t writeNaluH264ToBuffer(uint8_t* data, size_t maxSize,
                              const std::vector<uint8_t>& naluData, int nalUnitType);

// 创建完整的 H.264 测试帧
size_t createTestFrameH264(uint8_t* data, size_t size, int frameNum,
                            FrameType frameType, int width, int height);

// ============================================================================
// H.265 生成函数
// ============================================================================

// 生成 H.265 VPS (Video Parameter Set)
std::vector<uint8_t> generateVpsHevc();

// 生成 H.265 SPS (Sequence Parameter Set)
std::vector<uint8_t> generateSpsHevc(int width, int height);

// 生成 H.265 PPS (Picture Parameter Set)
std::vector<uint8_t> generatePpsHevc();

// 生成 H.265 IDR Slice
std::vector<uint8_t> generateIdrSliceHevc(int width, int height, int frameNum);

// 写入 H.265 NALU 到缓冲区
size_t writeNaluHevcToBuffer(uint8_t* data, size_t maxSize,
                              const std::vector<uint8_t>& naluData, int nalUnitType);

// 创建完整的 H.265 测试帧
size_t createTestFrameHevc(uint8_t* data, size_t size, int frameNum,
                            FrameType frameType, int width, int height);

// ============================================================================
// 统一接口
// ============================================================================

// 创建测试帧（自动根据 mimeType 选择编码格式）
size_t createTestFrame(const char* mimeType, uint8_t* data, size_t size,
                        int frameNum, FrameType frameType, int width, int height);

}  // namespace decoder_stress_test

#endif  // DECODER_STRESS_TEST_NALU_GENERATOR_H_
