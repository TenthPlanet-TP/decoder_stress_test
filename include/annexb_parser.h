/*
 * Annex B Parser
 * 解析 Annex B 格式的 H.264/H.265 裸流文件
 */

#ifndef DECODER_STRESS_TEST_ANNEXB_PARSER_H_
#define DECODER_STRESS_TEST_ANNEXB_PARSER_H_

#include "nalu_types.h"
#include <vector>
#include <string>
#include <cstdint>
#include <cstdio>

namespace decoder_stress_test {

// ============================================================================
// NALU 单元结构
// ============================================================================
struct NaluUnit {
    std::vector<uint8_t> data;    // 完整 NALU 数据（含 start code）
    int nalUnitType = 0;          // NALU 类型
    bool isConfig = false;        // 是否为配置数据 (SPS/PPS/VPS)
    int64_t presentationTimeUs = 0; // 显示时间戳
};

// ============================================================================
// 文件解析器类
// ============================================================================
class AnnexBParser {
public:
    AnnexBParser() = default;
    ~AnnexBParser();

    // 禁止拷贝
    AnnexBParser(const AnnexBParser&) = delete;
    AnnexBParser& operator=(const AnnexBParser&) = delete;

    // 初始化解析器
    bool init(const char* filePath, bool isHevc);

    // 关闭解析器
    void close();

    // 重置到文件开头
    bool reset();

    // 解析下一个 NALU
    bool parseNextNalu(NaluUnit* outNalu);

    // 获取缓存的配置数据
    const std::vector<NaluUnit>& getConfigNalus() const { return configNalus_; }

    // 检查是否已收集到必要配置
    bool hasRequiredConfig() const;

    // 预扫描获取配置数据
    bool prescanForConfig(int maxScan = 1000);

    // 获取统计信息
    int getTotalFramesRead() const { return totalFramesRead_; }
    int getFileLoopCount() const { return fileLoopCount_; }
    bool hasError() const { return hasError_; }

private:
    // 从文件读取数据到缓冲区
    bool refillBuffer();

    // 查找 start code
    static ssize_t findStartCode(const uint8_t* data, size_t size, size_t startPos);

    // 获取 start code 长度
    static int getStartCodeLength(const uint8_t* data, size_t pos);

    // 解析 NALU 类型
    static void parseNaluType(const uint8_t* naluHeader, bool isHevc,
                               int* outNalType, int* outNalRefIdc);

private:
    FILE* file_ = nullptr;
    std::string filePath_;
    bool isHevc_ = false;

    std::vector<uint8_t> readBuffer_;
    size_t bufferSize_ = 1024 * 1024;  // 1MB
    size_t bufferPos_ = 0;
    size_t dataInBuffer_ = 0;

    std::vector<NaluUnit> configNalus_;
    bool hasVps_ = false;
    bool hasSps_ = false;
    bool hasPps_ = false;

    int totalFramesRead_ = 0;
    int fileLoopCount_ = 0;
    bool hasError_ = false;
};

}  // namespace decoder_stress_test

#endif  // DECODER_STRESS_TEST_ANNEXB_PARSER_H_
