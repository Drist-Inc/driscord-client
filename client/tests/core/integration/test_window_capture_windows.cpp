#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/gpu/windows/d3d11_device.hpp"
#include "media/video/screen/video_source.hpp"
#include "wait_helpers.hpp"

#include "api/make_ref_counted.h"
#include "api/video/video_frame.h"
#include "api/video/video_sink_interface.h"

#include <dwmapi.h>
#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <thread>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;

    class WindowCapture
        : public testing::Test
        , public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
    protected:
        void SetUp() override {
            if (DesktopVideoSource::sources(DesktopCaptureKind::Screen).empty())
                GTEST_SKIP() << "No interactive desktop";

            std::promise<HWND> ready;
            auto created = ready.get_future();
            ui = std::thread([ready = std::move(ready)]() mutable {
                HWND handle = CreateWindowExW(0,
                                              L"STATIC",
                                              L"Driscord capture test",
                                              WS_OVERLAPPEDWINDOW | WS_VISIBLE | SS_BLACKRECT,
                                              32,
                                              32,
                                              640,
                                              360,
                                              nullptr,
                                              nullptr,
                                              GetModuleHandleW(nullptr),
                                              nullptr);
                if (handle) {
                    UpdateWindow(handle);
                    DwmFlush();
                }
                ready.set_value(handle);
                MSG msg{};
                while (handle && IsWindow(handle) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
                    DispatchMessageW(&msg);
                }
            });
            window = created.get();
            ASSERT_NE(window, nullptr);
        }

        void close_window() {
            if (ui.joinable()) {
                if (window)
                    PostMessageW(window, WM_CLOSE, 0, 0);
                ui.join();
            }
        }

        void TearDown() override {
            if (source) {
                source->stop_capture();
                static_cast<webrtc::VideoTrackSourceInterface*>(source.get())->RemoveSink(this);
            }
            close_window();
        }

        bool start(DesktopVideoSource::GpuDeviceProvider provider = {}) {
            source = webrtc::make_ref_counted<DesktopVideoSource>(
                [](std::string) {},
                [&] { ended = true; },
                [](bool) {},
                [&](PreviewMode, VideoFrameView frame) { preview_width = std::get<BgraVideoFrameView>(frame).width; },
                std::move(provider));
            static_cast<webrtc::VideoTrackSourceInterface*>(source.get())
                ->AddOrUpdateSink(this, webrtc::VideoSinkWants{});
            return source->start_capture(DesktopCaptureKind::Window,
                                         reinterpret_cast<int64_t>(window),
                                         30,
                                         0,
                                         0,
                                         WindowCaptureMethod::Wgc);
        }

        void OnFrame(const webrtc::VideoFrame& frame) override {
            last = frame.video_frame_buffer();
            width = frame.width();
        }

        std::thread ui;
        HWND window = nullptr;
        webrtc::scoped_refptr<DesktopVideoSource> source;
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> last;
        std::atomic<int> width{}, preview_width{};
        std::atomic<bool> ended{};
    };

    TEST_F(WindowCapture, StaticResizeReachesBothPreviewAndSender) {
        ASSERT_TRUE(start());
        source->set_preview_enabled(true, true);
        ASSERT_TRUE(test_util::wait_until([&] { return width > 0 && preview_width > 0; }));
        const int before = width;
        const int preview_before = preview_width;
        ASSERT_TRUE(SetWindowPos(window, nullptr, 32, 32, 800, 450, SWP_NOZORDER | SWP_NOACTIVATE));
        ASSERT_TRUE(test_util::wait_until([&] { return width > before && preview_width > preview_before; }))
            << "original=" << before << " sender=" << width.load() << " preview=" << preview_width.load();
        ASSERT_TRUE(SetWindowPos(window, nullptr, 32, 32, 640, 360, SWP_NOZORDER | SWP_NOACTIVATE));
        EXPECT_TRUE(test_util::wait_until([&] { return width == before && preview_width == preview_before; }));
    }

    TEST_F(WindowCapture, NativeFrameCanOutliveTheClosedWindowAndCaptureThread) {
        auto devices = enumerate_d3d_devices();
        if (devices.empty())
            GTEST_SKIP() << "No D3D11 capture device";

        ASSERT_TRUE(start([d3d = devices.front()](auto) {
            HardwareDevice device;
            device.d3d = d3d;
            return device;
        }));
        ASSERT_TRUE(test_util::wait_until([&] { return width > 0; }));
        close_window();
        ASSERT_TRUE(test_util::wait_until([&] { return ended.load(); }));
        source->stop_capture();
        ASSERT_TRUE(last);
        ASSERT_EQ(last->type(), webrtc::VideoFrameBuffer::Type::kNative);
        // The encoder can drop the last reference on a thread without COM.
        std::thread([frame = std::move(last)]() mutable { frame = nullptr; }).join();
    }
} // namespace
