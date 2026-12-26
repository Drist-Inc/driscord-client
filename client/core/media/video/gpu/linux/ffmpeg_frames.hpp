#pragma once

#include <hwvideo/platform/linux_gpu.hpp>

namespace driscord::media::detail {

    using ::hwvideo::detail::decode_backend;
    using ::hwvideo::detail::device_number;
    using ::hwvideo::detail::has_extension;
    using ::hwvideo::detail::LinuxDecodeBackend;
    using ::hwvideo::detail::normalized_pci_address;
    using ::hwvideo::detail::pci_address;
    using ::hwvideo::detail::render_node_of_device;
    using ::hwvideo::detail::render_node_of_ids;
    using ::hwvideo::detail::render_node_of_pci;
    using ::hwvideo::detail::render_node_path;

#if defined(HWVIDEO_HAVE_NVENC) && HWVIDEO_HAVE_NVENC
    using ::hwvideo::detail::CudaContextScope;
    using ::hwvideo::detail::CudaDriver;
    using ::hwvideo::detail::CudaFrame;
    using ::hwvideo::detail::CudaPlane;
    using ::hwvideo::detail::load_cuda_driver;
    using ::hwvideo::detail::retain_primary_context;
#endif

#if defined(HWVIDEO_HAVE_FFMPEG) && HWVIDEO_HAVE_FFMPEG
    using ::hwvideo::detail::append_dma_buf_plane;
    using ::hwvideo::detail::create_vaapi_device;
    using ::hwvideo::detail::create_vaapi_frames;
    using ::hwvideo::detail::dma_buf_image_attributes;
    using ::hwvideo::detail::DmaBufIdentity;
    using ::hwvideo::detail::VaapiFrame;
#if defined(HWVIDEO_HAVE_NVENC) && HWVIDEO_HAVE_NVENC
    using ::hwvideo::detail::create_cuda_frames;
    using ::hwvideo::detail::nvdec_frame;
#endif
#endif

} // namespace driscord::media::detail
