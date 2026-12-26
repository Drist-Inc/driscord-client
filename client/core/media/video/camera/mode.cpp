#include "media/video/camera/mode.hpp"
#include "media/media_config.hpp"

namespace driscord::media {

    namespace detail {

        enum class CameraModeRank
        {
            SmoothRaw,
            SmoothJpeg,
            SlowRaw,
        };

        std::optional<CameraModeRank> camera_mode_rank(const CameraMode& mode) {
            if (mode.width > stream_defaults::kCameraMaxWidth || mode.height > stream_defaults::kCameraMaxHeight) {
                return std::nullopt;
            }
            const bool smooth = mode.max_fps >= kSmoothCameraFps;
            switch (mode.format) {
                case CameraModeFormat::Raw:
                    return smooth ? CameraModeRank::SmoothRaw : CameraModeRank::SlowRaw;
                case CameraModeFormat::Jpeg:
                    return smooth ? std::optional(CameraModeRank::SmoothJpeg) : std::nullopt;
                case CameraModeFormat::Other:
                    return std::nullopt;
            }
            LOG_ERROR() << "Camera: unknown mode format " << static_cast<int>(mode.format);
            return std::nullopt;
        }

        bool better_camera_mode(const CameraMode& a, const CameraMode& b) {
            const auto area = [](const CameraMode& mode) { return static_cast<long long>(mode.width) * mode.height; };
            if (area(a) != area(b)) {
                return area(a) > area(b);
            }
            constexpr auto kSent = static_cast<double>(stream_defaults::kCameraMaxFps);
            return std::min(a.max_fps, kSent) > std::min(b.max_fps, kSent);
        }

    } // namespace detail

    std::optional<std::size_t> pick_camera_mode(std::span<const CameraMode> modes) {
        std::optional<std::size_t> best;
        detail::CameraModeRank best_rank = detail::CameraModeRank::SlowRaw;
        for (std::size_t index = 0; index < modes.size(); ++index) {
            const auto rank = detail::camera_mode_rank(modes[index]);
            if (!rank) {
                continue;
            }
            if (!best || *rank < best_rank ||
                (*rank == best_rank && detail::better_camera_mode(modes[index], modes[*best]))) {
                best = index;
                best_rank = *rank;
            }
        }
        return best;
    }

} // namespace driscord::media
