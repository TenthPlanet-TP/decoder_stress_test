/*
 * BitWriter Implementation
 */

#include "bit_writer.h"

namespace decoder_stress_test {

void BitWriter::writeBit(int bit) {
    if (bit) {
        currentByte_ |= (1 << bitPosition_);
    }
    bitPosition_--;

    if (bitPosition_ < 0) {
        buffer_.push_back(static_cast<uint8_t>(currentByte_));
        currentByte_ = 0;
        bitPosition_ = 7;
    }
}

void BitWriter::writeBits(uint32_t value, int numBits) {
    for (int i = numBits - 1; i >= 0; i--) {
        writeBit((value >> i) & 1);
    }
}

void BitWriter::writeUE(uint32_t value) {
    uint32_t code = value + 1;
    int leadingZeros = 0;

    while ((code >> (leadingZeros + 1)) != 0) {
        leadingZeros++;
    }

    for (int i = 0; i < leadingZeros; i++) {
        writeBit(0);
    }
    writeBits(code, leadingZeros + 1);
}

void BitWriter::writeSE(int value) {
    if (value <= 0) {
        writeUE(static_cast<uint32_t>(-2 * value));
    } else {
        writeUE(static_cast<uint32_t>(2 * value - 1));
    }
}

void BitWriter::byteAlign() {
    if (bitPosition_ != 7) {
        buffer_.push_back(static_cast<uint8_t>(currentByte_));
        currentByte_ = 0;
        bitPosition_ = 7;
    }
}

void BitWriter::appendByte(uint8_t byte) {
    byteAlign();
    buffer_.push_back(byte);
}

void BitWriter::appendBytes(const uint8_t* data, size_t len) {
    byteAlign();
    buffer_.insert(buffer_.end(), data, data + len);
}

size_t BitWriter::size() const {
    return buffer_.size();
}

std::vector<uint8_t> BitWriter::getData() {
    byteAlign();
    return buffer_;
}

void BitWriter::clear() {
    buffer_.clear();
    currentByte_ = 0;
    bitPosition_ = 7;
}

}  // namespace decoder_stress_test
