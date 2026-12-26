#pragma once

#include "media/types.hpp"

#include <string>

namespace test_util {

    // Minimal pure-C++ baseline grayscale JPEG encoder for Qt-free preview
    // integration tests (produces standard JFIF baseline JPEG decodable by
    // driscord::media::decode_image_sandboxed).
    [[nodiscard]] std::string encode_test_jpeg(const driscord::media::BgraVideoFrameView& frame);

} // namespace test_util
