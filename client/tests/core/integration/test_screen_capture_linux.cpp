#include "media/media_config.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/gpu/linux/ffmpeg_frames.hpp"
#include "media/video/screen/capture_preview.hpp"
#include "media/video/screen/video_source.hpp"

#include "wait_helpers.hpp"

#include "api/make_ref_counted.h"
#include "api/video/video_frame.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string_view>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using namespace std::chrono_literals;

    enum class Color : char
    {
        Other = '-',
        Red = 'R',
        Blue = 'B'
    };

    Color chroma(uint8_t u, uint8_t v) { return v > 220 ? Color::Red : u > 220 ? Color::Blue : Color::Other; }

    class Outgoing final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
    public:
        explicit Outgoing(bool native)
            : native_(native) {}

        void OnFrame(const webrtc::VideoFrame& frame) override {
            if (native_)
                ASSERT_EQ(frame.video_frame_buffer()->type(), webrtc::VideoFrameBuffer::Type::kNative);
            ASSERT_EQ(frame.width(), 1280);
            ASSERT_EQ(frame.height(), 720);
            const auto buffer = frame.video_frame_buffer()->ToI420();
            ASSERT_TRUE(buffer);
            color = chroma(buffer->DataU()[5 * buffer->StrideU() + 5], buffer->DataV()[5 * buffer->StrideV() + 5]);
            ++count;
        }

        std::atomic<Color> color{Color::Other};
        std::atomic<int> count{0};

    private:
        const bool native_;
    };

    Color sample(const GpuVideoFrameView& frame) {
        const auto pixels = read_back(frame);
        if (!pixels || pixels->format != DecodedVideoFormat::Nv12)
            return Color::Other;
        const auto* uv = pixels->u + pixels->u_stride * 5 + 10;
        return chroma(uv[0], uv[1]);
    }

    Color sample(const BgraVideoFrameView& pixels) {
        const auto* pixel = pixels.data + pixels.stride * 10 + 40;
        if (pixel[2] > 240 && pixel[0] < 15)
            return Color::Red;
        if (pixel[0] > 240 && pixel[2] < 15)
            return Color::Blue;
        return Color::Other;
    }

    TEST(ScreenPreview, DISABLED_VirtualDesktopCapture) {
        ASSERT_TRUE(std::filesystem::is_fifo("paint"));
        std::ofstream paint("paint");
        ASSERT_TRUE(paint);
        const auto* session = std::getenv("DRISCORD_TEST_DESKTOP");
        ASSERT_NE(session, nullptr);
        const bool wayland = std::string_view(session) == "wayland";
        if (wayland) {
            ASSERT_EQ(std::getenv("DISPLAY"), nullptr);
            ASSERT_TRUE(DesktopVideoSource::portal_available());
        } else {
            ASSERT_STREQ(session, "x11");
        }
        const auto kind = wayland ? DesktopCaptureKind::Portal : DesktopCaptureKind::Screen;
        const auto sources = DesktopVideoSource::sources(kind);
        ASSERT_FALSE(sources.empty());

        const auto* node = std::getenv("DRISCORD_TEST_GPU");
        const auto adapter = node ? device_number(node) : 0;
        if (node)
            ASSERT_NE(adapter, 0);
        Outgoing outgoing(node != nullptr);
        std::optional<GpuVideoFrameView> held_gpu;
        std::atomic<Color> local{Color::Other}, remote{Color::Other};
        std::atomic<bool> failed{false}, reused{false};
        std::optional<BgraVideoFrameView> held_local, held_remote;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [&](std::string message) {
                failed = true;
                ADD_FAILURE() << message;
            },
            [] {},
            [](bool) {},
            [&](PreviewMode mode, VideoFrameView frame) {
                if (auto* gpu = std::get_if<GpuVideoFrameView>(&frame)) {
                    ASSERT_TRUE(node);
                    ASSERT_EQ(mode, PreviewMode::FullResolution);
                    ASSERT_EQ(gpu->width, 1280);
                    ASSERT_EQ(gpu->height, 720);
                    local = sample(*gpu);
                    if (local == Color::Red && !held_gpu)
                        held_gpu = *gpu;
                    return;
                }
                ASSERT_TRUE(std::holds_alternative<BgraVideoFrameView>(frame));
                const auto& pixels = std::get<BgraVideoFrameView>(frame);
                ASSERT_TRUE(pixels.keep_alive);
                if (mode == PreviewMode::Remote) {
                    auto thumbnail = driscord::media::detail::stream_thumbnail(pixels);
                    ASSERT_TRUE(thumbnail);
                    ASSERT_EQ(thumbnail->width, kRemotePreviewMaxWidth);
                    ASSERT_EQ(thumbnail->height, kRemotePreviewMaxHeight);
                    remote = sample(*thumbnail);
                    if (remote == Color::Red) {
                        if (!held_remote)
                            held_remote = *thumbnail;
                        else if (held_remote->data == thumbnail->data)
                            reused = true;
                    }
                } else {
                    ASSERT_FALSE(node);
                    ASSERT_EQ(mode, PreviewMode::FullResolution);
                    ASSERT_EQ(pixels.width, 1280);
                    ASSERT_EQ(pixels.height, 720);
                    local = sample(pixels);
                    if (local == Color::Red && !held_local)
                        held_local = pixels;
                }
            },
            [=](auto) -> std::optional<HardwareDevice> {
                if (!node)
                    return std::nullopt;
                HardwareDevice device;
                device.device.ordinal = 0;
                device.name = node;
                return device;
            },
            [=] { return adapter; });
        auto* track = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
        track->AddOrUpdateSink(&outgoing, webrtc::VideoSinkWants{});
        const bool cold = std::getenv("DRISCORD_TEST_STATIC_START") != nullptr;
        const auto start = [&](Color current, const char* color) {
            const int before = outgoing.count.load();
            if (!source->start_capture(kind, sources.front().id, 60, 1280, 720, kDefaultWindowCaptureMethod))
                return false;
            if (node)
                source->begin_capture_metrics();
            // Keep the desktop untouched in the cold-start probe, even on restart.
            const auto received = [&] { return failed || outgoing.count.load() != before; };
            const bool ready = test_util::wait_until(
                [&] {
                    if (received())
                        return true;
                    if (!cold)
                        paint << "#303030" << std::endl;
                    return false;
                },
                4s,
                200ms);
            if (cold && ready && !failed)
                EXPECT_EQ(outgoing.color.load(), current);
            paint << color << std::endl;
            if (!ready && cold) {
                const bool recovered = test_util::wait_until(received, 2s) && !failed;
                ADD_FAILURE() << "No initial frame on idle desktop. Recovered after repaint: " << recovered;
            }
            return ready && !failed;
        };
        const auto wait_color = [&](Color expected, Color expected_local, Color expected_remote) {
            const bool arrived = test_util::wait_until(
                [&] {
                    return failed ||
                           (local == expected_local && remote == expected_remote && outgoing.color == expected);
                },
                6s);
            if (arrived && !failed)
                return testing::AssertionSuccess();
            return testing::AssertionFailure()
                   << "local " << static_cast<char>(local.load()) << ", remote " << static_cast<char>(remote.load())
                   << ", outgoing frames " << outgoing.count.load();
        };
        const auto check_metrics = [&] {
            if (node) {
                const auto metrics = source->finish_capture_metrics();
                ASSERT_TRUE(metrics);
                EXPECT_GT(metrics->converted, 0u);
                EXPECT_EQ(metrics->conversion_failed, 0u);
            }
        };
        const auto exercise = [&] {
            source->set_local_preview_fps(60);
            source->set_preview_enabled(true, true);
            // The GPU pass inherits the blue desktop left by the software pass.
            ASSERT_TRUE(start(node ? Color::Blue : Color::Other, "#ff0000"));
            ASSERT_TRUE(wait_color(Color::Red, Color::Red, Color::Other));
            // No new damage until a late viewer has received the static image.
            source->set_remote_preview_enabled(true);
            ASSERT_TRUE(wait_color(Color::Red, Color::Red, Color::Red));
            if (wayland)
                ASSERT_TRUE(test_util::wait_until([&] { return reused.load(); }, 2s));
            paint << "#0000ff" << std::endl;
            ASSERT_TRUE(wait_color(Color::Blue, Color::Blue, Color::Blue));
            source->set_preview_enabled(false);
            paint << "#ff0000" << std::endl;
            ASSERT_TRUE(wait_color(Color::Red, Color::Blue, Color::Red));
            check_metrics();
            source->stop_capture();
            local = remote = Color::Other;
            ASSERT_TRUE(start(Color::Red, "#0000ff"));
            ASSERT_TRUE(wait_color(Color::Blue, Color::Other, Color::Blue));
            check_metrics();
        };
        exercise();
        source->stop_capture();
        track->RemoveSink(&outgoing);
        if (HasFailure())
            return;
        if (node) {
            ASSERT_TRUE(held_gpu);
            EXPECT_EQ(sample(*held_gpu), Color::Red);
        } else {
            ASSERT_TRUE(held_local);
            EXPECT_EQ(sample(*held_local), Color::Red);
        }
        ASSERT_TRUE(held_remote);
        EXPECT_EQ(sample(*held_remote), Color::Red);
    }
} // namespace
