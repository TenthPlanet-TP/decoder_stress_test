/*
 * Annex B Parser Implementation
 */

#include "annexb_parser.h"
#include <android/log.h>
#include <algorithm>

#define LOG_TAG "AnnexBParser"
#define ALOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define ALOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace decoder_stress_test {

// ============================================================================
// 构造/析构
// ============================================================================
AnnexBParser::~AnnexBParser() {
    close();
}

// ============================================================================
// 初始化
// ============================================================================
bool AnnexBParser::init(const char* filePath, bool isHevc) {
    close();

    file_ = std::fopen(filePath, "rb");
    if (file_ == nullptr) {
        ALOGE("Failed to open file: %s", filePath);
        hasError_ = true;
        return false;
    }

    filePath_ = filePath;
    isHevc_ = isHevc;
    readBuffer_.resize(bufferSize_);
    bufferPos_ = 0;
    dataInBuffer_ = 0;
    hasVps_ = false;
    hasSps_ = false;
    hasPps_ = false;
    totalFramesRead_ = 0;
    fileLoopCount_ = 0;
    hasError_ = false;

    ALOGI("File parser initialized: %s, isHevc=%d", filePath, isHevc);
    return true;
}

// ============================================================================
// 关闭
// ============================================================================
void AnnexBParser::close() {
    if (file_ != nullptr) {
        std::fclose(file_);
        file_ = nullptr;
    }
    readBuffer_.clear();
    configNalus_.clear();
}

// ============================================================================
// 重置
// ============================================================================
bool AnnexBParser::reset() {
    if (file_ == nullptr) {
        return false;
    }

    std::fseek(file_, 0, SEEK_SET);
    bufferPos_ = 0;
    dataInBuffer_ = 0;
    totalFramesRead_ = 0;
    fileLoopCount_++;
    hasError_ = false;

    ALOGI("File parser reset, loop count: %d", fileLoopCount_);
    return true;
}

// ============================================================================
// 查找 start code
// ============================================================================
ssize_t AnnexBParser::findStartCode(const uint8_t* data, size_t size, size_t startPos) {
    for (size_t i = startPos; i + 2 < size; i++) {
        if (data[i] == 0 && data[i + 1] == 0) {
            if (data[i + 2] == 1) {
                return static_cast<ssize_t>(i);  // 3 字节 start code
            }
            if (i + 3 < size && data[i + 2] == 0 && data[i + 3] == 1) {
                return static_cast<ssize_t>(i);  // 4 字节 start code
            }
        }
    }
    return -1;
}

// ============================================================================
// 获取 start code 长度
// ============================================================================
int AnnexBParser::getStartCodeLength(const uint8_t* data, size_t pos) {
    if (pos + 3 < 10000 && data[pos] == 0 && data[pos + 1] == 0 &&
        data[pos + 2] == 0 && data[pos + 3] == 1) {
        return 4;
    }
    return 3;
}

// ============================================================================
// 解析 NALU 类型
// ============================================================================
void AnnexBParser::parseNaluType(const uint8_t* naluHeader, bool isHevc,
                                  int* outNalType, int* outNalRefIdc) {
    if (isHevc) {
        // H.265: NALU header 2 字节
        *outNalType = (naluHeader[0] >> 1) & 0x3F;
        *outNalRefIdc = 0;
    } else {
        // H.264: NALU header 1 字节
        *outNalRefIdc = (naluHeader[0] >> 5) & 0x03;
        *outNalType = naluHeader[0] & 0x1F;
    }
}

// ============================================================================
// 检查是否已收集到必要配置
// ============================================================================
bool AnnexBParser::hasRequiredConfig() const {
    if (isHevc_) {
        return hasVps_ && hasSps_ && hasPps_;
    } else {
        return hasSps_ && hasPps_;
    }
}

// ============================================================================
// 从文件读取数据到缓冲区
// ============================================================================
bool AnnexBParser::refillBuffer() {
    // 移动剩余数据到缓冲区开头
    if (bufferPos_ > 0 && dataInBuffer_ > bufferPos_) {
        size_t remaining = dataInBuffer_ - bufferPos_;
        std::memmove(readBuffer_.data(), readBuffer_.data() + bufferPos_, remaining);
        dataInBuffer_ = remaining;
        bufferPos_ = 0;
    } else if (bufferPos_ >= dataInBuffer_) {
        bufferPos_ = 0;
        dataInBuffer_ = 0;
    }

    // 读取新数据
    size_t freeSpace = bufferSize_ - dataInBuffer_;
    if (freeSpace == 0) {
        ALOGW("Buffer full, cannot read more data");
        return true;
    }

    size_t bytesRead = std::fread(readBuffer_.data() + dataInBuffer_, 1, freeSpace, file_);

    if (bytesRead == 0) {
        if (std::feof(file_)) {
            ALOGI("EOF reached, reopening file (loop %d)", fileLoopCount_ + 1);
            std::fclose(file_);
            file_ = std::fopen(filePath_.c_str(), "rb");
            if (file_ == nullptr) {
                ALOGE("Failed to reopen file");
                hasError_ = true;
                return false;
            }
            fileLoopCount_++;

            bytesRead = std::fread(readBuffer_.data() + dataInBuffer_, 1, freeSpace, file_);
            if (bytesRead == 0) {
                ALOGE("Failed to read after reopen");
                hasError_ = true;
                return false;
            }
        } else {
            ALOGE("File read error");
            hasError_ = true;
            return false;
        }
    }

    dataInBuffer_ += bytesRead;
    return true;
}

// ============================================================================
// 解析下一个 NALU
// ============================================================================
bool AnnexBParser::parseNextNalu(NaluUnit* outNalu) {
    if (hasError_) {
        return false;
    }

    // 确保缓冲区有足够数据
    while (dataInBuffer_ - bufferPos_ < 6) {
        if (!refillBuffer()) {
            return false;
        }
        if (dataInBuffer_ - bufferPos_ < 6 && std::feof(file_)) {
            return false;
        }
    }

    // 查找第一个 start code
    ssize_t start1 = findStartCode(readBuffer_.data(), dataInBuffer_, bufferPos_);
    if (start1 < 0) {
        if (!refillBuffer()) {
            return false;
        }
        start1 = findStartCode(readBuffer_.data(), dataInBuffer_, bufferPos_);
        if (start1 < 0) {
            ALOGW("No start code found, skipping data");
            bufferPos_ = dataInBuffer_ > 4 ? dataInBuffer_ - 4 : 0;
            return false;
        }
    }

    int startCodeLen = getStartCodeLength(readBuffer_.data(), static_cast<size_t>(start1));

    // 查找下一个 start code
    ssize_t start2 = findStartCode(readBuffer_.data(), dataInBuffer_,
                                    static_cast<size_t>(start1 + startCodeLen));

    size_t naluEnd;
    if (start2 >= 0) {
        naluEnd = static_cast<size_t>(start2);
    } else {
        if (!refillBuffer()) {
            naluEnd = dataInBuffer_;
        } else {
            start2 = findStartCode(readBuffer_.data(), dataInBuffer_,
                                    static_cast<size_t>(start1 + startCodeLen));
            naluEnd = (start2 >= 0) ? static_cast<size_t>(start2) : dataInBuffer_;
        }
    }

    // 提取 NALU 数据
    size_t naluSize = naluEnd - static_cast<size_t>(start1);
    outNalu->data.assign(readBuffer_.data() + start1,
                         readBuffer_.data() + naluEnd);

    // 解析 NALU 类型
    const uint8_t* naluHeader = readBuffer_.data() + start1 + startCodeLen;
    int nalRefIdc = 0;
    parseNaluType(naluHeader, isHevc_, &outNalu->nalUnitType, &nalRefIdc);
    outNalu->isConfig = isHevc_ ? isHevcConfigNalu(outNalu->nalUnitType)
                                : isH264ConfigNalu(outNalu->nalUnitType);
    outNalu->presentationTimeUs = totalFramesRead_ * 33333;  // 假设 30fps

    // 更新缓冲区位置
    bufferPos_ = naluEnd;

    // 缓存配置数据
    if (outNalu->isConfig) {
        if (isHevc_) {
            if (outNalu->nalUnitType == HEVC_NALU_TYPE_VPS) hasVps_ = true;
            if (outNalu->nalUnitType == HEVC_NALU_TYPE_SPS) hasSps_ = true;
            if (outNalu->nalUnitType == HEVC_NALU_TYPE_PPS) hasPps_ = true;
        } else {
            if (outNalu->nalUnitType == NALU_TYPE_SPS) hasSps_ = true;
            if (outNalu->nalUnitType == NALU_TYPE_PPS) hasPps_ = true;
        }

        // 检查是否已缓存相同类型的配置
        bool alreadyCached = false;
        for (size_t i = 0; i < configNalus_.size(); i++) {
            if (configNalus_[i].nalUnitType == outNalu->nalUnitType) {
                alreadyCached = true;
                configNalus_[i].data = outNalu->data;
                break;
            }
        }

        if (!alreadyCached) {
            configNalus_.push_back(*outNalu);
            ALOGI("Cached config NALU: type=%d, size=%zu",
                  outNalu->nalUnitType, outNalu->data.size());
        }
    } else {
        totalFramesRead_++;
    }

    return true;
}

// ============================================================================
// 预扫描获取配置数据
// ============================================================================
bool AnnexBParser::prescanForConfig(int maxScan) {
    int scanCount = 0;

    while (!hasRequiredConfig() && scanCount < maxScan) {
        NaluUnit nalu;
        if (!parseNextNalu(&nalu)) {
            break;
        }
        scanCount++;

        if (hasRequiredConfig()) {
            ALOGI("Config NALUs found after scanning %d NALUs", scanCount);
            return true;
        }
    }

    if (!hasRequiredConfig()) {
        ALOGW("Required config NALUs not found after scanning %d NALUs", scanCount);
    }
    return hasRequiredConfig();
}

}  // namespace decoder_stress_test
