#pragma once
#include "config.hpp"
#include "media/types.hpp"

#include "media/video/camera/frame.hpp"
#include "media/video/camera/state.hpp"
#include "media/video/start_requests.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace driscord::media {

    class CameraSource {
    public:
        virtual ~CameraSource() = default;
        virtual void open(uint64_t opening, const std::string& device_id) = 0;
        virtual void close() = 0;
    };

    namespace detail {
        class CameraVideoSource;
    }

    class CameraCapture final {
    public:
        struct Callbacks {
            std::function<bool()> ready;
            std::function<void(uint64_t, StartResult)> on_start_finished;
            std::function<void(CameraState::State)> on_changed;
            std::function<void(CameraFailure, CameraState::State)> on_failed;
            std::function<void(std::string)> on_device_chosen;
        };

        explicit CameraCapture(Callbacks callbacks = {},
                               int max_pixels = stream_defaults::kCameraMaxWidth * stream_defaults::kCameraMaxHeight,
                               int max_fps = stream_defaults::kCameraMaxFps);
        ~CameraCapture();

        CameraCapture(const CameraCapture&) = delete;
        CameraCapture& operator=(const CameraCapture&) = delete;

        void shutdown();

        void set_source(CameraSource* source);
        void load_device(std::string device_id);
        [[nodiscard]] std::string device() const;
        void choose_device(std::string device_id);

        void open_preview();
        void close_preview();
        uint64_t request_start();
        void request_stop();

        void source_failed(uint64_t opening, CameraFailure failure);
        [[nodiscard]] bool opening(uint64_t opening) const;

        [[nodiscard]] CameraState::State state() const;
        [[nodiscard]] std::optional<CameraFailure> failure() const;
        [[nodiscard]] bool active() const;

        bool submit_frame(const CameraFrameView& frame);
        void offer_frame(std::function<void(CameraCapture&)> job);

    private:
        friend class LiveKitClient;

        struct Step;

        void answer_start(uint64_t request);
        [[nodiscard]] StartResult start(uint64_t request);
        void stop();
        void fail(uint64_t opening, CameraFailure failure);
        void choose(const std::string& device_id);
        void change(CameraState::Source (CameraState::*transition)());
        [[nodiscard]] Step step_locked(CameraState::State before, CameraState::Source source);
        void carry_out(const Step& step);
        detail::CameraVideoSource* video_source() const;
        int max_fps() const;
        void convert_frames();

        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace driscord::media
