#pragma once

#include "media/video/gpu/linux/vaapi_frames.hpp"
#include "media/video/screen/linux/pipewire_gpu_capture.hpp"

#include <expected>
#include <filesystem>
#include <memory>
#include <string>

namespace driscord::media::detail {

    [[nodiscard]] std::expected<std::unique_ptr<DmaBufConverter>, std::string>
    create_vaapi_dmabuf_converter(const std::filesystem::path& render_node);

    // Overload accepting an injected VaapiDevice (for unit tests without hardware DRM nodes).
    [[nodiscard]] std::expected<std::unique_ptr<DmaBufConverter>, std::string>
    create_vaapi_dmabuf_converter(std::shared_ptr<VaapiDevice> device);

} // namespace driscord::media::detail
