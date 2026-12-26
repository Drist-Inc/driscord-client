#include "media/video/screen/linux/pipewire_gpu_capture.hpp"

#include "api/video/i420_buffer.h"
#include "rtc_base/time_utils.h"

#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;

    using Poll = PipeWireGpuCapture::Poll;

    constexpr uint32_t kXrgb8888 = 0x34325258;

    struct Recorded {
        std::vector<FrameSize> targets;
        std::vector<PixelRect> contents;
        std::optional<std::string> error;
        bool no_slot = false;
        int thumbnails = 0;
    };

    class FakeConverter final : public DmaBufConverter {
    public:
        explicit FakeConverter(Recorded& recorded)
            : recorded_(recorded) {}

        std::expected<webrtc::scoped_refptr<webrtc::VideoFrameBuffer>, std::string>
        convert(const DmaBufFrame& frame, FrameSize target, driscord::media::BgraVideoFrameView* thumbnail) override {
            recorded_.targets.push_back(target);
            recorded_.contents.push_back(frame.content);
            if (recorded_.error)
                return std::unexpected(*recorded_.error);
            if (recorded_.no_slot)
                return webrtc::scoped_refptr<webrtc::VideoFrameBuffer>{};
            if (thumbnail)
                thumbnail->width = ++recorded_.thumbnails;
            return webrtc::scoped_refptr<webrtc::VideoFrameBuffer>(
                webrtc::I420Buffer::Create(target.width, target.height));
        }

    private:
        Recorded& recorded_;
    };

    DmaBufFrame dmabuf_frame(PixelRect content) {
        const int right = content.x + content.width;
        const int bottom = content.y + content.height;
        DmaBufFrame frame;
        frame.drm_format = kXrgb8888;
        frame.buffer_size = FrameSize{right, bottom};
        frame.content = content;
        frame.planes.push_back(DmaBufPlane{
            .fd = 7,
            .offset = 0,
            .stride = static_cast<uint32_t>(right * 4),
        });
        return frame;
    }

    DmaBufFrame dmabuf_frame(int width, int height) { return dmabuf_frame(PixelRect{0, 0, width, height}); }

    std::unique_ptr<PipeWireGpuCapture> make_capture(Recorded& recorded, FrameSize max_size = {}) {
        return std::make_unique<PipeWireGpuCapture>(std::make_unique<FakeConverter>(recorded),
                                                    max_size,
                                                    std::numeric_limits<int>::max());
    }

    class CaptureClock final : public webrtc::ClockInterface {
    public:
        CaptureClock()
            : previous_(webrtc::SetClockForTesting(this)) {}
        ~CaptureClock() override { webrtc::SetClockForTesting(previous_); }
        int64_t TimeNanos() const override { return now; }
        int64_t now = 0;

    private:
        webrtc::ClockInterface* previous_;
    };

    TEST(PipeWireGpuCapture, RetainsRequestedThumbnailAcrossVideoReplacementAndCancelsStaleRequests) {
        CaptureClock clock;
        Recorded recorded;
        auto capture = make_capture(recorded);
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        std::optional<PipeWireGpuCapture::Thumbnail> preview;
        const auto submit = [&] {
            clock.now += 10'000'000;
            EXPECT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(16, 16)));
        };
        submit();
        capture->request_thumbnail(1, 30'000);
        submit();
        EXPECT_EQ(recorded.thumbnails, 0);
        submit();
        submit();
        EXPECT_EQ(recorded.thumbnails, 1);
        ASSERT_EQ(capture->poll(frame, &preview), PipeWireGpuCapture::Poll::Frame);
        ASSERT_TRUE(preview);
        EXPECT_EQ(preview->pixels.width, 1);
        EXPECT_TRUE(preview->superseded);
        capture->request_thumbnail(1, 0);
        submit();
        capture->request_thumbnail(0, 0);
        submit();
        ASSERT_EQ(capture->poll(frame, &preview), PipeWireGpuCapture::Poll::Frame);
        EXPECT_FALSE(preview);
        EXPECT_EQ(recorded.thumbnails, 2);
    }

    TEST(PipeWireGpuCapture, MetricsAreCollectedOnlyDuringMeasurement) {
        Recorded recorded;
        auto capture = make_capture(recorded);
        ASSERT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(16, 16)));
        EXPECT_FALSE(capture->finish_metrics());

        capture->begin_metrics();
        recorded.no_slot = true;
        ASSERT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(16, 16)));
        const auto stats = capture->finish_metrics();
        ASSERT_TRUE(stats);
        EXPECT_EQ(stats->received, 1U);
        EXPECT_EQ(stats->conversion.count, 1U);
        EXPECT_EQ(stats->no_slot, 1U);
        EXPECT_FALSE(capture->finish_metrics());

        recorded.error = "import failed";
        EXPECT_FALSE(capture->OnDmaBufFrame(dmabuf_frame(16, 16)));
        EXPECT_FALSE(capture->finish_metrics());
    }

    TEST(PipeWireGpuCapture, OrdinaryCallCountersSurviveBenchmarkWindowsAndRecordDrops) {
        CaptureClock clock;
        Recorded recorded;
        PipeWireGpuCapture capture(std::make_unique<FakeConverter>(recorded), {}, 30);
        auto input = dmabuf_frame(640, 360);
        input.skipped_buffers = 2;
        ASSERT_TRUE(capture.OnDmaBufFrame(input));
        EXPECT_FALSE(capture.finish_metrics());
        capture.begin_metrics();
        clock.now += 1'000'000;
        ASSERT_TRUE(capture.OnDmaBufFrame(input));
        clock.now += 100'000'000;
        recorded.no_slot = true;
        ASSERT_TRUE(capture.OnDmaBufFrame(input));
        auto benchmark = capture.finish_metrics();
        ASSERT_TRUE(benchmark);
        EXPECT_EQ(benchmark->received, 2U);
        EXPECT_EQ(benchmark->rate_limited, 1U);
        EXPECT_EQ(benchmark->no_slot, 1U);
        recorded.no_slot = false;
        clock.now += 100'000'000;
        ASSERT_TRUE(capture.OnDmaBufFrame(input));
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        ASSERT_EQ(capture.poll(frame), Poll::Frame);
        clock.now += 100'000'000;
        recorded.error = "conversion failed";
        EXPECT_FALSE(capture.OnDmaBufFrame(input));
        const auto ordinary = capture.diagnostic_metrics();
        EXPECT_EQ(ordinary.received, 5U);
        EXPECT_EQ(ordinary.upstream_skipped, 10U);
        EXPECT_EQ(ordinary.rate_limited, 1U);
        EXPECT_EQ(ordinary.no_slot, 1U);
        EXPECT_EQ(ordinary.conversion_failed, 1U);
        EXPECT_EQ(ordinary.converted, 2U);
        EXPECT_EQ(ordinary.replaced, 1U);
        EXPECT_EQ(ordinary.consumed, 1U);
        EXPECT_EQ(ordinary.source_width, 640);
        EXPECT_EQ(ordinary.source_height, 360);
        EXPECT_EQ(ordinary.conversion.count, 0U);
        EXPECT_FALSE(capture.finish_metrics());
        EXPECT_EQ(capture.diagnostic_metrics().received, ordinary.received);
    }

    TEST(PipeWireGpuCapture, LimitsConversionBeforeImportWithoutHalvingEqualCadence) {
        for (const auto [input_fps, target_fps] :
             {std::pair{120, 30}, std::pair{48, 30}, std::pair{60, 60}, std::pair{15, 30}}) {
            SCOPED_TRACE(input_fps);
            CaptureClock clock;
            Recorded recorded;
            PipeWireGpuCapture capture(std::make_unique<FakeConverter>(recorded), {}, target_fps);
            capture.begin_metrics();

            for (int index = 0; index < input_fps * 10; ++index) {
                clock.now = static_cast<int64_t>(index) * 1'000'000'000 / input_fps;
                if (input_fps == target_fps && index > 0)
                    clock.now += index % 2 ? 1'000'000 : -1'000'000;
                ASSERT_TRUE(capture.OnDmaBufFrame(dmabuf_frame(16, 16)));
            }
            const auto stats = capture.finish_metrics();
            ASSERT_TRUE(stats);
            EXPECT_EQ(stats->received, input_fps * 10);
            EXPECT_EQ(stats->converted, recorded.targets.size());
            EXPECT_EQ(stats->converted + stats->rate_limited, stats->received);
            if (input_fps <= target_fps) {
                EXPECT_EQ(stats->converted, stats->received);
            } else {
                EXPECT_GE(stats->converted, target_fps * 10);
                EXPECT_LE(stats->converted, target_fps * 10 + 1);
            }
        }
    }

    TEST(PipeWireGpuCapture, RateLimitAlsoAppliesAfterConsumption) {
        CaptureClock clock;
        Recorded recorded;
        PipeWireGpuCapture capture(std::make_unique<FakeConverter>(recorded), {}, 30);
        capture.begin_metrics();

        ASSERT_TRUE(capture.OnDmaBufFrame(dmabuf_frame(16, 16)));
        clock.now += 1'000'000;
        ASSERT_TRUE(capture.OnDmaBufFrame(dmabuf_frame(16, 16)));
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        ASSERT_EQ(capture.poll(frame), Poll::Frame);
        clock.now += 1'000'000;
        ASSERT_TRUE(capture.OnDmaBufFrame(dmabuf_frame(16, 16)));
        EXPECT_EQ(capture.poll(frame), Poll::NoFrame);
        clock.now = 34'000'000;
        ASSERT_TRUE(capture.OnDmaBufFrame(dmabuf_frame(16, 16)));
        EXPECT_EQ(capture.poll(frame), Poll::Frame);
        const auto stats = capture.finish_metrics();
        ASSERT_TRUE(stats);
        EXPECT_EQ(stats->rate_limited, 2U);
        EXPECT_EQ(stats->converted, 2U);
    }

    TEST(PipeWireGpuCapture, FrameReadyWaitHandlesArrivalTimeoutAndDisable) {
        Recorded recorded;
        auto capture = make_capture(recorded);
        using Clock = utils::MetricsClock;
        EXPECT_FALSE(capture->wait_until(Clock::now()));
        auto waiting =
            std::async(std::launch::async, [&] { return capture->wait_until(Clock::now() + std::chrono::seconds(2)); });
        EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
        ASSERT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(16, 16)));
        EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(500)), std::future_status::ready);
        EXPECT_TRUE(waiting.get());
        EXPECT_TRUE(capture->wait_until(Clock::now()));
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        EXPECT_EQ(capture->poll(frame), Poll::Frame);
        EXPECT_FALSE(capture->wait_until(Clock::now()));
        waiting =
            std::async(std::launch::async, [&] { return capture->wait_until(Clock::now() + std::chrono::seconds(2)); });
        EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
        capture->disable();
        EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(500)), std::future_status::ready);
        EXPECT_TRUE(waiting.get());
    }

    TEST(PipeWireGpuCapture, WakeInterruptsWaitWithoutReportingFrame) {
        Recorded recorded;
        auto capture = make_capture(recorded);
        using Clock = utils::MetricsClock;

        auto waiting =
            std::async(std::launch::async, [&] { return capture->wait_until(Clock::now() + std::chrono::seconds(2)); });
        EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
        capture->wake();
        EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(500)), std::future_status::ready);
        EXPECT_FALSE(waiting.get());

        // A wake issued before wait_until is observed and consumed without blocking.
        capture->wake();
        const auto before = Clock::now();
        EXPECT_FALSE(capture->wait_until(before + std::chrono::seconds(2)));
        EXPECT_LT(Clock::now() - before, std::chrono::milliseconds(500));

        // Once consumed, a subsequent wait blocks again until a frame arrives.
        waiting =
            std::async(std::launch::async, [&] { return capture->wait_until(Clock::now() + std::chrono::seconds(2)); });
        EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
        ASSERT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(16, 16)));
        EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(500)), std::future_status::ready);
        EXPECT_TRUE(waiting.get());
    }

    TEST(PipeWireGpuCapture, MeasurementIgnoresPendingWarmupFrame) {
        Recorded recorded;
        auto capture = make_capture(recorded);
        ASSERT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(16, 16)));
        capture->begin_metrics();

        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        EXPECT_EQ(capture->poll(frame), Poll::Frame);

        ASSERT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(16, 16)));
        ASSERT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(16, 16)));
        const auto stats = capture->finish_metrics();
        ASSERT_TRUE(stats);
        EXPECT_EQ(stats->conversion.count, 2U);
        EXPECT_EQ(stats->age.count, 0U);
        EXPECT_EQ(stats->consumed, 0U);
        EXPECT_EQ(stats->intervals.count, 1U);
    }

    TEST(PipeWireGpuCapture, UpstreamSkipsAndPtsResetWithMeasurement) {
        Recorded recorded;
        auto capture = make_capture(recorded);
        auto frame = dmabuf_frame(16, 16);
        frame.skipped_buffers = 3;
        frame.pts_ns = 1'000'000'000;
        capture->begin_metrics();

        ASSERT_TRUE(capture->OnDmaBufFrame(frame));
        frame.skipped_buffers = 2;
        frame.pts_ns += 16'000'000;
        ASSERT_TRUE(capture->OnDmaBufFrame(frame));
        const auto stats = capture->finish_metrics();
        ASSERT_TRUE(stats);
        EXPECT_EQ(stats->upstream_skipped, 5U);
        EXPECT_EQ(stats->pts_intervals.count, 1U);
        EXPECT_DOUBLE_EQ(stats->pts_intervals.average(), 16);

        capture->begin_metrics();
        ASSERT_TRUE(capture->OnDmaBufFrame(frame));
        frame.pts_ns = -1;
        ASSERT_TRUE(capture->OnDmaBufFrame(frame));
        frame.pts_ns = 2'000'000'000;
        ASSERT_TRUE(capture->OnDmaBufFrame(frame));
        const auto reset = capture->finish_metrics();
        ASSERT_TRUE(reset);
        EXPECT_EQ(reset->pts_intervals.count, 0U);
    }

    TEST(PipeWireGpuCapture, NewestFrameWins) {
        Recorded recorded;
        const auto capture = make_capture(recorded);
        capture->begin_metrics();

        EXPECT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(640, 360)));
        EXPECT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(1280, 720)));

        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        ASSERT_EQ(capture->poll(frame), Poll::Frame);
        ASSERT_TRUE(frame);
        EXPECT_EQ(frame->width(), 1280);
        EXPECT_EQ(frame->height(), 720);
        const auto stats = capture->finish_metrics();
        ASSERT_TRUE(stats);
        EXPECT_EQ(stats->received, 2U);
        EXPECT_EQ(stats->converted, 2U);
        EXPECT_EQ(stats->replaced, 1U);
        EXPECT_EQ(stats->consumed, 1U);
        EXPECT_EQ(stats->no_slot, 0U);
        EXPECT_GE(stats->conversion.total, stats->conversion.max);
    }

    TEST(PipeWireGpuCapture, NoFrameAfterPoll) {
        Recorded recorded;
        const auto capture = make_capture(recorded);
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        EXPECT_EQ(capture->poll(frame), Poll::NoFrame);
        EXPECT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(640, 360)));
        EXPECT_EQ(capture->poll(frame), Poll::Frame);

        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> next;
        EXPECT_EQ(capture->poll(next), Poll::NoFrame);
        EXPECT_FALSE(next);
        EXPECT_TRUE(capture->active());
    }

    TEST(PipeWireGpuCapture, ConverterErrorFailsOnce) {
        Recorded recorded;
        const auto capture = make_capture(recorded);
        EXPECT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(640, 360)));
        recorded.error = "import failed";
        EXPECT_FALSE(capture->OnDmaBufFrame(dmabuf_frame(640, 360)));
        EXPECT_FALSE(capture->active());
        EXPECT_TRUE(capture->wait_until(utils::MetricsClock::now()));

        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        EXPECT_EQ(capture->poll(frame), Poll::Failed);
        EXPECT_FALSE(frame);
        EXPECT_EQ(capture->poll(frame), Poll::NoFrame);
        EXPECT_EQ(capture->poll(frame), Poll::NoFrame);

        recorded.error.reset();
        EXPECT_FALSE(capture->OnDmaBufFrame(dmabuf_frame(640, 360)));
        EXPECT_EQ(recorded.targets.size(), 2U);
        EXPECT_EQ(capture->poll(frame), Poll::NoFrame);
    }

    TEST(PipeWireGpuCapture, DisableRefusesFramesAndDropsLatest) {
        Recorded recorded;
        const auto capture = make_capture(recorded);
        EXPECT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(640, 360)));
        capture->disable();
        EXPECT_FALSE(capture->active());

        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        EXPECT_EQ(capture->poll(frame), Poll::NoFrame);
        EXPECT_FALSE(capture->OnDmaBufFrame(dmabuf_frame(640, 360)));
        EXPECT_EQ(capture->poll(frame), Poll::NoFrame);
        EXPECT_EQ(recorded.targets.size(), 1U);
    }

    TEST(PipeWireGpuCapture, TargetFitsContentWithinMaximum) {
        Recorded recorded;
        const auto bounded = make_capture(recorded, {1280, 720});
        EXPECT_TRUE(bounded->OnDmaBufFrame(dmabuf_frame(3841, 2161)));
        const auto unbounded = make_capture(recorded);
        EXPECT_TRUE(unbounded->OnDmaBufFrame(dmabuf_frame(1919, 1079)));

        ASSERT_EQ(recorded.targets.size(), 2U);
        const auto expected_bounded = fit_nv12_within(3841, 2161, 1280, 720);
        EXPECT_EQ(recorded.targets[0].width, expected_bounded.width);
        EXPECT_EQ(recorded.targets[0].height, expected_bounded.height);
        EXPECT_EQ(recorded.targets[1].width, 1918);
        EXPECT_EQ(recorded.targets[1].height, 1078);
    }

    TEST(PipeWireGpuCapture, ContentRectReachesConverter) {
        Recorded recorded;
        const auto capture = make_capture(recorded, {1920, 1080});
        const PixelRect content{100, 40, 801, 600};
        auto frame = dmabuf_frame(content);
        frame.buffer_size = FrameSize{1920, 1080};
        EXPECT_TRUE(capture->OnDmaBufFrame(frame));

        ASSERT_EQ(recorded.contents.size(), 1U);
        EXPECT_EQ(recorded.contents[0], content);
        EXPECT_EQ(recorded.targets[0].width, 800);
        EXPECT_EQ(recorded.targets[0].height, 600);
    }

    TEST(PipeWireGpuCapture, NoFreeSlotDropsFrame) {
        Recorded recorded;
        const auto capture = make_capture(recorded);
        capture->begin_metrics();

        recorded.no_slot = true;
        EXPECT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(640, 360)));
        EXPECT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(640, 360)));

        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        EXPECT_EQ(capture->poll(frame), Poll::NoFrame);
        EXPECT_TRUE(capture->active());
        const auto stats = capture->finish_metrics();
        ASSERT_TRUE(stats);
        EXPECT_EQ(stats->received, 2U);
        EXPECT_EQ(stats->no_slot, 2U);
        EXPECT_EQ(stats->converted, 0U);
        EXPECT_EQ(stats->replaced, 0U);
        EXPECT_EQ(stats->consumed, 0U);
    }

    TEST(PipeWireGpuCapture, MalformedFramesKeepState) {
        Recorded recorded;
        const auto capture = make_capture(recorded);
        capture->begin_metrics();

        auto no_planes = dmabuf_frame(640, 360);
        no_planes.planes.clear();
        auto no_format = dmabuf_frame(640, 360);
        no_format.drm_format = 0;
        auto empty = dmabuf_frame(640, 360);
        empty.content = PixelRect{};

        EXPECT_FALSE(capture->OnDmaBufFrame(no_planes));
        EXPECT_FALSE(capture->OnDmaBufFrame(no_format));
        EXPECT_FALSE(capture->OnDmaBufFrame(empty));
        EXPECT_TRUE(recorded.targets.empty());
        const auto stats = capture->finish_metrics();
        ASSERT_TRUE(stats);
        EXPECT_EQ(stats->received, 0U);
        EXPECT_TRUE(capture->active());
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        EXPECT_EQ(capture->poll(frame), Poll::NoFrame);
    }

    TEST(PipeWireGpuCapture, ProducerThreadRacesPoll) {
        Recorded recorded;
        const auto capture = make_capture(recorded);
        capture->begin_metrics();

        constexpr int kFrames = 2000;
        std::atomic<bool> done = false;
        std::thread producer([&] {
            for (int index = 1; index <= kFrames; ++index)
                EXPECT_TRUE(capture->OnDmaBufFrame(dmabuf_frame(index * 2, 2)));
            done = true;
        });

        int last_width = 0;
        int frames = 0;
        const auto take = [&] {
            webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
            if (capture->poll(frame) != Poll::Frame)
                return;
            ASSERT_TRUE(frame);
            EXPECT_GT(frame->width(), last_width);
            last_width = frame->width();
            ++frames;
        };
        while (!done) take();
        producer.join();
        take();

        EXPECT_GT(frames, 0);
        EXPECT_EQ(last_width, kFrames * 2);
        EXPECT_EQ(recorded.targets.size(), static_cast<size_t>(kFrames));
        const auto stats = capture->finish_metrics();
        ASSERT_TRUE(stats);
        EXPECT_EQ(stats->received, kFrames);
        EXPECT_EQ(stats->converted, kFrames);
        EXPECT_EQ(stats->consumed, frames);
        EXPECT_EQ(stats->consumed + stats->replaced, stats->converted);
    }

} // namespace
