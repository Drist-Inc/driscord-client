#pragma once

#include "media/enums.hpp"
#include "media/types.hpp"
#include "media/video/screen/capture.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace driscord::media {

    enum class BenchSide
    {
        Baseline,
        Streamer,
        Viewer,
    };

    struct BenchEngines {
        int three_d = 0;
        int encode = 0;
        int decode = 0;
        int processing = 0;
        int copy = 0;
    };

    struct BenchVideoCounts {
        uint64_t delivered = 0;
        uint64_t changed_swaps = 0;
    };

    struct BenchRow {
        std::string encoder;
        BenchSide side = BenchSide::Streamer;
        int width = 0;
        int height = 0;
        int target_fps = 0;
        std::string codec;
        std::string implementation;
        bool gpu_frames = false;
        int frames = 0;
        int dropped = 0;
        int rendered = 0;
        double seconds = 0;
        double cpu_percent = 0;
        double cpu_raw_percent = 0;
        double cpu_baseline_percent = 0;
        uint64_t window_swaps = 0;
        BenchVideoCounts video;
        uint64_t pattern_updates = 0;
        int captured = 0;
        int queue_dropped = 0;
        int codec_dropped = 0;
        int quality_samples = 0;
        int changed_samples = 0;
        TimingStats stage;
        TimingStats queue;
        TimingStats delivery_intervals;
        TimingStats delivered_to_encoded;
        TimingStats decode_callback;
        TimingStats sink_handoff;
        TimingStats window_intervals;
        std::optional<CaptureMetrics> capture;

        double stage_ms_avg = 0;
        double stage_ms_p95 = 0;
        double bitrate_kbps = 0;
        std::optional<int> gpu_percent;
        std::optional<int> engine_percent;
        std::optional<BenchEngines> engines;
        std::optional<double> psnr;
        std::optional<double> ssim;
        std::string error;
    };

    struct BenchCallbacks {
        std::function<void(BenchPhase phase, std::string status)> on_phase;
        std::function<void(VideoFrameView frame)> on_frame;
        std::function<uint64_t()> rendered_frames;
        std::function<BenchVideoCounts()> video_counts;
        std::function<uint64_t()> pattern_updates;
        std::function<TimingStats(bool reset)> window_intervals;
        std::function<void(BenchRow row)> on_row;
        std::function<void(std::string machine)> on_finished;
    };

    class MediaBenchmark final {
    public:
        MediaBenchmark(BenchCallbacks callbacks, int64_t render_adapter, int refresh_rate);
        ~MediaBenchmark();

        MediaBenchmark(const MediaBenchmark&) = delete;
        MediaBenchmark& operator=(const MediaBenchmark&) = delete;

        void start();
        void stop();

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace driscord::media
