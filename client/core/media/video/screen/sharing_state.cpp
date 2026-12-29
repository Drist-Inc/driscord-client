#include "media/video/screen/sharing_state.hpp"

#include "media/media_config.hpp"
#include "media/types.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace driscord::media {

    VideoCodec screen_publication_codec(ScreenEncoder encoder, VideoCodec native_codec) {
        switch (encoder) {
            case ScreenEncoder::Automatic:
                // HybridTile uses the H.264 encoder as its base layer.
                return native_codec == VideoCodec::H264 ? VideoCodec::HybridTile : VideoCodec::Av1;
            case ScreenEncoder::Av1:
                return VideoCodec::Av1;
            case ScreenEncoder::HybridTile:
                return VideoCodec::HybridTile;
            case ScreenEncoder::H264:
                return VideoCodec::H264;
        }
        LOG_ERROR() << "Screen share: unknown encoder " << static_cast<int>(encoder);
        return native_codec;
    }

    ScreenCodecSupport ScreenCodecSupport::from_server(const std::set<std::string>& codecs) {
        // Older servers omit video capabilities, even when they list audio codecs.
        const bool legacy = std::ranges::none_of(codecs, [](const auto& mime) { return mime.starts_with("video/"); });
        return {
            .av1 = legacy || codecs.contains("video/av1"),
            .hybrid_tile = codecs.contains("video/hybridtile1"),
            .h264 = legacy || codecs.contains("video/h264"),
        };
    }

    std::optional<VideoCodec> ScreenCodecSupport::select(VideoCodec preferred) const {
        if (preferred == VideoCodec::Av1 && av1)
            return VideoCodec::Av1;
        if (preferred == VideoCodec::H264 && h264)
            return VideoCodec::H264;
        if (hybrid_tile)
            return VideoCodec::HybridTile;
        if (h264)
            return VideoCodec::H264;
        if (av1)
            return VideoCodec::Av1;
        return std::nullopt;
    }

    std::optional<VideoCodec> ScreenCodecSupport::fallback_for(VideoCodec primary) const {
        if (primary != VideoCodec::H264 && h264)
            return VideoCodec::H264;
        if (primary == VideoCodec::HybridTile && av1)
            return VideoCodec::Av1;
        return std::nullopt;
    }

    bool ScreenMode::fits(int required_width, int required_height) const {
        return width >= required_width && height >= required_height;
    }

    std::vector<stream_defaults::ScreenResolution> fitting_screen_resolutions(std::span<const ScreenMode> screens) {
        std::vector<stream_defaults::ScreenResolution> fitting;
        for (const auto& preset : stream_defaults::kScreenResolutions) {
            if (std::ranges::any_of(screens,
                                    [&preset](const auto& screen) { return screen.fits(preset.width, preset.height); }))
                fitting.push_back(preset);
        }
        if (fitting.empty()) {
            fitting.push_back(stream_defaults::kScreenResolutions.back());
        }
        return fitting;
    }

    std::span<const int> screen_frame_rates(int width, int height, std::span<const ScreenMode> screens) {
        const auto& presets = stream_defaults::kScreenResolutions;
        const auto preset = std::ranges::find_if(presets, [width, height](const auto& resolution) {
            return resolution.width == width && resolution.height == height;
        });
        const auto& rates = stream_defaults::kScreenFrameRates;
        double limit = preset == presets.end() ? rates.front() : preset->max_fps;
        double fastest = 0;
        double matching = 0;
        for (const auto& screen : screens) {
            if (!std::isfinite(screen.refresh_hz) || screen.refresh_hz <= 0)
                continue;
            fastest = std::max(fastest, screen.refresh_hz);
            if (screen.fits(width, height))
                matching = std::max(matching, screen.refresh_hz);
        }
        // A fallback resolution or a stale request may no longer fit any display.
        if (fastest > 0)
            limit = std::clamp(std::round(matching > 0 ? matching : fastest), double(rates.back()), limit);
        const auto first = std::ranges::find_if(rates, [limit](int fps) { return fps <= limit; });
        return {first, rates.end()};
    }

    int normalized_screen_fps(int width, int height, int fps) {
        const auto rates = screen_frame_rates(width, height);
        const auto selected = std::ranges::find_if(rates, [fps](int allowed) { return allowed <= fps; });
        return selected == rates.end() ? rates.back() : *selected;
    }

    int max_screen_bitrate_bps(int width, int height, int max_fps, VideoCodec codec) {
        if (width <= 0 || height <= 0 || max_fps <= 0)
            return 0;
        constexpr auto full = stream_defaults::kScreenResolutions.front();
        const double share = std::min(1.0, double(width) * height / (double(full.width) * full.height));
        const double fps_share = double(std::min(max_fps, kMaxScreenFps)) / stream_defaults::kScreenBitrateReferenceFps;
        const double codec_multiplier = codec == VideoCodec::H264 ? stream_defaults::kScreenH264BitrateMultiplier : 1.0;
        const double budget = stream_defaults::kMaxScreenBitrateBps *
                              std::pow(share, stream_defaults::kVideoBitrateExponent) *
                              std::pow(fps_share, stream_defaults::kScreenBitrateFpsExponent) * codec_multiplier;
        return static_cast<int>(std::min(double(stream_defaults::kMaxScreenBitrateBps), budget));
    }

    void SharingState::start(bool audio, bool capture_paused) {
        phase_ = audio ? (capture_paused ? Phase::PausedScreenWithAudio : Phase::ScreenWithAudio)
                       : (capture_paused ? Phase::PausedScreen : Phase::Screen);
    }

    bool SharingState::stop() { return std::exchange(phase_, Phase::Off) != Phase::Off; }

    bool SharingState::follow_capture(bool paused) {
        if (!active() || paused == this->paused()) {
            return false;
        }
        start(outgoing() == Outgoing::ScreenWithAudio, paused);
        return true;
    }

    bool SharingState::active() const { return phase_ != Phase::Off; }

    bool SharingState::paused() const { return state() == State::Paused; }

    SharingState::Outgoing SharingState::outgoing() const {
        switch (phase_) {
            case Phase::Off:
                return Outgoing::Off;
            case Phase::Screen:
            case Phase::PausedScreen:
                return Outgoing::Screen;
            case Phase::ScreenWithAudio:
            case Phase::PausedScreenWithAudio:
                return Outgoing::ScreenWithAudio;
        }
        LOG_ERROR() << "Screen share: unknown phase " << static_cast<int>(phase_);
        return Outgoing::Off;
    }

    SharingState::State SharingState::state() const {
        switch (phase_) {
            case Phase::Off:
                return State::Off;
            case Phase::Screen:
            case Phase::ScreenWithAudio:
                return State::Live;
            case Phase::PausedScreen:
            case Phase::PausedScreenWithAudio:
                return State::Paused;
        }
        LOG_ERROR() << "Screen share: unknown phase " << static_cast<int>(phase_);
        return State::Off;
    }

} // namespace driscord::media
