#include "media/video/codecs/codec_probe_types.hpp"

#include <hwvideo/decoder.hpp>
#include <hwvideo/device_discovery.hpp>
#include <hwvideo/log.hpp>
#include <hwvideo/nvenc_api.hpp>
#include <rfl/json.hpp>

#include <charconv>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

namespace {
    using driscord::media::detail::CodecProbeDecodeEntry;
    using driscord::media::detail::CodecProbeEncoderEntry;
    using driscord::media::detail::CodecProbeReport;
    using driscord::media::detail::kCodecProbeSchemaVersion;

    bool parse_int64(std::string_view text, int64_t& value) {
        if (text.empty())
            return false;
        const auto* begin = text.data();
        const auto* end = text.data() + text.size();
        const auto [ptr, ec] = std::from_chars(begin, end, value);
        return ec == std::errc{} && ptr == end;
    }
} // namespace

int main(int argc, char** argv) {
    bool h264_enabled = true;
    int64_t adapter_luid = 0;
    bool probe_encoders = true;
    bool probe_decode = true;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--version") {
            std::cout << kCodecProbeSchemaVersion << '\n';
            return 0;
        }
        if (arg == "--h264") {
            h264_enabled = true;
        } else if (arg == "--no-h264") {
            h264_enabled = false;
        } else if (arg == "--probe-encoders") {
            probe_encoders = true;
        } else if (arg == "--no-probe-encoders") {
            probe_encoders = false;
        } else if (arg == "--probe-decode") {
            probe_decode = true;
        } else if (arg == "--no-probe-decode") {
            probe_decode = false;
        } else if (arg == "--adapter-luid") {
            if (i + 1 >= argc || !parse_int64(argv[++i], adapter_luid)) {
                std::cerr << "Invalid --adapter-luid argument\n";
                return 2;
            }
        } else {
            std::cerr << "Unknown argument: " << arg << '\n';
            return 2;
        }
    }

    // Keep stdout strictly reserved for the versioned JSON report.
    ::hwvideo::set_log_sink([](::hwvideo::LogLevel level, std::string_view message) {
        if (level == ::hwvideo::LogLevel::Debug)
            return;
        std::cerr << message << '\n';
    });

    CodecProbeReport report;
    report.schema_version = kCodecProbeSchemaVersion;
    report.h264_enabled = h264_enabled;
    report.adapter_luid = adapter_luid;

    if (probe_encoders) {
        const auto encoders = ::hwvideo::discover_encoders([] { return ::hwvideo::load_nvenc_api(); }, h264_enabled);
        report.has_encoders = true;
        report.encoders.reserve(encoders.size());
        for (const auto& info : encoders) {
            report.encoders.push_back(CodecProbeEncoderEntry{
                .id = info.id,
                .name = info.name,
                .available = info.available,
                .reason = info.reason,
            });
        }
    }

    if (probe_decode) {
        const auto support = ::hwvideo::hardware_decode_support(adapter_luid);
        report.has_decode_support = true;
        report.decode_support = CodecProbeDecodeEntry{
            .av1 = support.av1,
            .h264 = support.h264,
        };
    }

    std::cout << rfl::json::write(report) << '\n';
    std::cout.flush();
    return std::cout.good() ? 0 : 1;
}
