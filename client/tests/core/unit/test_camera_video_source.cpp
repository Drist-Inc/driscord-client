#include "media/audio/playback/sinks.hpp"
#include "media/media_config.hpp"
#include "media/video/camera/video_source.hpp"
#include "media/video/screen/capture_preview.hpp"
#include "media/video/screen/video_source.hpp"
#include "media/video/sinks.hpp"

#include "config.hpp"

#include "api/make_ref_counted.h"
#include "api/video/nv12_buffer.h"
#include "api/video/video_frame.h"
#include "api/video/video_sink_interface.h"
#include "common_video/include/video_frame_buffer.h"
#include "rtc_base/thread.h"
#include "rtc_base/time_utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace {

    using driscord::media::CameraFrameView;
    using driscord::media::CameraPixelFormat;
    using driscord::media::detail::CameraVideoSource;
    using driscord::media::detail::DesktopVideoSource;
    using namespace std::chrono_literals;

    driscord::media::BgraVideoFrameView rgb(const driscord::media::VideoFrameView& frame) {
        return std::get<driscord::media::BgraVideoFrameView>(frame);
    }

    struct Pixel {
        int y = 0;
        int u = 0;
        int v = 0;
    };

    class LastFrame final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
    public:
        void OnFrame(const webrtc::VideoFrame& frame) override {
            std::scoped_lock lock(mutex_);
            ++count_;
            width_ = frame.width();
            height_ = frame.height();
            rotation_ = frame.rotation();
            color_space_ = frame.color_space();
            const auto i420 = frame.video_frame_buffer()->ToI420();
            const int x = i420->width() / 2;
            const int y = i420->height() / 2;
            pixel_ = Pixel{
                i420->DataY()[y * i420->StrideY() + x],
                i420->DataU()[(y / 2) * i420->StrideU() + x / 2],
                i420->DataV()[(y / 2) * i420->StrideV() + x / 2],
            };
        }

        int count() const {
            std::scoped_lock lock(mutex_);
            return count_;
        }
        Pixel pixel() const {
            std::scoped_lock lock(mutex_);
            return pixel_;
        }
        std::pair<int, int> size() const {
            std::scoped_lock lock(mutex_);
            return {width_, height_};
        }
        std::optional<webrtc::ColorSpace> color_space() const {
            std::scoped_lock lock(mutex_);
            return color_space_;
        }
        webrtc::VideoRotation rotation() const {
            std::scoped_lock lock(mutex_);
            return rotation_;
        }

    private:
        mutable std::mutex mutex_;
        int count_ = 0;
        int width_ = 0;
        int height_ = 0;
        webrtc::VideoRotation rotation_ = webrtc::kVideoRotation_0;
        Pixel pixel_;
        std::optional<webrtc::ColorSpace> color_space_;
    };

    struct Frame {
        std::vector<std::vector<uint8_t>> planes;
        CameraFrameView view;
    };

    constexpr int kWidth = 64;
    constexpr int kHeight = 48;

    void point_at_planes(Frame& frame) {
        for (size_t i = 0; i < frame.planes.size(); ++i) {
            frame.view.planes[i] = frame.planes[i].data();
            frame.view.plane_sizes[i] = frame.planes[i].size();
        }
    }

    Frame planar(CameraPixelFormat format, Pixel pixel) {
        Frame frame;
        frame.view.format = format;
        frame.view.width = kWidth;
        frame.view.height = kHeight;
        const auto chroma = static_cast<size_t>(kWidth / 2) * (kHeight / 2);
        const auto luma = static_cast<size_t>(kWidth) * kHeight;
        switch (format) {
            case CameraPixelFormat::I420:
            case CameraPixelFormat::Yv12: {
                const bool swapped = format == CameraPixelFormat::Yv12;
                frame.planes = {std::vector<uint8_t>(luma, static_cast<uint8_t>(pixel.y)),
                                std::vector<uint8_t>(chroma, static_cast<uint8_t>(swapped ? pixel.v : pixel.u)),
                                std::vector<uint8_t>(chroma, static_cast<uint8_t>(swapped ? pixel.u : pixel.v))};
                frame.view.strides = {kWidth, kWidth / 2, kWidth / 2};
                point_at_planes(frame);
                return frame;
            }
            case CameraPixelFormat::Nv12:
            case CameraPixelFormat::Nv21: {
                std::vector<uint8_t> interleaved(chroma * 2);
                for (size_t i = 0; i < chroma; ++i) {
                    const bool nv21 = format == CameraPixelFormat::Nv21;
                    interleaved[i * 2] = static_cast<uint8_t>(nv21 ? pixel.v : pixel.u);
                    interleaved[i * 2 + 1] = static_cast<uint8_t>(nv21 ? pixel.u : pixel.v);
                }
                frame.planes = {std::vector<uint8_t>(luma, static_cast<uint8_t>(pixel.y)), std::move(interleaved)};
                frame.view.strides = {kWidth, kWidth, 0};
                point_at_planes(frame);
                return frame;
            }
            case CameraPixelFormat::Yuy2:
            case CameraPixelFormat::Uyvy: {
                std::vector<uint8_t> packed(luma * 2);
                for (size_t i = 0; i < luma / 2; ++i) {
                    const auto y = static_cast<uint8_t>(pixel.y);
                    const auto u = static_cast<uint8_t>(pixel.u);
                    const auto v = static_cast<uint8_t>(pixel.v);
                    if (format == CameraPixelFormat::Yuy2) {
                        packed[i * 4] = y;
                        packed[i * 4 + 1] = u;
                        packed[i * 4 + 2] = y;
                        packed[i * 4 + 3] = v;
                    } else {
                        packed[i * 4] = u;
                        packed[i * 4 + 1] = y;
                        packed[i * 4 + 2] = v;
                        packed[i * 4 + 3] = y;
                    }
                }
                frame.planes = {std::move(packed)};
                frame.view.strides = {kWidth * 2, 0, 0};
                point_at_planes(frame);
                return frame;
            }
            case CameraPixelFormat::Bgra:
            case CameraPixelFormat::Rgba:
            case CameraPixelFormat::Argb:
            case CameraPixelFormat::Abgr:
                ADD_FAILURE() << "not a YUV format: " << static_cast<int>(format);
                return frame;
        }
        ADD_FAILURE() << "unknown pixel format " << static_cast<int>(format);
        return frame;
    }

    std::array<uint8_t, 4> rgb_bytes(CameraPixelFormat format, uint8_t r, uint8_t g, uint8_t b) {
        switch (format) {
            case CameraPixelFormat::Bgra:
                return {b, g, r, 255};
            case CameraPixelFormat::Rgba:
                return {r, g, b, 255};
            case CameraPixelFormat::Argb:
                return {255, r, g, b};
            case CameraPixelFormat::Abgr:
                return {255, b, g, r};
            case CameraPixelFormat::I420:
            case CameraPixelFormat::Yv12:
            case CameraPixelFormat::Nv12:
            case CameraPixelFormat::Nv21:
            case CameraPixelFormat::Yuy2:
            case CameraPixelFormat::Uyvy:
            case CameraPixelFormat::Mjpeg:
                ADD_FAILURE() << "not a packed RGB format: " << static_cast<int>(format);
                return {};
        }
        ADD_FAILURE() << "unknown pixel format " << static_cast<int>(format);
        return {};
    }

    Frame packed_rgb(CameraPixelFormat format, uint8_t r, uint8_t g, uint8_t b) {
        Frame frame;
        frame.view.format = format;
        frame.view.width = kWidth;
        frame.view.height = kHeight;
        const auto pixel = rgb_bytes(format, r, g, b);
        std::vector<uint8_t> bytes(static_cast<size_t>(kWidth) * kHeight * 4);
        for (size_t i = 0; i < bytes.size(); ++i) {
            bytes[i] = pixel[i % 4];
        }
        frame.planes = {std::move(bytes)};
        frame.view.planes[0] = frame.planes[0].data();
        frame.view.plane_sizes[0] = frame.planes[0].size();
        frame.view.strides[0] = kWidth * 4;
        return frame;
    }

    class CameraVideoSourceTest : public ::testing::Test {
    protected:
        CameraVideoSourceTest() { as_source()->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{}); }
        ~CameraVideoSourceTest() override { as_source()->RemoveSink(&sink); }

        webrtc::VideoTrackSourceInterface* as_source() { return source.get(); }

        bool submit(const CameraFrameView& view) {
            std::this_thread::sleep_for(40ms);
            return source->submit(view);
        }

        webrtc::scoped_refptr<CameraVideoSource> source = webrtc::make_ref_counted<CameraVideoSource>();
        LastFrame sink;
    };

    TEST_F(CameraVideoSourceTest, EveryYuvLayoutGivesTheSamePicture) {
        const Pixel pixel{120, 60, 200};
        for (const auto format : {CameraPixelFormat::I420,
                                  CameraPixelFormat::Yv12,
                                  CameraPixelFormat::Nv12,
                                  CameraPixelFormat::Nv21,
                                  CameraPixelFormat::Yuy2,
                                  CameraPixelFormat::Uyvy}) {
            const auto frame = planar(format, pixel);
            ASSERT_TRUE(submit(frame.view)) << static_cast<int>(format);
            const auto out = sink.pixel();
            EXPECT_EQ(out.y, pixel.y) << static_cast<int>(format);
            EXPECT_EQ(out.u, pixel.u) << static_cast<int>(format);
            EXPECT_EQ(out.v, pixel.v) << static_cast<int>(format);
        }
    }

    constexpr uint8_t kRedJpeg64x48[] = {
        0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01,
        0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x03, 0x02, 0x02, 0x03, 0x02, 0x02, 0x03, 0x03, 0x03, 0x03, 0x04,
        0x03, 0x03, 0x04, 0x05, 0x08, 0x05, 0x05, 0x04, 0x04, 0x05, 0x0a, 0x07, 0x07, 0x06, 0x08, 0x0c, 0x0a, 0x0c,
        0x0c, 0x0b, 0x0a, 0x0b, 0x0b, 0x0d, 0x0e, 0x12, 0x10, 0x0d, 0x0e, 0x11, 0x0e, 0x0b, 0x0b, 0x10, 0x16, 0x10,
        0x11, 0x13, 0x14, 0x15, 0x15, 0x15, 0x0c, 0x0f, 0x17, 0x18, 0x16, 0x14, 0x18, 0x12, 0x14, 0x15, 0x14, 0xff,
        0xdb, 0x00, 0x43, 0x01, 0x03, 0x04, 0x04, 0x05, 0x04, 0x05, 0x09, 0x05, 0x05, 0x09, 0x14, 0x0d, 0x0b, 0x0d,
        0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
        0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
        0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0xff, 0xc0, 0x00, 0x11,
        0x08, 0x00, 0x30, 0x00, 0x40, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00,
        0x15, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x08, 0xff, 0xc4, 0x00, 0x14, 0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xc4, 0x00, 0x16, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x09, 0xff, 0xc4, 0x00, 0x14, 0x11, 0x01,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xda,
        0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0x9d, 0x00, 0x43, 0x1a, 0xa6, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0xff, 0xd9,
    };

    TEST_F(CameraVideoSourceTest, MjpegDecodesStraightToI420) {
        CameraFrameView view;
        view.format = CameraPixelFormat::Mjpeg;
        view.width = kWidth;
        view.height = kHeight;
        view.planes[0] = kRedJpeg64x48;
        view.plane_sizes[0] = sizeof(kRedJpeg64x48);
        ASSERT_TRUE(submit(view));
        const auto out = sink.pixel();
        EXPECT_NEAR(out.y, 76, 3);
        EXPECT_NEAR(out.u, 85, 3);
        EXPECT_NEAR(out.v, 255, 3);
        view.width = kWidth * 2;
        EXPECT_FALSE(submit(view));
        view.width = kWidth;
        view.plane_sizes[0] = 0;
        EXPECT_FALSE(submit(view));
    }

    TEST_F(CameraVideoSourceTest, Nv12StaysNv12ThroughAdaptation) {
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> last;
        class Keep final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
        public:
            explicit Keep(webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& out)
                : out_(out) {}
            void OnFrame(const webrtc::VideoFrame& frame) override { out_ = frame.video_frame_buffer(); }

        private:
            webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& out_;
        } keep(last);
        as_source()->AddOrUpdateSink(&keep, webrtc::VideoSinkWants{});
        const auto frame = planar(CameraPixelFormat::Nv12, {120, 60, 200});
        ASSERT_TRUE(submit(frame.view));
        ASSERT_TRUE(last);
        EXPECT_EQ(last->type(), webrtc::VideoFrameBuffer::Type::kNV12);
        as_source()->RemoveSink(&keep);
        EXPECT_EQ(sink.pixel().y, 120);
    }

    TEST(CameraVideoSourcePlanarAdapt, DirectI420AndYv12AdaptationPreservesChromaAndGeometryWithoutDoubleScaling) {
        constexpr int src_w = 160;
        constexpr int src_h = 120;
        constexpr int max_w = 80;
        constexpr int max_h = 60;
        const int cw = src_w / 2;
        const int ch = src_h / 2;
        const int y_stride = src_w + 16;
        const int c_stride = cw + 8;

        for (const auto format : {CameraPixelFormat::I420, CameraPixelFormat::Yv12}) {
            SCOPED_TRACE(static_cast<int>(format));
            auto source = webrtc::make_ref_counted<CameraVideoSource>(max_w * max_h, 1'000'000);
            LastFrame out_sink;
            auto* track = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
            track->AddOrUpdateSink(&out_sink, webrtc::VideoSinkWants{});

            // Paint a bright center patch surrounded by a dark border so wrong crop origins or double-scaling bleed
            // immediately shows up in the output center pixel.
            std::vector<uint8_t> y(static_cast<size_t>(y_stride) * src_h, 0xFF);
            std::vector<uint8_t> u(static_cast<size_t>(c_stride) * ch, 0xFF);
            std::vector<uint8_t> v(static_cast<size_t>(c_stride) * ch, 0xFF);
            for (int r = 0; r < src_h; ++r) {
                uint8_t* row = y.data() + static_cast<size_t>(r) * y_stride;
                for (int c = 0; c < src_w; ++c) {
                    const bool in_center = (r >= 40 && r < 80 && c >= 48 && c < 112);
                    row[c] = in_center ? 145 : 24;
                }
            }
            for (int r = 0; r < ch; ++r) {
                uint8_t* u_row = u.data() + static_cast<size_t>(r) * c_stride;
                uint8_t* v_row = v.data() + static_cast<size_t>(r) * c_stride;
                for (int c = 0; c < cw; ++c) {
                    const bool in_center = (r >= 20 && r < 40 && c >= 24 && c < 56);
                    u_row[c] = in_center ? 55 : 128;
                    v_row[c] = in_center ? 215 : 128;
                }
            }

            const bool yv12 = format == CameraPixelFormat::Yv12;
            CameraFrameView view{
                .format = format,
                .width = src_w,
                .height = src_h,
                .planes = {y.data(), (yv12 ? v : u).data(), (yv12 ? u : v).data()},
                .strides = {y_stride, c_stride, c_stride},
                .plane_sizes = {y.size(), (yv12 ? v : u).size(), (yv12 ? u : v).size()},
            };
            ASSERT_TRUE(source->submit(view));
            EXPECT_EQ(out_sink.count(), 1);
            EXPECT_EQ(out_sink.size(), (std::pair{max_w, max_h}));
            const auto px = out_sink.pixel();
            EXPECT_EQ(px.y, 145);
            EXPECT_EQ(px.u, 55);
            EXPECT_EQ(px.v, 215);

            // Asymmetric crop (request narrower vertical aspect via VideoSinkWants::resolutions) must crop vertically
            // around the center without shifting the bright center patch or swapping YV12 chroma.
            webrtc::VideoSinkWants crop_wants;
            crop_wants.max_pixel_count = 80 * 44;
            crop_wants.target_pixel_count = 80 * 44;
            crop_wants.resolutions = {webrtc::VideoSinkWants::FrameSize(80, 44)};
            track->AddOrUpdateSink(&out_sink, crop_wants);
            // Advance past coarse Windows/Wine clock ticks so VideoAdapter sees a strictly newer timestamp.
            std::this_thread::sleep_for(5ms);
            ASSERT_TRUE(source->submit(view));
            EXPECT_EQ(out_sink.count(), 2);
            const auto cropped_size = out_sink.size();
            EXPECT_EQ(cropped_size, (std::pair{60, 42}));
            // Verify output aspect ratio actually changed from 4:3 (asymmetric crop applied).
            EXPECT_NE(cropped_size.first * src_h, cropped_size.second * src_w);
            const auto cropped = out_sink.pixel();
            // Fractional kFilterBox weights can round by 1 LSB while dark borders (24, 128, 128) are >70 away.
            EXPECT_NEAR(cropped.y, 145, 1);
            EXPECT_NEAR(cropped.u, 55, 1);
            EXPECT_NEAR(cropped.v, 215, 1);

            track->RemoveSink(&out_sink);
        }
    }

    TEST_F(CameraVideoSourceTest, EveryRgbByteOrderGivesTheSameBt709Colour) {
        struct Case {
            uint8_t r, g, b;
            Pixel expected;
        };
        const Case cases[] = {
            {255, 255, 255, {235, 128, 128}},
            {0, 0, 0, {16, 128, 128}},
            {255, 0, 0, {63, 102, 240}},
        };
        for (const auto format :
             {CameraPixelFormat::Bgra, CameraPixelFormat::Rgba, CameraPixelFormat::Argb, CameraPixelFormat::Abgr}) {
            for (const auto& c : cases) {
                const auto frame = packed_rgb(format, c.r, c.g, c.b);
                ASSERT_TRUE(submit(frame.view)) << static_cast<int>(format);
                const auto out = sink.pixel();
                EXPECT_NEAR(out.y, c.expected.y, 1) << static_cast<int>(format);
                EXPECT_NEAR(out.u, c.expected.u, 1) << static_cast<int>(format);
                EXPECT_NEAR(out.v, c.expected.v, 1) << static_cast<int>(format);
            }
        }
    }

    TEST_F(CameraVideoSourceTest, RgbFramesAreTaggedBt709LimitedAndYuvPassesUntagged) {
        const auto rgb = packed_rgb(CameraPixelFormat::Bgra, 10, 20, 30);
        ASSERT_TRUE(submit(rgb.view));
        const auto space = sink.color_space();
        ASSERT_TRUE(space.has_value());
        EXPECT_EQ(space->matrix(), webrtc::ColorSpace::MatrixID::kBT709);
        EXPECT_EQ(space->primaries(), webrtc::ColorSpace::PrimaryID::kBT709);
        EXPECT_EQ(space->transfer(), webrtc::ColorSpace::TransferID::kBT709);
        EXPECT_EQ(space->range(), webrtc::ColorSpace::RangeID::kLimited);

        const auto yuv = planar(CameraPixelFormat::I420, {100, 128, 128});
        ASSERT_TRUE(submit(yuv.view));
        EXPECT_FALSE(sink.color_space().has_value());
    }

    class ScreenVideoSourceTest : public ::testing::Test {
    protected:
        ScreenVideoSourceTest() { as_source()->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{}); }
        ~ScreenVideoSourceTest() override { as_source()->RemoveSink(&sink); }

        webrtc::VideoTrackSourceInterface* as_source() { return source.get(); }

        struct CpuFrame {
            std::vector<uint8_t> pixels;
            ::dcapture::CapturedFrame frame{};

            [[nodiscard]] const ::dcapture::CpuBgraSurface& surface() const {
                return std::get<::dcapture::CpuBgraSurface>(frame.surface);
            }
        };

        static CpuFrame cpu_frame(uint8_t value) {
            CpuFrame out;
            out.pixels.assign(static_cast<size_t>(kWidth) * kHeight * 4, value);
            out.frame.surface = ::dcapture::CpuBgraSurface{
                .data = out.pixels.data(),
                .stride = kWidth * 4,
                .width = kWidth,
                .height = kHeight,
            };
            return out;
        }

        webrtc::scoped_refptr<DesktopVideoSource> source =
            webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {}, [] {});
        LastFrame sink;
    };

    TEST_F(ScreenVideoSourceTest, ScreenFramesAreBt709) {
        std::vector<uint8_t> bytes(static_cast<size_t>(kWidth) * kHeight * 4, 255);
        ASSERT_TRUE(source->submit_bgra(bytes, kWidth, kHeight, kWidth * 4, 1'000'000));
        const auto out = sink.pixel();
        EXPECT_NEAR(out.y, 235, 1);
        EXPECT_NEAR(out.u, 128, 1);
        const auto space = sink.color_space();
        ASSERT_TRUE(space.has_value());
        EXPECT_EQ(space->matrix(), webrtc::ColorSpace::MatrixID::kBT709);
        EXPECT_EQ(space->range(), webrtc::ColorSpace::RangeID::kLimited);
    }

    TEST_F(ScreenVideoSourceTest, DisplacedSurfaceCanReadSourceStateDuringRelease) {
        auto pixels = webrtc::I420Buffer::Create(kWidth, kHeight);
        webrtc::I420Buffer::SetBlack(pixels.get());
        auto released = std::make_shared<bool>(false);
        auto frame = webrtc::WrapI420Buffer(kWidth,
                                            kHeight,
                                            pixels->DataY(),
                                            pixels->StrideY(),
                                            pixels->DataU(),
                                            pixels->StrideU(),
                                            pixels->DataV(),
                                            pixels->StrideV(),
                                            [capture = source.get(), pixels, released] {
                                                EXPECT_FALSE(capture->refresh_pending());
                                                *released = true;
                                            });
        ASSERT_TRUE(source->submit_native(frame, 1'000'000));
        frame = nullptr;
        EXPECT_FALSE(*released);
        ASSERT_TRUE(source->submit_native(pixels, 2'000'000));
        EXPECT_TRUE(*released);
    }

    TEST_F(ScreenVideoSourceTest, SummarySeparatesFreshFramesHeldRepeatsAndAdaptationDrops) {
        const std::vector<uint8_t> pixels(static_cast<size_t>(kWidth) * kHeight * 4, 255);
        ASSERT_TRUE(source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 1'000'000));
        webrtc::VideoSinkWants paused;
        paused.max_framerate_fps = 0;
        as_source()->AddOrUpdateSink(&sink, paused);
        ASSERT_FALSE(source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 2'000'000));
        as_source()->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});
        source->RequestRefreshFrame();
        source->repeat_idle_frame(3'000'000);
        ASSERT_EQ(sink.count(), 2);
        testing::internal::CaptureStdout();
        source->stop_capture();
        const auto log = testing::internal::GetCapturedStdout();
        EXPECT_NE(log.find("final=1"), std::string::npos);
        EXPECT_NE(log.find("path=CPU"), std::string::npos);
        EXPECT_NE(log.find("fresh_frames=2 repeated_frames=1 forwarded_frames=2"), std::string::npos);
        EXPECT_NE(log.find("dropped_fps_limit=unavailable dropped_adaptation=1"), std::string::npos);
        EXPECT_NE(log.find("dropped_no_buffer=0 dropped_conversion=0"), std::string::npos);
        EXPECT_NE(log.find("total_fresh_frames=2 total_repeated_frames=1 total_forwarded_frames=2"), std::string::npos);
        EXPECT_EQ(log.find("last_fresh_age_ms=unavailable"), std::string::npos);
    }

    TEST_F(ScreenVideoSourceTest, FreshFramesAt120FpsBypassTheIdleHeartbeat) {
        auto pixels = webrtc::I420Buffer::Create(kWidth, kHeight);
        std::memset(pixels->MutableDataU(), 128, pixels->StrideU() * (kHeight / 2));
        std::memset(pixels->MutableDataV(), 128, pixels->StrideV() * (kHeight / 2));
        for (int i = 0; i < 120; ++i) {
            const int luma = 32 + i;
            std::memset(pixels->MutableDataY(), luma, pixels->StrideY() * kHeight);
            ASSERT_TRUE(source->submit_native(pixels, 1'000'000 + static_cast<int64_t>(i) * 1'000'000 / 120));
            EXPECT_EQ(sink.count(), i + 1);
            EXPECT_EQ(sink.pixel().y, luma);
        }
    }

    TEST_F(ScreenVideoSourceTest, RefreshRequestsDoNotPublishFromTheRequestingThread) {
        const std::vector<uint8_t> bytes(static_cast<size_t>(kWidth) * kHeight * 4, 255);
        ASSERT_TRUE(source->submit_bgra(bytes, kWidth, kHeight, kWidth * 4, 1'000'000));
        std::thread requester([&] {
            for (int i = 0; i < 20; ++i) as_source()->RequestRefreshFrame();
        });
        requester.join();
        EXPECT_EQ(sink.count(), 1);
        ASSERT_TRUE(source->submit_bgra(bytes, kWidth, kHeight, kWidth * 4, 2'000'000));
        EXPECT_EQ(sink.count(), 2);
    }

    TEST_F(ScreenVideoSourceTest, AStaticNativeCaptureRefreshesTheNewestRejectedPixelsAndGeometry) {
        for (const bool had_accepted_frame : {false, true}) {
            SCOPED_TRACE(had_accepted_frame);
            auto capture = webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {}, [] {});
            LastFrame outgoing;
            auto* track_source = static_cast<webrtc::VideoTrackSourceInterface*>(capture.get());
            track_source->AddOrUpdateSink(&outgoing, webrtc::VideoSinkWants{});
            if (had_accepted_frame) {
                auto previous = webrtc::I420Buffer::Create(kWidth, kHeight);
                std::memset(previous->MutableDataY(), 42, previous->StrideY() * kHeight);
                std::memset(previous->MutableDataU(), 128, previous->StrideU() * (kHeight / 2));
                std::memset(previous->MutableDataV(), 128, previous->StrideV() * (kHeight / 2));
                ASSERT_TRUE(capture->submit_native(previous, 1'000'000));
            }

            webrtc::VideoSinkWants paused;
            paused.max_framerate_fps = 0;
            track_source->AddOrUpdateSink(&outgoing, paused);
            constexpr int latest_width = 96;
            constexpr int latest_height = 72;
            auto latest = webrtc::I420Buffer::Create(latest_width, latest_height);
            std::memset(latest->MutableDataY(), 147, latest->StrideY() * latest_height);
            std::memset(latest->MutableDataU(), 119, latest->StrideU() * (latest_height / 2));
            std::memset(latest->MutableDataV(), 139, latest->StrideV() * (latest_height / 2));
            ASSERT_FALSE(capture->submit_native(latest, 2'000'000));
            const int accepted_before_resume = had_accepted_frame ? 1 : 0;
            ASSERT_EQ(outgoing.count(), accepted_before_resume);

            track_source->AddOrUpdateSink(&outgoing, webrtc::VideoSinkWants{});
            track_source->RequestRefreshFrame();
            // A refresh without the new surface must not replay the superseded capture.
            capture->repeat_idle_frame(2'500'000);
            EXPECT_EQ(outgoing.count(), accepted_before_resume);
            EXPECT_TRUE(capture->refresh_pending());
            // WGC has no new frame after the rejected capture, but still owns its latest texture.
            capture->repeat_idle_frame(3'000'000, latest);
            ASSERT_EQ(outgoing.count(), accepted_before_resume + 1);
            EXPECT_EQ(outgoing.size(), (std::pair{latest_width, latest_height}));
            EXPECT_EQ(outgoing.pixel().y, 147);
            EXPECT_EQ(outgoing.pixel().u, 119);
            EXPECT_EQ(outgoing.pixel().v, 139);
            capture->repeat_idle_frame(4'000'000, latest);
            EXPECT_EQ(outgoing.count(), accepted_before_resume + 1);
            track_source->RemoveSink(&outgoing);
        }
    }

    TEST(ScreenPreview, RgbPixelsAreOwnedAndDoNotPassThroughYuv) {
        std::vector<driscord::media::BgraVideoFrameView> previews;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [](std::string) {},
            [] {},
            [](bool) {},
            [&previews](auto, auto frame) { previews.push_back(rgb(frame)); });
        LastFrame outgoing;
        auto* track_source = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
        track_source->AddOrUpdateSink(&outgoing, webrtc::VideoSinkWants{});
        source->set_preview_enabled(true);
        std::vector<uint8_t> pixels(kWidth * kHeight * 4);
        for (size_t i = 0; i < pixels.size(); i += 4) {
            pixels[i] = 37;
            pixels[i + 1] = 56;
            pixels[i + 2] = 91;
            pixels[i + 3] = 0;
        }
        ASSERT_TRUE(source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 1'000'000));
        ASSERT_EQ(previews.size(), 1u);
        ASSERT_TRUE(previews[0].keep_alive);
        EXPECT_EQ(previews[0].stride, kWidth * 4);
        EXPECT_EQ(previews[0].timestamp_us, 1'000'000);
        std::fill(pixels.begin(), pixels.end(), 255);
        EXPECT_EQ(previews[0].data[0], 37);
        EXPECT_EQ(previews[0].data[1], 56);
        EXPECT_EQ(previews[0].data[2], 91);
        source->set_preview_enabled(false);
        source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 2'000'000);
        EXPECT_EQ(previews.size(), 1u);
        EXPECT_EQ(outgoing.count(), 2);
        track_source->RemoveSink(&outgoing);
    }

    TEST(ScreenPreview, BufferMetricsFollowConsumerLifetimeAndCountAllocationsOnce) {
        std::vector<driscord::media::BgraVideoFrameView> previews;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [](std::string) {},
            [] {},
            [](bool) {},
            [&previews](auto, auto frame) { previews.push_back(rgb(frame)); });
        source->set_preview_enabled(true);
        std::vector<uint8_t> pixels(kWidth * kHeight * 4);
        for (int index = 0; index < 4; ++index)
            source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 1'000'000 + index * 100'000);
        ASSERT_EQ(previews.size(), 4U);
        constexpr size_t bytes = kWidth * kHeight * 4;
        const auto held = source->preview_buffer_metrics();
        EXPECT_EQ(held.allocations, 4U);
        EXPECT_EQ(held.temporary_allocations, 1U);
        EXPECT_EQ(held.no_free_slot, 1U);
        EXPECT_EQ(held.live_buffers, 4U);
        EXPECT_EQ(held.live_bytes, 4U * bytes);
        EXPECT_EQ(held.occupied_slots, 3U);
        auto extra_reference = previews.back();
        previews.pop_back();
        EXPECT_EQ(source->preview_buffer_metrics().live_bytes, 4U * bytes);
        source->stop_capture();
        EXPECT_EQ(source->preview_buffer_metrics().live_temporary_buffers, 1U);
        testing::internal::CaptureStdout();
        extra_reference.keep_alive.reset();
        const auto drained_log = testing::internal::GetCapturedStdout();
        EXPECT_NE(drained_log.find("Screen preview temporary buffers drained capture_id="), std::string::npos);
        EXPECT_EQ(source->preview_buffer_metrics().live_temporary_buffers, 0U);
        EXPECT_EQ(source->preview_buffer_metrics().live_bytes, 3U * bytes);
        previews.clear();
        EXPECT_EQ(source->preview_buffer_metrics().occupied_slots, 0U);
        EXPECT_EQ(source->preview_buffer_metrics().live_bytes, 0U);
        source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 2'000'000);
        const auto restarted = source->preview_buffer_metrics();
        EXPECT_EQ(restarted.allocations, 5U);
        EXPECT_EQ(restarted.live_buffers, 1U);
        EXPECT_EQ(restarted.live_bytes, bytes);
        EXPECT_EQ(restarted.peak_buffers, 4U);
        EXPECT_EQ(restarted.peak_bytes, 4U * bytes);
        EXPECT_EQ(restarted.occupied_slots, 1U);
        const std::weak_ptr<const void> retained = previews.back().keep_alive;
        source = nullptr;
        EXPECT_FALSE(retained.expired());
        previews.clear();
        EXPECT_TRUE(retained.expired());
    }

    TEST(ScreenPreview, HighRateCaptureHasAtMostDefaultLocalPreviewRate) {
        using driscord::media::kDefaultLocalPreviewFps;
        for (const int capture_fps : {60, 240}) {
            SCOPED_TRACE(capture_fps);
            std::vector<int64_t> timestamps;
            auto source = webrtc::make_ref_counted<DesktopVideoSource>(
                [](std::string) {},
                [] {},
                [](bool) {},
                [&timestamps](auto, auto frame) { timestamps.push_back(rgb(frame).timestamp_us); });
            source->set_preview_enabled(true);
            std::vector<uint8_t> pixels(kWidth * kHeight * 4, 91);
            for (int i = 0; i < capture_fps; ++i) {
                // New visible views may request refreshes without disabling the preview first.
                source->set_preview_enabled(true, i % 2 == 0);
                (void)
                    source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 1'000'000 + i * 1'000'000 / capture_fps);
            }
            ASSERT_GE(timestamps.size(), static_cast<size_t>(kDefaultLocalPreviewFps - 1));
            EXPECT_LE(timestamps.size(), static_cast<size_t>(kDefaultLocalPreviewFps));
            for (size_t i = 1; i < timestamps.size(); ++i)
                EXPECT_GE(timestamps[i] - timestamps[i - 1], 1'000'000 / kDefaultLocalPreviewFps);
            const auto count = timestamps.size();
            (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, timestamps.back());
            EXPECT_EQ(timestamps.size(), count);
            source->set_preview_enabled(false);
            for (int i = 0; i < capture_fps; ++i)
                (void)
                    source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 2'000'000 + i * 1'000'000 / capture_fps);
            EXPECT_EQ(timestamps.size(), count);
            source->set_preview_enabled(true);
            (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 3'000'000);
            EXPECT_EQ(timestamps.size(), count + 1);
        }
    }

    TEST(ScreenPreview, LocalCadenceKeepsDefaultRateForNearbyCaptureRatesAndJitter) {
        using namespace driscord::media;
        for (const int capture_fps : {30, 31, 60}) {
            SCOPED_TRACE(capture_fps);
            std::vector<int64_t> timestamps;
            auto source = webrtc::make_ref_counted<DesktopVideoSource>(
                [](std::string) {},
                [] {},
                [](bool) {},
                [&timestamps](auto, auto frame) { timestamps.push_back(rgb(frame).timestamp_us); });
            source->set_preview_enabled(true);
            std::vector<uint8_t> pixels(kWidth * kHeight * 4, 91);
            for (int i = 0; i < capture_fps; ++i) {
                const int64_t jitter_us = i == 0 ? 0 : i % 2 ? 800 : -800;
                (void) source->submit_bgra(pixels,
                                           kWidth,
                                           kHeight,
                                           kWidth * 4,
                                           1'000'000 + i * 1'000'000 / capture_fps + jitter_us);
            }
            EXPECT_EQ(timestamps.size(), kDefaultLocalPreviewFps);
            EXPECT_LT(timestamps.back(), 2'000'000);
            const auto count = timestamps.size();
            (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, timestamps.back());
            EXPECT_EQ(timestamps.size(), count);
        }
    }

    TEST(ScreenPreview, LocalPreviewFpsFollowsOrCapsAtTheEffectiveCaptureRate) {
        using namespace driscord::media;
        static_assert(is_supported_local_preview_fps(kLocalPreviewFollowsStream));
        static_assert(is_supported_local_preview_fps(kDefaultLocalPreviewFps));
        static_assert(is_supported_local_preview_fps(240));
        static_assert(!is_supported_local_preview_fps(90));

        constexpr int capture_fps = 60;
        for (const auto [preview_fps, expected] :
             {std::pair{kLocalPreviewFollowsStream, capture_fps}, std::pair{30, 30}, std::pair{120, capture_fps}}) {
            SCOPED_TRACE(preview_fps);
            std::vector<int64_t> timestamps;
            auto source = webrtc::make_ref_counted<DesktopVideoSource>(
                [](std::string) {},
                [] {},
                [](bool) {},
                [&timestamps](auto, auto frame) { timestamps.push_back(rgb(frame).timestamp_us); },
                DesktopVideoSource::GpuDeviceProvider{},
                DesktopVideoSource::AdapterProvider{},
                capture_fps);
            source->set_local_preview_fps(preview_fps);
            source->set_preview_enabled(true);
            std::vector<uint8_t> pixels(kWidth * kHeight * 4, 91);
            for (int i = 0; i < capture_fps; ++i)
                (void)
                    source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 1'000'000 + i * 1'000'000 / capture_fps);
            EXPECT_EQ(timestamps.size(), static_cast<size_t>(expected));
        }
    }

    TEST(ScreenPreview, LocalPreviewFpsChangesApplyWithoutRestartingCapture) {
        using namespace driscord::media;
        constexpr int capture_fps = 60;
        std::vector<int64_t> timestamps;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [](std::string) {},
            [] {},
            [](bool) {},
            [&timestamps](auto, auto frame) { timestamps.push_back(rgb(frame).timestamp_us); },
            DesktopVideoSource::GpuDeviceProvider{},
            DesktopVideoSource::AdapterProvider{},
            capture_fps);
        source->set_preview_enabled(true);
        std::vector<uint8_t> pixels(kWidth * kHeight * 4, 91);
        const auto submit_second = [&](int64_t start_us) {
            for (int i = 0; i < capture_fps; ++i)
                (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, start_us + i * 1'000'000 / capture_fps);
        };

        submit_second(1'000'000);
        ASSERT_EQ(timestamps.size(), kDefaultLocalPreviewFps);
        source->set_local_preview_fps(kLocalPreviewFollowsStream);
        submit_second(2'000'000);
        EXPECT_EQ(timestamps.size(), kDefaultLocalPreviewFps + capture_fps);
    }

    TEST(ScreenPreview, RemoteThumbnailsHaveTheirOwnCadenceWhileLocalPreviewIsLive) {
        using namespace driscord::media;
        int local = 0, remote = 0;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [](std::string) {},
            [] {},
            [](bool) {},
            [&](PreviewMode mode, auto) { ++(mode == PreviewMode::Remote ? remote : local); },
            DesktopVideoSource::GpuDeviceProvider{},
            DesktopVideoSource::AdapterProvider{},
            60);
        source->set_local_preview_fps(60);
        source->set_preview_enabled(true);
        source->set_remote_preview_enabled(true);
        std::vector<uint8_t> pixels(kWidth * kHeight * 4, 91);
        for (int i = 0; i < 60; ++i)
            (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 1'000'000 + i * 1'000'000 / 60);
        EXPECT_EQ(local, 60);
        EXPECT_EQ(remote, kRemotePreviewMaxFps);
    }

    TEST(ScreenPreview, RemoteOnlyCadenceIgnoresLocalPreviewFps) {
        using namespace driscord::media;
        std::vector<int64_t> timestamps;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [](std::string) {},
            [] {},
            [](bool) {},
            [&timestamps](auto, auto frame) { timestamps.push_back(rgb(frame).timestamp_us); });
        source->set_local_preview_fps(240);
        source->set_remote_preview_enabled(true);
        std::vector<uint8_t> pixels(kWidth * kHeight * 4, 91);
        for (int i = 0; i < 60; ++i)
            (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 1'000'000 + i * 1'000'000 / 60);
        EXPECT_EQ(timestamps.size(), kRemotePreviewMaxFps);
    }

    TEST(ScreenPreview, StreamThumbnailBoundsBgraWithoutCompressionAndReusesSmallOwnedFrames) {
        using namespace driscord::media;
        constexpr int width = 1920, height = 1080;
        auto pixels = std::make_shared<std::vector<uint8_t>>(width * height * 4, 91);
        const BgraVideoFrameView large{.data = pixels->data(),
                                       .stride = width * 4,
                                       .width = width,
                                       .height = height,
                                       .timestamp_us = 777,
                                       .keep_alive = pixels};
        const auto thumbnail = driscord::media::detail::stream_thumbnail(large);
        ASSERT_TRUE(thumbnail);
        EXPECT_EQ(thumbnail->width, kRemotePreviewMaxWidth);
        EXPECT_EQ(thumbnail->height, kRemotePreviewMaxHeight);
        EXPECT_EQ(thumbnail->stride, kRemotePreviewMaxWidth * 4);
        EXPECT_EQ(thumbnail->timestamp_us, large.timestamp_us);
        EXPECT_TRUE(thumbnail->keep_alive);
        EXPECT_NE(thumbnail->data, large.data);
        std::fill(pixels->begin(), pixels->end(), 0);
        EXPECT_TRUE(std::all_of(thumbnail->data,
                                thumbnail->data + static_cast<size_t>(thumbnail->stride) * thumbnail->height,
                                [](uint8_t pixel) { return pixel == 91; }));
        const auto reused = driscord::media::detail::stream_thumbnail(*thumbnail);
        ASSERT_TRUE(reused);
        EXPECT_EQ(reused->data, thumbnail->data);
        EXPECT_EQ(reused->keep_alive, thumbnail->keep_alive);
        auto invalid = large;
        invalid.stride = 1;
        EXPECT_FALSE(driscord::media::detail::stream_thumbnail(invalid));
    }

    TEST(ScreenPreview, RemoteRgbPreviewHasAtMostFifteenSmallOwnedFramesPerSecondWithoutAViewer) {
        using namespace driscord::media;
        constexpr int width = 1920;
        constexpr int height = 1080;
        for (const int capture_fps : {60, 240}) {
            SCOPED_TRACE(capture_fps);
            std::vector<BgraVideoFrameView> previews;
            auto source = webrtc::make_ref_counted<DesktopVideoSource>(
                [](std::string) {},
                [] {},
                [](bool) {},
                [&previews](auto, auto frame) { previews.push_back(rgb(frame)); });
            source->set_remote_preview_enabled(true);
            std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 91);
            for (int i = 0; i < capture_fps; ++i) {
                source->set_remote_preview_enabled(true);
                (void) source->submit_bgra(pixels, width, height, width * 4, 1'000'000 + i * 1'000'000 / capture_fps);
            }
            ASSERT_EQ(previews.size(), kRemotePreviewMaxFps);
            std::fill(pixels.begin(), pixels.end(), 0);
            for (size_t i = 0; i < previews.size(); ++i) {
                const auto& frame = previews[i];
                EXPECT_EQ(frame.width, kRemotePreviewMaxWidth);
                EXPECT_EQ(frame.height, kRemotePreviewMaxHeight);
                EXPECT_EQ(frame.stride, kRemotePreviewMaxWidth * 4);
                ASSERT_TRUE(frame.keep_alive);
                EXPECT_EQ(frame.data[0], 91);
                if (i > 0)
                    EXPECT_GE(frame.timestamp_us - previews[i - 1].timestamp_us, 1'000'000 / kRemotePreviewMaxFps);
            }
            source->set_remote_preview_enabled(false);
            (void) source->submit_bgra(pixels, width, height, width * 4, 2'000'000);
            EXPECT_EQ(previews.size(), kRemotePreviewMaxFps);
        }
    }

    TEST(ScreenPreview, RemotePreviewKeepsFifteenFrameCadenceWithCaptureJitterAndSkipsMissedSlots) {
        using namespace driscord::media;
        std::vector<int64_t> timestamps;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [](std::string) {},
            [] {},
            [](bool) {},
            [&timestamps](auto, auto frame) { timestamps.push_back(rgb(frame).timestamp_us); });
        source->set_remote_preview_enabled(true);
        std::vector<uint8_t> pixels(kWidth * kHeight * 4, 91);
        for (int i = 0; i < 60; ++i) {
            // Real capture times can precede a rounded interval and vary between frames.
            const int64_t jitter_us = i == 0 ? 0 : i % 2 ? 800 : -800;
            (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 1'000'000 + i * 16'666 + jitter_us);
        }
        ASSERT_EQ(timestamps.size(), kRemotePreviewMaxFps);
        EXPECT_LT(timestamps.back(), 2'000'000);
        (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 3'000'000);
        EXPECT_EQ(timestamps.size(), kRemotePreviewMaxFps + 1);
        for (int i = 1; i <= 10; ++i)
            (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 3'000'000 + i * 1'000);
        EXPECT_EQ(timestamps.size(), kRemotePreviewMaxFps + 1);
        (void) source->submit_bgra(pixels, kWidth, kHeight, kWidth * 4, 3'066'666);
        EXPECT_EQ(timestamps.size(), kRemotePreviewMaxFps + 2);
    }

    TEST(ScreenPreview, LocalAndRemoteDemandRemainIndependentWithoutChangingOutgoingSize) {
        using namespace driscord::media;
        constexpr int width = 2560;
        constexpr int height = 1440;
        {
            std::vector<BgraVideoFrameView> local, remote;
            auto source = webrtc::make_ref_counted<DesktopVideoSource>(
                [](std::string) {},
                [] {},
                [](bool) {},
                [&](PreviewMode mode, auto frame) {
                    (mode == PreviewMode::Remote ? remote : local).push_back(rgb(frame));
                });
            LastFrame outgoing;
            auto* track_source = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
            webrtc::VideoSinkWants wants;
            wants.max_pixel_count = 1280 * 720;
            track_source->AddOrUpdateSink(&outgoing, wants);
            std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 91);
            const auto submit = [&](int64_t timestamp_us) {
                return source->submit_bgra(pixels, width, height, width * 4, timestamp_us);
            };
            source->set_remote_preview_enabled(true);
            ASSERT_TRUE(submit(1'000'000));
            ASSERT_EQ(remote.size(), 1u);
            EXPECT_EQ(remote.back().width, kRemotePreviewMaxWidth);
            const auto outgoing_size = outgoing.size();
            source->set_preview_enabled(true);
            ASSERT_TRUE(submit(1'033'333));
            ASSERT_EQ(local.size(), 1u);
            EXPECT_EQ(local.back().width, kLocalPreviewMaxWidth);
            source->set_remote_preview_enabled(false);
            ASSERT_TRUE(submit(1'066'666));
            ASSERT_EQ(local.size(), 2u);
            EXPECT_EQ(local.back().width, kLocalPreviewMaxWidth);
            source->set_remote_preview_enabled(true);
            source->set_preview_enabled(true, true);
            ASSERT_TRUE(submit(1'099'999));
            ASSERT_EQ(local.size(), 3u);
            EXPECT_EQ(local.back().width, width);
            ASSERT_EQ(remote.size(), 2u);
            EXPECT_EQ(remote.back().data, local.back().data);
            EXPECT_EQ(remote.back().keep_alive, local.back().keep_alive);
            source->set_preview_enabled(false);
            ASSERT_TRUE(submit(1'133'332));
            EXPECT_EQ(local.size(), 3u);
            EXPECT_EQ(remote.size(), 2u);
            ASSERT_TRUE(submit(1'166'665));
            ASSERT_EQ(remote.size(), 3u);
            EXPECT_EQ(remote.back().width, kRemotePreviewMaxWidth);
            EXPECT_EQ(remote.back().height, kRemotePreviewMaxHeight);
            source->set_remote_preview_enabled(false);
            ASSERT_TRUE(submit(1'233'331));
            EXPECT_EQ(remote.size(), 3u);
            EXPECT_EQ(outgoing.size(), outgoing_size);
            EXPECT_EQ(outgoing.count(), 7);
            track_source->RemoveSink(&outgoing);
        }
    }

    TEST(ScreenPreview, LargeRgbPreviewIsBoundedBeforeCopyingAndPreservesColour) {
        std::vector<driscord::media::BgraVideoFrameView> previews;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [](std::string) {},
            [] {},
            [](bool) {},
            [&previews](auto, auto frame) { previews.push_back(rgb(frame)); });
        source->set_preview_enabled(true);
        for (const auto [width, height] : {std::pair{1920, 1080}, std::pair{1080, 1920}}) {
            std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
            for (size_t i = 0; i < pixels.size(); i += 4) {
                pixels[i] = 37;
                pixels[i + 1] = 56;
                pixels[i + 2] = 91;
                pixels[i + 3] = 255;
            }
            (void) source->submit_bgra(pixels, width, height, width * 4, 1'000'000 + previews.size() * 1'000'000);
            ASSERT_FALSE(previews.empty());
            const auto& preview = previews.back();
            EXPECT_LE(preview.width, 1280);
            EXPECT_LE(preview.height, 720);
            EXPECT_EQ(preview.stride, preview.width * 4);
            EXPECT_NEAR(double(preview.width) / preview.height, double(width) / height, 0.005);
            ASSERT_TRUE(preview.keep_alive);
            std::fill(pixels.begin(), pixels.end(), 0);
            const auto* centre = preview.data + (preview.height / 2) * preview.stride + (preview.width / 2) * 4;
            EXPECT_NEAR(centre[0], 37, 1);
            EXPECT_NEAR(centre[1], 56, 1);
            EXPECT_NEAR(centre[2], 91, 1);
        }
        ASSERT_EQ(previews.size(), 2u);
        EXPECT_EQ(previews[0].width, 1280);
        EXPECT_EQ(previews[0].height, 720);
    }

    TEST(ScreenPreview, FullResolutionPreviewPreservesSourceSizeWithoutChangingOutgoingSize) {
        constexpr int width = 2560;
        constexpr int height = 1440;
        {
            std::vector<driscord::media::BgraVideoFrameView> previews;
            auto source = webrtc::make_ref_counted<DesktopVideoSource>(
                [](std::string) {},
                [] {},
                [](bool) {},
                [&previews](auto, auto frame) { previews.push_back(rgb(frame)); });
            LastFrame outgoing;
            auto* track_source = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
            webrtc::VideoSinkWants wants;
            wants.max_pixel_count = 1280 * 720;
            track_source->AddOrUpdateSink(&outgoing, wants);
            std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 91);
            const auto submit = [&](int64_t timestamp_us) {
                return source->submit_bgra(pixels, width, height, width * 4, timestamp_us);
            };
            source->set_preview_enabled(true);
            ASSERT_TRUE(submit(1'000'000));
            ASSERT_EQ(previews.size(), 1u);
            EXPECT_EQ(previews.back().width, 1280);
            EXPECT_EQ(previews.back().height, 720);
            const auto outgoing_size = outgoing.size();
            EXPECT_LE(outgoing_size.first * outgoing_size.second, 1280 * 720);
            source->set_preview_enabled(true, true);
            ASSERT_TRUE(submit(2'000'000));
            ASSERT_EQ(previews.size(), 2u);
            EXPECT_EQ(previews.back().width, width);
            EXPECT_EQ(previews.back().height, height);
            EXPECT_EQ(previews.back().stride, width * 4);
            ASSERT_TRUE(previews.back().keep_alive);
            EXPECT_EQ(outgoing.size(), outgoing_size);
            std::fill(pixels.begin(), pixels.end(), 0);
            EXPECT_EQ(previews.back().data[0], 91);
            source->set_preview_enabled(true);
            ASSERT_TRUE(submit(3'000'000));
            ASSERT_EQ(previews.size(), 3u);
            EXPECT_EQ(previews.back().width, 1280);
            EXPECT_EQ(previews.back().height, 720);
            EXPECT_EQ(outgoing.size(), outgoing_size);
            EXPECT_EQ(outgoing.count(), 3);
            track_source->RemoveSink(&outgoing);
        }
    }

    TEST(ScreenPreview, NativeEncoderFramesDoNotReplaceTheRgbPreview) {
        class NativeFrame : public webrtc::VideoFrameBuffer {
        public:
            Type type() const override { return Type::kNative; }
            int width() const override { return kWidth; }
            int height() const override { return kHeight; }
            webrtc::scoped_refptr<webrtc::I420BufferInterface> ToI420() override {
                ++readbacks;
                return nullptr;
            }
            int readbacks = 0;
        };
        class NativeSink final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
        public:
            void OnFrame(const webrtc::VideoFrame& frame) override {
                ++frames;
                buffer = frame.video_frame_buffer();
            }
            int frames = 0;
            webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer;
        } outgoing;
        std::vector<driscord::media::BgraVideoFrameView> previews;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [](std::string) {},
            [] {},
            [](bool) {},
            [&previews](auto, auto frame) { previews.push_back(rgb(frame)); });
        auto* track_source = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
        track_source->AddOrUpdateSink(&outgoing, webrtc::VideoSinkWants{});
        source->set_preview_enabled(true);
        auto frame = webrtc::make_ref_counted<NativeFrame>();
        ASSERT_TRUE(source->submit_native(frame, 1'000'000));
        EXPECT_TRUE(previews.empty());
        EXPECT_EQ(outgoing.frames, 1);
        EXPECT_EQ(outgoing.buffer.get(), frame.get());
        ASSERT_TRUE(source->submit_native(frame, 2'000'000));
        EXPECT_TRUE(previews.empty());
        EXPECT_EQ(outgoing.frames, 2);
        EXPECT_EQ(frame->readbacks, 0);
        track_source->RemoveSink(&outgoing);
    }

    TEST(ScreenPreview, ScaledScreenFramesReuseTheConversionPool) {
        class Pointers final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
        public:
            void OnFrame(const webrtc::VideoFrame& frame) override {
                const auto* i420 = frame.video_frame_buffer()->GetI420();
                ASSERT_NE(i420, nullptr);
                data.push_back(i420->DataY());
                width = i420->width();
            }
            std::vector<const uint8_t*> data;
            int width = 0;
        } sink;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {}, [] {});
        auto* track_source = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
        webrtc::VideoSinkWants wants;
        wants.max_pixel_count = 1280 * 720;
        track_source->AddOrUpdateSink(&sink, wants);
        const std::vector<uint8_t> pixels(2560u * 1440u * 4u, 91);
        for (int i = 0; i < 8; ++i) {
            ASSERT_TRUE(source->submit_bgra(pixels, 2560, 1440, 2560 * 4, 1'000'000 + i * 100'000));
        }
        track_source->RemoveSink(&sink);
        ASSERT_EQ(sink.data.size(), 8u);
        EXPECT_LT(sink.width, 2560);
        std::sort(sink.data.begin(), sink.data.end());
        EXPECT_LE(std::unique(sink.data.begin(), sink.data.end()) - sink.data.begin(), 2);
    }

    TEST(ScreenPreview, PreferBgraEmitsNativeScreenBgraAndPreservesAcrossScale) {
        class BgraSink final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
        public:
            void OnFrame(const webrtc::VideoFrame& frame) override {
                const auto buffer = frame.video_frame_buffer();
                EXPECT_EQ(buffer->type(), webrtc::VideoFrameBuffer::Type::kNative);
                EXPECT_EQ(buffer->storage_representation(), "screen-bgra");
                auto i420 = buffer->ToI420();
                ASSERT_NE(i420, nullptr);
                width = buffer->width();
                ++frames;
            }
            int frames = 0;
            int width = 0;
        } sink;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {}, [] {});
        const int owner = 0;
        source->set_prefer_bgra(true, &owner);
        auto* track_source = static_cast<webrtc::VideoTrackSourceInterface*>(source.get());
        webrtc::VideoSinkWants wants;
        wants.max_pixel_count = 1280 * 720;
        track_source->AddOrUpdateSink(&sink, wants);
        const std::vector<uint8_t> pixels(2560u * 1440u * 4u, 91);
        for (int i = 0; i < 4; ++i) {
            ASSERT_TRUE(source->submit_bgra(pixels, 2560, 1440, 2560 * 4, 1'000'000 + i * 100'000));
        }
        source->clear_prefer_bgra(&owner);
        track_source->RemoveSink(&sink);
        EXPECT_EQ(sink.frames, 4);
        EXPECT_LT(sink.width, 2560);
    }

    class PreviewClock final : public webrtc::ClockInterface {
    public:
        ~PreviewClock() override { webrtc::SetClockForTesting(previous_); }
        int64_t TimeNanos() const override { return now; }
        int64_t now = 1'000'000'000;

    private:
        webrtc::ClockInterface* previous_ = webrtc::SetClockForTesting(this);
    };

    TEST(ScreenPreview, RgbPreviewIncludesTheCapturedCursor) {
        PreviewClock clock;
        const std::vector<uint8_t> base(static_cast<size_t>(kWidth) * kHeight * 4, 32);
        int previews = 0;
        std::vector<uint8_t> preview;
        auto source = webrtc::make_ref_counted<DesktopVideoSource>(
            [](std::string) {},
            [] {},
            [](bool) {},
            [&](auto, auto frame) {
                const auto& bgra = rgb(frame);
                preview.assign(bgra.data, bgra.data + bgra.stride * bgra.height);
                ++previews;
            });
        source->set_preview_enabled(true);

        const auto make_surface = [](const std::vector<uint8_t>& bytes) {
            ::dcapture::CapturedFrame frame{};
            frame.surface = ::dcapture::CpuBgraSurface{
                .data = bytes.data(),
                .stride = kWidth * 4,
                .width = kWidth,
                .height = kHeight,
            };
            return frame;
        };

        for (int i = 0; i < 120; ++i) {
            const int x = (i * 3) % (kWidth - 2);
            const int y = (i * 5) % (kHeight - 2);
            auto composited = base;
            for (int dy = 0; dy < 2; ++dy) {
                for (int dx = 0; dx < 2; ++dx) {
                    const size_t offset = static_cast<size_t>((y + dy) * kWidth + (x + dx)) * 4;
                    std::memset(composited.data() + offset, 255, 4);
                }
            }
            clock.now += 40'000'000;
            const auto frame = make_surface(composited);
            const auto& surface = std::get<::dcapture::CpuBgraSurface>(frame.surface);
            (void) source->deliver_dcapture_cpu_frame(surface, frame, webrtc::TimeMicros());
            EXPECT_EQ(composited[(y * kWidth + x) * 4], 255);
            EXPECT_EQ(preview, composited);
            EXPECT_TRUE(std::all_of(base.begin(), base.end(), [](uint8_t value) { return value == 32; }));
            EXPECT_EQ(std::count(composited.begin(), composited.end(), uint8_t(255)), 2 * 2 * 4);
        }
        EXPECT_EQ(previews, 120);

        // Delivering a fresh frame after the cursor leaves updates the preview once;
        // subsequent idle repeats do not re-emit the unchanged local preview.
        const auto static_frame = make_surface(base);
        const auto& static_surface = std::get<::dcapture::CpuBgraSurface>(static_frame.surface);
        clock.now += 40'000'000;
        (void) source->deliver_dcapture_cpu_frame(static_surface, static_frame, webrtc::TimeMicros());
        EXPECT_EQ(previews, 121);
        EXPECT_EQ(preview, base);
        clock.now += 40'000'000;
        source->repeat_dcapture_cpu_frame(static_frame, webrtc::TimeMicros());
        EXPECT_EQ(previews, 121);
    }

    TEST_F(ScreenVideoSourceTest, StaticScreenDeliversFinalChangesAndReusesRemotePixelsForLateViewers) {
        PreviewClock clock;
        using namespace driscord::media;
        std::vector<PreviewMode> modes;
        auto capture =
            webrtc::make_ref_counted<DesktopVideoSource>([](std::string) {},
                                                         [] {},
                                                         [](bool) {},
                                                         [&](PreviewMode mode, auto) { modes.push_back(mode); });
        auto* track = static_cast<webrtc::VideoTrackSourceInterface*>(capture.get());
        track->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});
        const auto submit = [&](bool damaged) {
            const auto f = cpu_frame(91);
            if (damaged)
                (void) capture->deliver_dcapture_cpu_frame(f.surface(), f.frame, webrtc::TimeMicros());
            else
                capture->repeat_dcapture_cpu_frame(f.frame, webrtc::TimeMicros());
        };
        submit(true);
        capture->set_preview_enabled(true);
        submit(false);
        capture->set_remote_preview_enabled(true);
        submit(false);
        submit(false);
        EXPECT_EQ(modes, (std::vector{PreviewMode::Bounded, PreviewMode::Remote}));
        EXPECT_EQ(sink.count(), 1);
        clock.now += 10'000'000;
        submit(true);
        EXPECT_EQ(modes.size(), 2u);
        clock.now += 60'000'000;
        submit(false);
        submit(false);
        EXPECT_EQ(modes,
                  (std::vector{PreviewMode::Bounded, PreviewMode::Remote, PreviewMode::Bounded, PreviewMode::Remote}));
        const auto allocations = capture->preview_buffer_metrics().allocations;
        clock.now += 110'000'000;
        submit(false);
        ASSERT_EQ(modes.size(), 5u);
        EXPECT_EQ(modes.back(), PreviewMode::Remote);
        EXPECT_EQ(capture->preview_buffer_metrics().allocations, allocations);
        clock.now += 17'000'000;
        submit(true);
        ASSERT_EQ(modes.size(), 6u);
        EXPECT_EQ(modes.back(), PreviewMode::Bounded);
        capture->set_remote_preview_enabled(false);
        clock.now += 110'000'000;
        submit(false);
        EXPECT_EQ(modes.size(), 6u);
        track->RemoveSink(&sink);
    }

    TEST_F(ScreenVideoSourceTest, UndamagedCaptureIsThrottledAndRefreshRepeatsTheHeldPixelsOnce) {
        PreviewClock clock;
        const auto submit = [&](uint8_t value, bool damaged) {
            clock.now += 20'000'000;
            const auto f = cpu_frame(value);
            if (damaged)
                (void) source->deliver_dcapture_cpu_frame(f.surface(), f.frame, webrtc::TimeMicros());
            else
                source->repeat_dcapture_cpu_frame(f.frame, webrtc::TimeMicros());
        };
        submit(255, true);
        ASSERT_EQ(sink.count(), 1);
        EXPECT_NEAR(sink.pixel().y, 235, 1);

        submit(0, false);
        EXPECT_EQ(sink.count(), 1);

        std::thread requester([&] {
            for (int i = 0; i < 20; ++i) as_source()->RequestRefreshFrame();
        });
        requester.join();
        EXPECT_EQ(sink.count(), 1);
        submit(0, false);
        EXPECT_EQ(sink.count(), 2);
        EXPECT_NEAR(sink.pixel().y, 235, 1);

        submit(0, false);
        EXPECT_EQ(sink.count(), 2);
        submit(0, true);
        EXPECT_EQ(sink.count(), 3);
        EXPECT_NEAR(sink.pixel().y, 16, 1);
    }

    TEST_F(ScreenVideoSourceTest, UndamagedCaptureAfterRejectedDamagePublishesCurrentPixels) {
        const auto white = cpu_frame(255);
        const auto black = cpu_frame(0);
        (void) source->deliver_dcapture_cpu_frame(white.surface(), white.frame, webrtc::TimeMicros());
        ASSERT_EQ(sink.count(), 1);
        EXPECT_NEAR(sink.pixel().y, 235, 1);

        webrtc::VideoSinkWants paused;
        paused.max_framerate_fps = 0;
        as_source()->AddOrUpdateSink(&sink, paused);

        // Fresh black frame is rejected by adaptation; held white frame must become stale.
        (void) source->deliver_dcapture_cpu_frame(black.surface(), black.frame, webrtc::TimeMicros());
        EXPECT_EQ(sink.count(), 1);

        // Still paused with empty damage: stays stale and does not publish.
        source->repeat_dcapture_cpu_frame(black.frame, webrtc::TimeMicros());
        EXPECT_EQ(sink.count(), 1);

        // Resume sender and request refresh with an undamaged repeat of the current black desktop.
        as_source()->AddOrUpdateSink(&sink, webrtc::VideoSinkWants{});
        as_source()->RequestRefreshFrame();
        source->repeat_dcapture_cpu_frame(black.frame, webrtc::TimeMicros());
        ASSERT_EQ(sink.count(), 2);
        EXPECT_NEAR(sink.pixel().y, 16, 1);

        // Stale flag is now cleared: an undamaged repeat with different pixels is throttled,
        // and a refresh repeats the newly held black frame.
        source->repeat_dcapture_cpu_frame(white.frame, webrtc::TimeMicros());
        EXPECT_EQ(sink.count(), 2);
        as_source()->RequestRefreshFrame();
        source->repeat_dcapture_cpu_frame(white.frame, webrtc::TimeMicros());
        ASSERT_EQ(sink.count(), 3);
        EXPECT_NEAR(sink.pixel().y, 16, 1);
    }

    TEST_F(CameraVideoSourceTest, ALargeCameraIsSentAt720p) {
        std::vector<uint8_t> bytes(1920 * 1080 * 4, 128);
        CameraFrameView view;
        view.format = CameraPixelFormat::Bgra;
        view.width = 1920;
        view.height = 1080;
        view.planes[0] = bytes.data();
        view.strides[0] = 1920 * 4;
        view.plane_sizes[0] = bytes.size();
        ASSERT_TRUE(submit(view));
        const auto [width, height] = sink.size();
        EXPECT_LE(width * height, stream_defaults::kCameraMaxWidth * stream_defaults::kCameraMaxHeight);
        EXPECT_GT(width, 0);
    }

    TEST_F(CameraVideoSourceTest, AdaptedNv12ScalesDirectlyIntoOwnedNv12Output) {
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> last;
        class Keep final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
        public:
            explicit Keep(webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& out)
                : out_(out) {}
            void OnFrame(const webrtc::VideoFrame& frame) override { out_ = frame.video_frame_buffer(); }

        private:
            webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& out_;
        } keep(last);
        as_source()->AddOrUpdateSink(&keep, webrtc::VideoSinkWants{});

        constexpr int width = 1920;
        constexpr int height = 1080;
        std::vector<uint8_t> y_plane(static_cast<size_t>(width) * height, 120);
        std::vector<uint8_t> uv_plane(static_cast<size_t>(width) * (height / 2));
        for (size_t i = 0; i < uv_plane.size(); i += 2) {
            uv_plane[i] = 60;
            uv_plane[i + 1] = 200;
        }
        CameraFrameView view;
        view.format = CameraPixelFormat::Nv12;
        view.width = width;
        view.height = height;
        view.planes = {y_plane.data(), uv_plane.data(), nullptr};
        view.strides = {width, width, 0};
        view.plane_sizes = {y_plane.size(), uv_plane.size(), 0};

        ASSERT_TRUE(submit(view));
        std::fill(y_plane.begin(), y_plane.end(), 16);
        std::fill(uv_plane.begin(), uv_plane.end(), 128);

        ASSERT_TRUE(last);
        EXPECT_EQ(last->type(), webrtc::VideoFrameBuffer::Type::kNV12);
        EXPECT_LE(last->width() * last->height(), stream_defaults::kCameraMaxWidth * stream_defaults::kCameraMaxHeight);
        EXPECT_LT(last->width(), width);
        const auto* nv12 = last->GetNV12();
        ASSERT_NE(nv12, nullptr);
        const int cx = nv12->width() / 2;
        const int cy = nv12->height() / 2;
        EXPECT_EQ(nv12->DataY()[cy * nv12->StrideY() + cx], 120);
        EXPECT_EQ(nv12->DataUV()[(cy / 2) * nv12->StrideUV() + (cx / 2) * 2], 60);
        EXPECT_EQ(nv12->DataUV()[(cy / 2) * nv12->StrideUV() + (cx / 2) * 2 + 1], 200);
        as_source()->RemoveSink(&keep);
    }

    TEST_F(CameraVideoSourceTest, FramesFasterThanThirtyASecondAreDropped) {
        const auto frame = planar(CameraPixelFormat::I420, {100, 128, 128});
        int accepted = 0;
        for (int i = 0; i < 10; ++i) {
            accepted += source->submit(frame.view) ? 1 : 0;
        }
        EXPECT_LT(accepted, 10);
        EXPECT_EQ(sink.count(), accepted);
    }

    TEST_F(CameraVideoSourceTest, ActivityProfileKeeps1080pAndAcceptsSixtyFpsCadence) {
        auto activity = webrtc::make_ref_counted<CameraVideoSource>(driscord::media::kActivityVideoMaxPixels,
                                                                    driscord::media::kActivityVideoMaxFps);
        LastFrame output;
        webrtc::VideoTrackSourceInterface* track = activity.get();
        track->AddOrUpdateSink(&output, webrtc::VideoSinkWants{});
        const auto detach = [&] { track->RemoveSink(&output); };
        std::vector<uint8_t> bytes(1920 * 1080 * 4, 128);
        CameraFrameView full;
        full.format = CameraPixelFormat::Bgra;
        full.width = 1920;
        full.height = 1080;
        full.planes[0] = bytes.data();
        full.strides[0] = 1920 * 4;
        full.plane_sizes[0] = bytes.size();
        EXPECT_TRUE(activity->submit(full));
        EXPECT_EQ(output.size(), (std::pair{1920, 1080}));
        const auto small = planar(CameraPixelFormat::I420, {100, 128, 128});
        int accepted = 0;
        for (int index = 0; index < 12; ++index) {
            std::this_thread::sleep_for(17ms);
            accepted += activity->submit(small.view) ? 1 : 0;
        }
        EXPECT_GE(accepted, 10);
        detach();
    }

    TEST_F(CameraVideoSourceTest, RotationTravelsWithTheFrame) {
        auto frame = planar(CameraPixelFormat::I420, {100, 128, 128});
        frame.view.rotation = 90;
        ASSERT_TRUE(submit(frame.view));
        EXPECT_EQ(sink.rotation(), webrtc::kVideoRotation_90);
    }

    TEST_F(CameraVideoSourceTest, MalformedFramesAreRefused) {
        auto frame = planar(CameraPixelFormat::Nv12, {100, 128, 128});
        auto short_stride = frame.view;
        short_stride.strides[1] = kWidth - 2;
        auto missing_plane = frame.view;
        missing_plane.planes[1] = nullptr;
        auto truncated = frame.view;
        truncated.plane_sizes[0] -= 1;
        auto odd_rotation = frame.view;
        odd_rotation.rotation = 45;
        auto empty = frame.view;
        empty.width = 0;
        for (const auto* view : {&short_stride, &missing_plane, &truncated, &odd_rotation, &empty}) {
            EXPECT_FALSE(submit(*view));
        }
        EXPECT_EQ(sink.count(), 0);
    }

    TEST(DecodedVideoSinkTest, Nv12PlanesReachTheViewerWithoutAnI420CopyAndKeepTheirOwner) {
        using namespace driscord::media;
        auto pixels = webrtc::NV12Buffer::Create(16, 4, 20, 20);
        std::memset(pixels->MutableDataY(), 99, pixels->StrideY() * pixels->height());
        std::memset(pixels->MutableDataUV(), 177, pixels->StrideUV() * (pixels->height() / 2));
        const auto* y = pixels->DataY();
        const auto* uv = pixels->DataUV();
        DecodedVideoFrameView received;
        detail::DecodedVideoSink sink(
            [&](VideoFrameView frame) { received = std::get<DecodedVideoFrameView>(std::move(frame)); });
        {
            auto frame = webrtc::VideoFrame::Builder().set_video_frame_buffer(pixels).set_timestamp_us(123).build();
            sink.OnFrame(frame);
        }
        ASSERT_EQ(received.format, DecodedVideoFormat::Nv12);
        EXPECT_EQ(received.y, y);
        EXPECT_EQ(received.u, uv);
        EXPECT_EQ(received.v, nullptr);
        EXPECT_EQ(received.y_stride, 20);
        EXPECT_EQ(received.u_stride, 20);
        EXPECT_EQ(received.timestamp_us, 123);
        ASSERT_TRUE(received.keep_alive);
        pixels = nullptr;
        EXPECT_EQ(received.y[3 * 20 + 15], 99);
        EXPECT_EQ(received.u[20 + 15], 177);
    }

    TEST(DecodedVideoSinkTest, I420PlanesReachTheViewerDirectlyAndKeepTheirOwner) {
        using namespace driscord::media;
        auto pixels = webrtc::I420Buffer::Create(16, 4);
        std::memset(pixels->MutableDataY(), 42, pixels->StrideY() * pixels->height());
        std::memset(pixels->MutableDataU(), 111, pixels->StrideU() * pixels->ChromaHeight());
        std::memset(pixels->MutableDataV(), 222, pixels->StrideV() * pixels->ChromaHeight());
        const auto* y = pixels->DataY();
        const auto* u = pixels->DataU();
        const auto* v = pixels->DataV();
        DecodedVideoFrameView received;
        detail::DecodedVideoSink sink(
            [&](VideoFrameView frame) { received = std::get<DecodedVideoFrameView>(std::move(frame)); });
        {
            auto frame = webrtc::VideoFrame::Builder().set_video_frame_buffer(pixels).set_timestamp_us(456).build();
            sink.OnFrame(frame);
        }
        ASSERT_EQ(received.format, DecodedVideoFormat::I420);
        EXPECT_EQ(received.y, y);
        EXPECT_EQ(received.u, u);
        EXPECT_EQ(received.v, v);
        EXPECT_EQ(received.timestamp_us, 456);
        ASSERT_TRUE(received.keep_alive);
        pixels = nullptr;
        EXPECT_EQ(received.y[0], 42);
        EXPECT_EQ(received.u[0], 111);
        EXPECT_EQ(received.v[0], 222);
    }

    TEST(DecodedVideoSinkTest, LockFreeCloseWaitsForInFlightDeliveryAndRejectsLateFrames) {
        using namespace driscord::media;
        auto pixels = webrtc::NV12Buffer::Create(16, 4);
        auto frame = webrtc::VideoFrame::Builder().set_video_frame_buffer(pixels).set_timestamp_us(1).build();

        std::mutex gate_mutex;
        std::condition_variable gate_cv;
        bool entered = false;
        bool release = false;
        std::atomic<int> deliveries{0};
        detail::DecodedVideoSink sink([&](VideoFrameView) {
            deliveries.fetch_add(1, std::memory_order_relaxed);
            std::unique_lock lock(gate_mutex);
            entered = true;
            gate_cv.notify_all();
            gate_cv.wait(lock, [&] { return release; });
        });

        std::thread producer([&] { sink.OnFrame(frame); });
        {
            std::unique_lock lock(gate_mutex);
            gate_cv.wait(lock, [&] { return entered; });
        }

        sink.begin_close();
        // Late frame after begin_close must be dropped immediately without blocking.
        sink.OnFrame(frame);
        EXPECT_EQ(deliveries.load(std::memory_order_relaxed), 1);

        std::atomic<bool> idle_done{false};
        std::thread closer([&] {
            sink.wait_idle();
            idle_done.store(true, std::memory_order_release);
        });
        {
            std::scoped_lock lock(gate_mutex);
            release = true;
        }
        gate_cv.notify_all();
        producer.join();
        closer.join();
        EXPECT_TRUE(idle_done.load(std::memory_order_acquire));

        // Stress concurrent OnFrame + begin_close/wait_idle teardown.
        for (int iter = 0; iter < 100; ++iter) {
            std::atomic<int> count{0};
            std::atomic<bool> stop{false};
            auto temp = std::make_unique<detail::DecodedVideoSink>(
                [&](VideoFrameView) { count.fetch_add(1, std::memory_order_relaxed); });
            std::thread worker([&] {
                while (!stop.load(std::memory_order_acquire)) {
                    temp->OnFrame(frame);
                }
            });
            while (count.load(std::memory_order_relaxed) == 0) {
                std::this_thread::yield();
            }
            temp->begin_close();
            stop.store(true, std::memory_order_release);
            worker.join();
            temp->wait_idle();
            temp.reset();
        }
    }

    TEST(DecodedAudioSinkTest, LockFreeCloseWaitsForInFlightDeliveryAndRejectsLateFrames) {
        using namespace driscord::media;
        std::array<int16_t, 960> pcm{};

        std::mutex gate_mutex;
        std::condition_variable gate_cv;
        bool entered = false;
        bool release = false;
        std::atomic<int> deliveries{0};
        detail::DecodedAudioSink sink([&](DecodedAudioFrameView) {
            deliveries.fetch_add(1, std::memory_order_relaxed);
            std::unique_lock lock(gate_mutex);
            entered = true;
            gate_cv.notify_all();
            gate_cv.wait(lock, [&] { return release; });
        });

        std::thread producer([&] { sink.OnData(pcm.data(), 16, 48000, 2, 480); });
        {
            std::unique_lock lock(gate_mutex);
            gate_cv.wait(lock, [&] { return entered; });
        }

        sink.begin_close();
        sink.OnData(pcm.data(), 16, 48000, 2, 480);
        EXPECT_EQ(deliveries.load(std::memory_order_relaxed), 1);

        std::atomic<bool> idle_done{false};
        std::thread closer([&] {
            sink.wait_idle();
            idle_done.store(true, std::memory_order_release);
        });
        {
            std::scoped_lock lock(gate_mutex);
            release = true;
        }
        gate_cv.notify_all();
        producer.join();
        closer.join();
        EXPECT_TRUE(idle_done.load(std::memory_order_acquire));

        for (int iter = 0; iter < 100; ++iter) {
            std::atomic<int> count{0};
            std::atomic<bool> stop{false};
            auto temp = std::make_unique<detail::DecodedAudioSink>(
                [&](DecodedAudioFrameView) { count.fetch_add(1, std::memory_order_relaxed); });
            std::thread worker([&] {
                while (!stop.load(std::memory_order_acquire)) {
                    temp->OnData(pcm.data(), 16, 48000, 2, 480);
                }
            });
            while (count.load(std::memory_order_relaxed) == 0) {
                std::this_thread::yield();
            }
            temp->begin_close();
            stop.store(true, std::memory_order_release);
            worker.join();
            temp->wait_idle();
            temp.reset();
        }
    }

    TEST(RemoteAudioSinkTest, SetPlaybackDeduplicatesUnchangedStateAfterFirstApply) {
        class FakeAudioSource : public webrtc::AudioSourceInterface {
        public:
            SourceState state() const override { return kLive; }
            bool remote() const override { return true; }
            void RegisterObserver(webrtc::ObserverInterface*) override {}
            void UnregisterObserver(webrtc::ObserverInterface*) override {}
            void SetVolume(double volume) override {
                last_volume = volume;
                ++volume_calls;
            }
            std::atomic<int> volume_calls{0};
            std::atomic<double> last_volume{-1.0};
        };

        class FakeAudioTrack : public webrtc::AudioTrackInterface {
        public:
            explicit FakeAudioTrack(webrtc::scoped_refptr<FakeAudioSource> source)
                : source_(std::move(source)) {}
            std::string kind() const override { return kAudioKind; }
            std::string id() const override { return "audio-1"; }
            bool enabled() const override { return enabled_.load(); }
            bool set_enabled(bool enable) override {
                enabled_.store(enable);
                ++enabled_calls;
                return true;
            }
            TrackState state() const override { return kLive; }
            void RegisterObserver(webrtc::ObserverInterface*) override {}
            void UnregisterObserver(webrtc::ObserverInterface*) override {}
            webrtc::AudioSourceInterface* GetSource() const override { return source_.get(); }
            void AddSink(webrtc::AudioTrackSinkInterface*) override {}
            void RemoveSink(webrtc::AudioTrackSinkInterface*) override {}
            std::atomic<bool> enabled_{true};
            std::atomic<int> enabled_calls{0};

        private:
            webrtc::scoped_refptr<FakeAudioSource> source_;
        };

        auto signaling = webrtc::Thread::Create();
        ASSERT_TRUE(signaling->Start());
        auto source = webrtc::make_ref_counted<FakeAudioSource>();
        auto track = webrtc::make_ref_counted<FakeAudioTrack>(source);
        auto sink = std::make_shared<driscord::media::detail::RemoteAudioSink>(track, nullptr, signaling.get());

        // First call with default values (1.0, true) must still apply.
        sink->set_playback(1.0, true);
        signaling->BlockingCall([] {});
        EXPECT_EQ(track->enabled_calls.load(), 1);
        EXPECT_EQ(source->volume_calls.load(), 1);
        EXPECT_TRUE(track->enabled());
        EXPECT_DOUBLE_EQ(source->last_volume.load(), 1.0);

        // Identical values are deduplicated without posting a redundant task.
        sink->set_playback(1.0, true);
        signaling->BlockingCall([] {});
        EXPECT_EQ(track->enabled_calls.load(), 1);
        EXPECT_EQ(source->volume_calls.load(), 1);

        // Volume change posts and applies; repeating it is deduplicated.
        sink->set_playback(0.5, true);
        signaling->BlockingCall([] {});
        EXPECT_EQ(track->enabled_calls.load(), 2);
        EXPECT_EQ(source->volume_calls.load(), 2);
        EXPECT_DOUBLE_EQ(source->last_volume.load(), 0.5);

        sink->set_playback(0.5, true);
        signaling->BlockingCall([] {});
        EXPECT_EQ(track->enabled_calls.load(), 2);
        EXPECT_EQ(source->volume_calls.load(), 2);

        // Enabled toggle posts and applies.
        sink->set_playback(0.5, false);
        signaling->BlockingCall([] {});
        EXPECT_EQ(track->enabled_calls.load(), 3);
        EXPECT_EQ(source->volume_calls.load(), 3);
        EXPECT_FALSE(track->enabled());

        sink.reset();
        signaling->Stop();
    }

} // namespace
