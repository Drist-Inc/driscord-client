#pragma once

#include "media/video/screen/linux/pipewire_gpu_capture.hpp"

#include <expected>
#include <memory>
#include <string>

namespace hwvideo::detail {
    struct CudaDriver;
}

namespace driscord::media::detail {

    using ::hwvideo::detail::CudaDriver;

    [[nodiscard]] std::expected<std::unique_ptr<DmaBufConverter>, std::string>
    create_cuda_dmabuf_converter(std::shared_ptr<const CudaDriver> driver, int ordinal);

} // namespace driscord::media::detail
