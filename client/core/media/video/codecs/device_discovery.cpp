#include "media/video/codecs/device_discovery.hpp"

#include <hwvideo/device_discovery.hpp>

#include <utility>

namespace driscord::media::detail {
    namespace {
        VideoEncodingMode from_hwvideo_mode(::hwvideo::VideoEncodingMode mode) noexcept {
            switch (mode) {
                case ::hwvideo::VideoEncodingMode::Software:
                    return VideoEncodingMode::Software;
                case ::hwvideo::VideoEncodingMode::Nvenc:
                    return VideoEncodingMode::Nvenc;
                case ::hwvideo::VideoEncodingMode::WindowsH264:
                    return VideoEncodingMode::WindowsH264;
                case ::hwvideo::VideoEncodingMode::Vaapi:
                    return VideoEncodingMode::Vaapi;
                case ::hwvideo::VideoEncodingMode::VideoToolbox:
                    return VideoEncodingMode::VideoToolbox;
            }
            return VideoEncodingMode::Software;
        }

        std::vector<VideoEncoderInfo> from_hwvideo_list(std::vector<::hwvideo::VideoEncoderInfo> list) {
            std::vector<VideoEncoderInfo> out;
            out.reserve(list.size());
            for (auto& info : list) {
                out.push_back(
                    VideoEncoderInfo{std::move(info.id), std::move(info.name), info.available, std::move(info.reason)});
            }
            return out;
        }

        HardwareDevice from_hwvideo_device(::hwvideo::HardwareDevice dev) {
            return HardwareDevice{
                .api = std::move(dev.nvenc),
                .device = dev.device,
                .d3d = std::move(dev.d3d),
                .backend = dev.backend,
                .mft_name = std::move(dev.mft_name),
                .id = std::move(dev.selection_id),
                .name = std::move(dev.name),
            };
        }
    } // namespace

    std::optional<VideoEncodingMode> encoding_mode(std::string_view id) {
        const auto mode = ::hwvideo::encoding_mode(id);
        return mode ? std::optional(from_hwvideo_mode(*mode)) : std::nullopt;
    }

    std::vector<VideoEncoderInfo> default_encoders() { return from_hwvideo_list(::hwvideo::default_encoders()); }

    std::string nvenc_label(const NvencDevice& device) { return ::hwvideo::nvenc_label(device); }

    std::vector<VideoEncoderInfo> discover(const NvencLoader& load, bool h264) {
        return from_hwvideo_list(::hwvideo::discover_encoders(load, h264));
    }

    std::expected<HardwareDevice, std::string> probe(const NvencLoader& load, const std::string& id) {
        auto dev = ::hwvideo::probe_device(load, id);
        if (!dev)
            return std::unexpected(std::move(dev.error()));
        return from_hwvideo_device(std::move(*dev));
    }

    std::expected<HardwareDevice, std::string> probe_auto(const NvencLoader& load, bool h264) {
        auto dev = ::hwvideo::probe_auto(load, h264);
        if (!dev)
            return std::unexpected(std::move(dev.error()));
        return from_hwvideo_device(std::move(*dev));
    }

} // namespace driscord::media::detail
