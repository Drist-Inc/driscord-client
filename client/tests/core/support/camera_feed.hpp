#pragma once

#include "media/video/camera/frame.hpp"
#include "media_generators.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <thread>
#include <utility>

namespace test_util {

    class CameraFeed {
    public:
        using Submit = std::function<void(const driscord::media::CameraFrameView&)>;

        CameraFeed(Submit submit, uint8_t seed, int width = kScreenWidth, int height = kScreenHeight, int fps = 30)
            : thread_([this, submit = std::move(submit), seed, width, height, fps] {
                auto next = std::chrono::steady_clock::now();
                for (size_t frame = 0; running_; ++frame) {
                    const auto bgra = make_bgra_frame(width, height, seed, frame);
                    driscord::media::CameraFrameView view;
                    view.format = driscord::media::CameraPixelFormat::Bgra;
                    view.width = width;
                    view.height = height;
                    view.planes[0] = bgra.data();
                    view.strides[0] = width * 4;
                    view.plane_sizes[0] = bgra.size();
                    submit(view);
                    next += std::chrono::microseconds(1'000'000 / fps);
                    std::this_thread::sleep_until(next);
                }
            }) {}

        ~CameraFeed() { stop(); }

        CameraFeed(const CameraFeed&) = delete;
        CameraFeed& operator=(const CameraFeed&) = delete;

        void stop() {
            running_ = false;
            if (thread_.joinable()) {
                thread_.join();
            }
        }

    private:
        std::atomic<bool> running_{true};
        std::thread thread_;
    };

} // namespace test_util
