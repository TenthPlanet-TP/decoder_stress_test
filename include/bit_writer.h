/*
 * BitWriter - 位写入器
 * 支持位级数据写入和 Exp-Golomb 编码
 */

#ifndef DECODER_STRESS_TEST_BIT_WRITER_H_
#define DECODER_STRESS_TEST_BIT_WRITER_H_

#include <vector>
#include <cstdint>

namespace decoder_stress_test {

class BitWriter {
public:
    BitWriter() = default;
    ~BitWriter() = default;

    // 禁止拷贝
    BitWriter(const BitWriter&) = delete;
    BitWriter& operator=(const BitWriter&) = delete;

    // 写入单个位
    void writeBit(int bit);

    // 写入多位
    void writeBits(uint32_t value, int numBits);

    // 无符号 Exp-Golomb 编码 ue(v)
    void writeUE(uint32_t value);

    // 有符号 Exp-Golomb 编码 se(v)
    void writeSE(int value);

    // 字节对齐
    void byteAlign();

    // 追加单字节
    void appendByte(uint8_t byte);

    // 追加多字节
    void appendBytes(const uint8_t* data, size_t len);

    // 获取当前数据大小
    size_t size() const;

    // 获取数据并完成字节对齐
    std::vector<uint8_t> getData();

    // 清空缓冲区
    void clear();

private:
    std::vector<uint8_t> buffer_;
    uint32_t currentByte_ = 0;
    int bitPosition_ = 7;  // 从最高位开始
};

}  // namespace decoder_stress_test

#endif  // DECODER_STRESS_TEST_BIT_WRITER_H_
