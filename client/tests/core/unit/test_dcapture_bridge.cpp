#include "media/video/screen/capture_hold.hpp"
#include "media/video/screen/dcapture_bridge.hpp"
#include "media/video/screen/video_source.hpp"
#include "utils/log.hpp"

#include "api/make_ref_counted.h"
#include "api/video/i420_buffer.h"
#include "api/video/video_frame.h"
#include "api/video/video_sink_interface.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include "media/video/screen/linux/pipewire_gpu_capture.hpp"
#include <cstdlib>
#include <unistd.h>
#endif

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using namespace std::chrono_literals;

    class CountingSink final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
    public:
        void OnFrame(const webrtc::VideoFrame&) override { ++frames; }
        std::atomic<int> frames{0};
    };

    TEST(DcaptureBridge, MapsEnumsAndTimingConfig) {
        EXPECT_EQ(to_dcapture_kind(DesktopCaptureKind::Screen), ::dcapture::SourceKind::Screen);
        EXPECT_EQ(to_dcapture_kind(DesktopCaptureKind::Window), ::dcapture::SourceKind::Window);
        EXPECT_EQ(to_dcapture_kind(DesktopCaptureKind::Portal), ::dcapture::SourceKind::Portal);
        EXPECT_EQ(to_dcapture_windows_method(WindowCaptureMethod::Wgc), ::dcapture::WindowsMethod::Wgc);
        EXPECT_EQ(to_dcapture_windows_method(WindowCaptureMethod::Gdi), ::dcapture::WindowsMethod::Gdi);

        const auto cfg = make_dcapture_config(DesktopCaptureKind::Window, 42, 60, {1920, 1080}, true);
        EXPECT_EQ(cfg.kind, ::dcapture::SourceKind::Window);
        EXPECT_EQ(cfg.source_id, 42);
        EXPECT_EQ(cfg.max_fps, 60);
        EXPECT_EQ(cfg.max_size.width, 1920);
        EXPECT_EQ(cfg.max_size.height, 1080);
        EXPECT_TRUE(cfg.allow_gpu_output);
        EXPECT_EQ(cfg.stall_after, kCaptureStallAfter);
        EXPECT_EQ(cfg.retry_every, kCaptureRetryEvery);
        EXPECT_EQ(cfg.idle_repeat_every, kCaptureIdleRepeatEvery);
    }

    TEST(DcaptureBridge, ValidatesCpuBgraPreviewViewAndKeepsOwnerAlive) {
        auto storage = std::make_shared<std::vector<uint8_t>>(16u * 8u * 4u, 0x5Au);
        ::dcapture::CpuBgraSurface surface{
            .data = storage->data(),
            .stride = 16 * 4,
            .width = 16,
            .height = 8,
        };
        ::dcapture::CapturedFrame frame{};
        frame.surface = surface;
        frame.keep_alive = storage;

        const auto view = to_bgra_preview_view(surface, frame, 123456);
        ASSERT_TRUE(view.has_value());
        EXPECT_EQ(view->data, storage->data());
        EXPECT_EQ(view->stride, 64);
        EXPECT_EQ(view->width, 16);
        EXPECT_EQ(view->height, 8);
        EXPECT_EQ(view->timestamp_us, 123456);
        EXPECT_EQ(view->keep_alive.get(), storage.get());

        auto bad_stride = surface;
        bad_stride.stride = 60;
        EXPECT_FALSE(to_bgra_preview_view(bad_stride, frame, 123456).has_value());

        auto null_data = surface;
        null_data.data = nullptr;
        EXPECT_FALSE(to_bgra_preview_view(null_data, frame, 123456).has_value());

        EXPECT_FALSE(to_bgra_preview_view(surface, frame, -1).has_value());
    }

    TEST(DcaptureBridge, CloneCpuFrameDetachesFromBackendKeepAlive) {
        auto backend_buf = std::make_shared<std::vector<uint8_t>>(8u * 4u * 4u + 32u, 0x33u);
        std::weak_ptr<std::vector<uint8_t>> weak_backend = backend_buf;
        // Stride larger than width * 4 to exercise row-by-row tight copy.
        ::dcapture::CpuBgraSurface surface{
            .data = backend_buf->data(),
            .stride = 8 * 4 + 8,
            .width = 8,
            .height = 4,
        };
        ::dcapture::CapturedFrame src{};
        src.surface = surface;
        src.keep_alive = std::move(backend_buf);
        src.timing.capture_ts_us = 9999;

        auto cloned = clone_dcapture_cpu_frame(surface, src);
        ASSERT_TRUE(cloned.has_value());
        src = {};
        EXPECT_TRUE(weak_backend.expired());

        const auto* cloned_surf = std::get_if<::dcapture::CpuBgraSurface>(&cloned->surface);
        ASSERT_NE(cloned_surf, nullptr);
        EXPECT_EQ(cloned_surf->width, 8);
        EXPECT_EQ(cloned_surf->height, 4);
        EXPECT_EQ(cloned_surf->stride, 8 * 4);
        EXPECT_EQ(cloned->timing.capture_ts_us, 9999);
        EXPECT_EQ(cloned_surf->data[0], 0x33u);
        EXPECT_EQ(cloned_surf->data[8 * 4 * 4 - 1], 0x33u);

        // Tight stride fast path preserves distinct row values independently after source release.
        auto tight_buf = std::make_shared<std::vector<uint8_t>>(8u * 4u * 4u);
        for (int row = 0; row < 4; ++row)
            std::memset(tight_buf->data() + static_cast<size_t>(row) * 32, 0x40 + row, 32);
        ::dcapture::CpuBgraSurface tight_surf{
            .data = tight_buf->data(),
            .stride = 32,
            .width = 8,
            .height = 4,
        };
        ::dcapture::CapturedFrame tight_src{};
        tight_src.surface = tight_surf;
        tight_src.keep_alive = tight_buf;
        auto tight_cloned = clone_dcapture_cpu_frame(tight_surf, tight_src);
        ASSERT_TRUE(tight_cloned.has_value());
        std::fill(tight_buf->begin(), tight_buf->end(), 0);
        const auto* tight_out = std::get_if<::dcapture::CpuBgraSurface>(&tight_cloned->surface);
        ASSERT_NE(tight_out, nullptr);
        for (int row = 0; row < 4; ++row) {
            EXPECT_EQ(tight_out->data[row * 32], static_cast<uint8_t>(0x40 + row));
            EXPECT_EQ(tight_out->data[row * 32 + 31], static_cast<uint8_t>(0x40 + row));
        }
    }

    TEST(DcaptureBridge, RepeatIdleFramePrefersNewerNativeAfterRejectedAdaptation) {
        auto source = webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {}, [] {});
        class LumaSink final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
        public:
            void OnFrame(const webrtc::VideoFrame& frame) override {
                const auto i420 = frame.video_frame_buffer()->ToI420();
                if (i420 && i420->DataY())
                    last_y.store(i420->DataY()[0]);
                ++frames;
            }
            std::atomic<int> frames{0};
            std::atomic<int> last_y{-1};
        };

        LumaSink sink;
        auto* track = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
        track->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});

        std::vector<uint8_t> white(16u * 16u * 4u, 0xFFu);
        std::vector<uint8_t> black(16u * 16u * 4u, 0x00u);
        ASSERT_TRUE(source->submit_bgra(white, 16, 16, 16 * 4, 1'000'000));
        EXPECT_EQ(sink.frames.load(), 1);
        EXPECT_NEAR(sink.last_y.load(), 235, 1);

        // Reject a newer black frame via adaptation so held_frame becomes stale.
        webrtc::VideoSinkWants paused;
        paused.max_framerate_fps = 0;
        track->AddOrUpdateSink(&sink, paused);
        EXPECT_FALSE(source->submit_bgra(black, 16, 16, 16 * 4, 2'000'000));

        // Resume sink and supply the newest native surface to repeat_idle_frame: must publish black.
        auto black_i420 = webrtc::I420Buffer::Create(16, 16);
        std::memset(black_i420->MutableDataY(), 16, static_cast<size_t>(black_i420->StrideY() * 16));
        std::memset(black_i420->MutableDataU(), 128, static_cast<size_t>(black_i420->StrideU() * 8));
        std::memset(black_i420->MutableDataV(), 128, static_cast<size_t>(black_i420->StrideV() * 8));

        track->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});
        source->RequestRefreshFrame();
        source->repeat_idle_frame(3'000'000, black_i420);
        EXPECT_EQ(sink.frames.load(), 2);
        EXPECT_EQ(sink.last_y.load(), 16);
        EXPECT_FALSE(source->refresh_pending());
        track->RemoveSink(&sink);
    }

    TEST(DcaptureBridge, RejectsInvalidThumbnailInputs) {
        EXPECT_TRUE(dcapture_thumbnail(DesktopCaptureKind::Portal, 0, 320, 180).rgba.empty());
        EXPECT_TRUE(dcapture_thumbnail(DesktopCaptureKind::Screen, 0, 0, 180).rgba.empty());
        EXPECT_TRUE(dcapture_thumbnail(DesktopCaptureKind::Screen, 0, 320, -1).rgba.empty());
    }

    TEST(DcaptureBridge, CaptureHoldHandlesSecureDesktopImmediately) {
        const auto start = CaptureHold::Clock::now();
        CaptureHold hold(start);
        hold.on_live(start);
        EXPECT_FALSE(hold.paused());

        hold.on_secure_desktop();
        EXPECT_TRUE(hold.paused());
        EXPECT_TRUE(hold.should_repeat(start + 10ms));
        EXPECT_FALSE(hold.should_repeat(start + 100ms));
        EXPECT_TRUE(hold.should_repeat(start + 510ms));
    }

    TEST(DcaptureBridge, DemandGateAggregatesMultiPublisherMigrationAndBootstrap) {
        auto source = webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {}, [] {});
        CountingSink sink;
        auto* track = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
        track->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});

        int primary_owner = 0;
        int standby_owner = 0;

        // Bootstrap stays active even if dynacast is initially false before the first frame publishes.
        source->set_diagnostic_dynacast(false, &primary_owner);
        EXPECT_TRUE(source->demand_active());

        // Publishing the first frame completes bootstrap; demand drops to idle when dynacast is false.
        std::vector<uint8_t> pixels(16u * 16u * 4u, 0x80u);
        ASSERT_TRUE(source->submit_bgra(pixels, 16, 16, 16 * 4, 1'000'000));
        EXPECT_EQ(sink.frames.load(), 1);
        EXPECT_FALSE(source->demand_active());

        // Local and remote previews independently keep demand active.
        source->set_preview_enabled(true);
        EXPECT_TRUE(source->demand_active());
        source->set_preview_enabled(false);
        EXPECT_FALSE(source->demand_active());

        source->set_remote_preview_enabled(true);
        EXPECT_TRUE(source->demand_active());
        source->set_remote_preview_enabled(false);
        EXPECT_FALSE(source->demand_active());

        // Refresh request activates demand, stays pending on adaptation drop, and clears on publish.
        webrtc::VideoSinkWants paused_wants;
        paused_wants.max_framerate_fps = 0;
        track->AddOrUpdateSink(&sink, paused_wants);
        source->RequestRefreshFrame();
        EXPECT_TRUE(source->demand_active());
        EXPECT_FALSE(source->submit_bgra(pixels, 16, 16, 16 * 4, 2'000'000));
        EXPECT_TRUE(source->demand_active());

        track->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});
        ASSERT_TRUE(source->submit_bgra(pixels, 16, 16, 16 * 4, 3'000'000));
        EXPECT_FALSE(source->demand_active());

        // Make-before-break migration: closing primary must not freeze capture while standby is active.
        source->set_diagnostic_dynacast(true, &primary_owner);
        source->set_diagnostic_dynacast(true, &standby_owner);
        EXPECT_TRUE(source->demand_active());

        source->clear_diagnostic_dynacast(&primary_owner);
        EXPECT_TRUE(source->demand_active());

        source->set_diagnostic_dynacast(false, &standby_owner);
        EXPECT_FALSE(source->demand_active());

        // Clearing the final publisher reverts to standalone active state.
        source->clear_diagnostic_dynacast(&standby_owner);
        EXPECT_TRUE(source->demand_active());

        track->RemoveSink(&sink);
    }

    TEST(DcaptureBridge, RefreshRequestedDuringPublishStaysPendingUntilNextFrame) {
        auto source = webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {}, [] {});
        class RefreshOnFirstFrameSink final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
        public:
            explicit RefreshOnFirstFrameSink(DesktopVideoSource& src)
                : source_(src) {}
            void OnFrame(const webrtc::VideoFrame&) override {
                const int count = ++frames;
                if (count == 2)
                    source_.RequestRefreshFrame();
            }
            DesktopVideoSource& source_;
            std::atomic<int> frames{0};
        };

        RefreshOnFirstFrameSink sink(*source);
        auto* track = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
        track->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});

        int owner = 0;
        source->set_diagnostic_dynacast(false, &owner);
        std::vector<uint8_t> pixels(16u * 16u * 4u, 0x7Fu);

        // First frame completes bootstrap; demand drops to idle.
        ASSERT_TRUE(source->submit_bgra(pixels, 16, 16, 16 * 4, 1'000'000));
        EXPECT_FALSE(source->demand_active());
        EXPECT_FALSE(source->refresh_pending());

        // Second frame triggers RequestRefreshFrame() mid-publish; refresh must NOT be lost.
        source->RequestRefreshFrame();
        ASSERT_TRUE(source->refresh_pending());
        ASSERT_TRUE(source->submit_bgra(pixels, 16, 16, 16 * 4, 2'000'000));
        EXPECT_TRUE(source->refresh_pending());
        EXPECT_TRUE(source->demand_active());

        // Third frame satisfies the in-flight refresh cleanly.
        ASSERT_TRUE(source->submit_bgra(pixels, 16, 16, 16 * 4, 3'000'000));
        EXPECT_FALSE(source->refresh_pending());
        EXPECT_FALSE(source->demand_active());

        track->RemoveSink(&sink);
    }

#if defined(__linux__) && !defined(__ANDROID__)
    namespace {
        class ScopedEnv final {
        public:
            ScopedEnv(const char* name, std::optional<std::string> value)
                : name_(name) {
                if (const char* current = std::getenv(name))
                    previous_ = std::string(current);
                if (value)
                    ::setenv(name, value->c_str(), 1);
                else
                    ::unsetenv(name);
            }
            ~ScopedEnv() {
                if (previous_)
                    ::setenv(name_, previous_->c_str(), 1);
                else
                    ::unsetenv(name_);
            }
            ScopedEnv(const ScopedEnv&) = delete;
            ScopedEnv& operator=(const ScopedEnv&) = delete;

        private:
            const char* name_;
            std::optional<std::string> previous_;
        };
    } // namespace

    TEST(DcaptureBridge, PortalAvailabilityRequiresWaylandSession) {
        ScopedEnv wayland("WAYLAND_DISPLAY", std::nullopt);
        ScopedEnv session("XDG_SESSION_TYPE", std::string("x11"));
        EXPECT_FALSE(dcapture_portal_available());
        EXPECT_TRUE(dcapture_sources(DesktopCaptureKind::Portal).empty());
    }
#endif

#if defined(__linux__) && !defined(__ANDROID__)
    namespace {
        class FakeDmaBufConverter final : public DmaBufConverter {
        public:
            enum class Mode
            {
                Ok,
                NoSlot,
                Error,
            };

            Mode mode = Mode::Ok;
            int calls = 0;
            FrameSize last_target{};
            PixelRect last_content{};
            int64_t last_pts_ns = 0;

            std::expected<webrtc::scoped_refptr<webrtc::VideoFrameBuffer>, std::string>
            convert(const DmaBufFrame& frame, FrameSize target, BgraVideoFrameView* thumbnail) override {
                ++calls;
                last_target = target;
                last_content = frame.content;
                last_pts_ns = frame.pts_ns;
                switch (mode) {
                    case Mode::Ok:
                        if (thumbnail)
                            thumbnail->width = 320;
                        return webrtc::scoped_refptr<webrtc::VideoFrameBuffer>(
                            webrtc::I420Buffer::Create(target.width, target.height));
                    case Mode::NoSlot:
                        return webrtc::scoped_refptr<webrtc::VideoFrameBuffer>{};
                    case Mode::Error:
                        return std::unexpected(std::string("EGL import error"));
                }
                LOG_ERROR() << "Unexpected FakeDmaBufConverter mode";
                return std::unexpected(std::string("invalid mode"));
            }
        };

        struct ScopedPipe final {
            int fds[2]{-1, -1};
            ScopedPipe() {
                if (::pipe(fds) != 0)
                    fds[0] = fds[1] = -1;
            }
            ~ScopedPipe() {
                if (fds[0] >= 0)
                    ::close(fds[0]);
                if (fds[1] >= 0)
                    ::close(fds[1]);
            }
            ScopedPipe(const ScopedPipe&) = delete;
            ScopedPipe& operator=(const ScopedPipe&) = delete;
        };
    } // namespace

    TEST(DcaptureBridge, DmaBufConversionReleasesWhileKeepAliveIsAliveAndHandlesNoSlotAndErrors) {
        FakeDmaBufConverter converter;
        auto alive = std::make_shared<int>(42);
        std::weak_ptr<int> weak_alive = alive;

        ::dcapture::DmaBufSurface surface{};
        surface.drm_format = 0x34325258u;
        surface.modifier = 0;
        surface.width = 1920;
        surface.height = 1080;
        surface.content = ::dcapture::Rect{100, 50, 801, 600};
        surface.plane_count = 1;
        surface.planes[0] = ::dcapture::DmaBufPlane{.fd = 7, .offset = 0, .stride = 1920 * 4};

        int release_calls = 0;
        int last_release_fd = 99;
        bool alive_during_release = false;

        ::dcapture::CapturedFrame frame{};
        frame.surface = surface;
        frame.keep_alive = std::move(alive);
        frame.on_gpu_consumed = [&](int fd) {
            ++release_calls;
            last_release_fd = fd;
            alive_during_release = !weak_alive.expired();
        };

        // 1. Success path with thumbnail and early-release ordering check.
        BgraVideoFrameView thumb{};
        auto ok = convert_dcapture_dmabuf(converter, surface, frame, {1280, 720}, &thumb);
        EXPECT_EQ(ok.status, DmaBufConvertOutcome::Status::Converted);
        ASSERT_TRUE(ok.frame);
        EXPECT_EQ(ok.frame->width(), 800);
        EXPECT_EQ(ok.frame->height(), 600);
        EXPECT_EQ(thumb.width, 320);
        EXPECT_EQ(release_calls, 1);
        EXPECT_EQ(last_release_fd, -1);
        EXPECT_TRUE(alive_during_release);

        // 2. Pool exhaustion (NoSlot) does not report Failed and still releases GPU surface.
        converter.mode = FakeDmaBufConverter::Mode::NoSlot;
        auto no_slot = convert_dcapture_dmabuf(converter, surface, frame, {1280, 720});
        EXPECT_EQ(no_slot.status, DmaBufConvertOutcome::Status::NoSlot);
        EXPECT_FALSE(no_slot.frame);
        EXPECT_EQ(release_calls, 2);

        // 3. Converter error reports Failed and still releases GPU surface.
        converter.mode = FakeDmaBufConverter::Mode::Error;
        auto failed = convert_dcapture_dmabuf(converter, surface, frame, {1280, 720});
        EXPECT_EQ(failed.status, DmaBufConvertOutcome::Status::Failed);
        EXPECT_EQ(failed.error, "EGL import error");
        EXPECT_EQ(release_calls, 3);

        // 4. Optional empty on_gpu_consumed callback works cleanly.
        converter.mode = FakeDmaBufConverter::Mode::Ok;
        frame.on_gpu_consumed = {};
        auto no_cb = convert_dcapture_dmabuf(converter, surface, frame, {1280, 720});
        EXPECT_EQ(no_cb.status, DmaBufConvertOutcome::Status::Converted);

        // 5. Explicit acquire_sync_fd waits for POLLIN before converting.
        ScopedPipe sync_pipe;
        ASSERT_GE(sync_pipe.fds[0], 0);
        const uint8_t byte = 1;
        ASSERT_EQ(::write(sync_pipe.fds[1], &byte, 1), 1);
        surface.acquire_sync_fd = sync_pipe.fds[0];
        auto synced = convert_dcapture_dmabuf(converter, surface, frame, {1280, 720});
        EXPECT_EQ(synced.status, DmaBufConvertOutcome::Status::Converted);

        // 6. Closed-peer sync fd (POLLHUP) fails cleanly without invoking converter and still releases.
        ScopedPipe closed_pipe;
        ASSERT_GE(closed_pipe.fds[0], 0);
        ::close(closed_pipe.fds[1]);
        closed_pipe.fds[1] = -1;
        frame.on_gpu_consumed = [&](int fd) {
            ++release_calls;
            last_release_fd = fd;
        };
        const int calls_before_hup = converter.calls;
        auto hup_surface = surface;
        hup_surface.acquire_sync_fd = closed_pipe.fds[0];
        auto hup = convert_dcapture_dmabuf(converter, hup_surface, frame, {1280, 720});
        EXPECT_EQ(hup.status, DmaBufConvertOutcome::Status::Failed);
        EXPECT_EQ(converter.calls, calls_before_hup);
        EXPECT_EQ(release_calls, 4);

        // 7. Malformed DMA-BUF, overflowing content rect, and huge timestamp are handled safely.
        const int calls_before_bad = converter.calls;
        auto malformed = surface;
        malformed.acquire_sync_fd = -1;
        malformed.plane_count = 0;
        auto bad = convert_dcapture_dmabuf(converter, malformed, frame, {1280, 720});
        EXPECT_EQ(bad.status, DmaBufConvertOutcome::Status::Failed);
        EXPECT_EQ(converter.calls, calls_before_bad);
        EXPECT_EQ(release_calls, 5);

        auto overflow_rect = surface;
        overflow_rect.acquire_sync_fd = -1;
        overflow_rect.content = ::dcapture::Rect{std::numeric_limits<int>::max(), 0, 100, 100};
        auto bad_rect = convert_dcapture_dmabuf(converter, overflow_rect, frame, {1280, 720});
        EXPECT_EQ(bad_rect.status, DmaBufConvertOutcome::Status::Failed);
        EXPECT_EQ(converter.calls, calls_before_bad);
        EXPECT_EQ(release_calls, 6);

        frame.timing.capture_ts_us = std::numeric_limits<int64_t>::max();
        auto big_ts_surface = surface;
        big_ts_surface.acquire_sync_fd = -1;
        auto big_ts = convert_dcapture_dmabuf(converter, big_ts_surface, frame, {1280, 720});
        EXPECT_EQ(big_ts.status, DmaBufConvertOutcome::Status::Converted);
        EXPECT_EQ(converter.last_pts_ns, -1);
    }
#endif

} // namespace
