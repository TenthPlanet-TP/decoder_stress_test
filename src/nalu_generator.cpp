/*
 * NALU Generator - Unified Entry Point
 */

#include "nalu_generator.h"
#include <cstring>

namespace decoder_stress_test {

size_t createTestFrame(const char* mimeType, uint8_t* data, size_t size,
                        int frameNum, FrameType frameType, int width, int height) {
    if (mimeType != nullptr && std::strcmp(mimeType, "video/hevc") == 0) {
        return createTestFrameHevc(data, size, frameNum, frameType, width, height);
    } else {
        return createTestFrameH264(data, size, frameNum, frameType, width, height);
    }
}

}  // namespace decoder_stress_test
