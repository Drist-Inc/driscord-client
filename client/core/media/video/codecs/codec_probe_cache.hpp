#pragma once

#include "media/media_config.hpp"
#include "media/types.hpp"
#include "media/video/codecs/codec_probe_types.hpp"

#include <hwvideo/types.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::media::detail {

    using ::hwvideo::DecodeSupport;

    enum class CodecProbeStatus
    {
        Ok,
        HelperMissing,
        IsolatedFailure,
    };

    struct CodecProbeEncodersResult {
        CodecProbeStatus status = CodecProbeStatus::HelperMissing;
        std::vector<VideoEncoderInfo> encoders;
        bool from_cache = false;
        std::string error;
    };

    struct CodecProbeDecodeResult {
        CodecProbeStatus status = CodecProbeStatus::HelperMissing;
        DecodeSupport support;
        bool from_cache = false;
        std::string error;
    };

    struct CodecProbeConfig {
        std::filesystem::path helper_path;
        std::filesystem::path cache_file;
        std::chrono::milliseconds timeout = kCodecProbeTimeout;
        std::chrono::milliseconds negative_ttl = kCodecProbeNegativeTtl;
        std::function<std::string()> environment_fingerprint;
        std::function<int64_t()> now_epoch_ms;
    };

    class CodecProbeCache final {
    public:
        explicit CodecProbeCache(CodecProbeConfig config = {});

        [[nodiscard]] CodecProbeEncodersResult probe_encoders(bool software_h264, int64_t adapter_luid = 0);
        [[nodiscard]] CodecProbeDecodeResult probe_decode_support(int64_t adapter_luid, bool software_h264);

        [[nodiscard]] static std::filesystem::path default_cache_file();
        [[nodiscard]] static std::optional<std::filesystem::path> locate_helper_binary();
        [[nodiscard]] static std::string compute_binary_fingerprint(const std::filesystem::path& binary_path);
        [[nodiscard]] static std::string compute_environment_fingerprint();
        [[nodiscard]] static std::expected<CodecProbeReport, std::string> parse_report_json(std::string_view json);

    private:
        struct CacheEntry {
            std::string cache_key;
            bool failed = false;
            std::string failure_reason;
            int64_t updated_at_epoch_ms = 0;
            int64_t expires_at_epoch_ms = 0;
            CodecProbeReport report;
        };

        struct CacheDocument {
            int schema_version = kCodecProbeSchemaVersion;
            std::vector<CacheEntry> entries;
        };

        struct ResolvedProbe {
            CodecProbeStatus status = CodecProbeStatus::HelperMissing;
            CodecProbeReport report;
            bool from_cache = false;
            std::string error;
        };

        [[nodiscard]] ResolvedProbe resolve(bool software_h264, int64_t adapter_luid);
        [[nodiscard]] std::optional<std::filesystem::path> effective_helper_path() const;
        [[nodiscard]] std::filesystem::path effective_cache_file() const;
        [[nodiscard]] int64_t current_epoch_ms() const;
        [[nodiscard]] std::string
        build_cache_key(const std::filesystem::path& helper, bool software_h264, int64_t adapter_luid) const;

        void ensure_loaded_locked(const std::filesystem::path& cache_path);
        void save_entry_atomic(const std::filesystem::path& cache_path, CacheEntry entry);

        const CodecProbeConfig config_;
        std::mutex probe_mutex_;
        std::mutex state_mutex_;
        bool loaded_ = false;
        std::vector<CacheEntry> entries_;
    };

} // namespace driscord::media::detail
