#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace driscord::media::detail {

    inline constexpr int kCodecProbeSchemaVersion = 1;

    struct CodecProbeEncoderEntry {
        std::string id;
        std::string name;
        bool available = true;
        std::string reason;
    };

    struct CodecProbeDecodeEntry {
        bool av1 = false;
        bool h264 = false;
    };

    struct CodecProbeReport {
        int schema_version = kCodecProbeSchemaVersion;
        bool h264_enabled = true;
        int64_t adapter_luid = 0;
        bool has_encoders = false;
        std::vector<CodecProbeEncoderEntry> encoders;
        bool has_decode_support = false;
        CodecProbeDecodeEntry decode_support;
    };

} // namespace driscord::media::detail
