#include "media/video/camera/capture.hpp"
#include "media/video/camera/video_source.hpp"
#include "utils/delayed_worker.hpp"
#include "utils/log.hpp"

#include "api/make_ref_counted.h"

#include <mutex>
#include <utility>

namespace {
    using namespace driscord;
    using namespace driscord::media;

    void drive(CameraSource& source, CameraState::Source what, uint64_t opening, const std::string& device) {
        switch (what) {
            case CameraState::Source::Keep:
                return;
            case CameraState::Source::Open:
                source.open(opening, device);
                return;
            case CameraState::Source::Reopen:
                source.close();
                source.open(opening, device);
                return;
            case CameraState::Source::Close:
                source.close();
                return;
        }
        LOG_ERROR() << "Camera: unknown source step " << static_cast<int>(what);
    }

    bool opens(CameraState::Source what) {
        switch (what) {
            case CameraState::Source::Keep:
            case CameraState::Source::Close:
                return false;
            case CameraState::Source::Open:
            case CameraState::Source::Reopen:
                return true;
        }
        LOG_ERROR() << "Camera: unknown source step " << static_cast<int>(what);
        return false;
    }

    bool sending(CameraState::State state) { return state == CameraState::State::Sending; }
} // namespace

namespace driscord::media {

    struct CameraCapture::Impl final {
        const webrtc::scoped_refptr<detail::CameraVideoSource> video_source;
        const Callbacks callbacks_;
        const int max_fps_;
        mutable std::mutex mutex_;
        StartRequests requests_;
        CameraState state_;
        std::string device_;
        uint64_t opening_ = 0;
        std::mutex capture_source_mutex_;
        CameraSource* capture_source_ = nullptr;
        std::optional<std::function<void(CameraCapture&)>> mailbox_;
        utils::DelayedWorker converter_;
        utils::DelayedWorker worker_;

        explicit Impl(Callbacks callbacks, int max_pixels, int max_fps)
            : video_source(webrtc::make_ref_counted<detail::CameraVideoSource>(max_pixels, max_fps))
            , callbacks_(std::move(callbacks))
            , max_fps_(max_fps) {}
    };

    struct CameraCapture::Step {
        CameraState::Source source = CameraState::Source::Keep;
        uint64_t opening = 0;
        std::string device;
    };

    CameraCapture::CameraCapture(Callbacks callbacks, int max_pixels, int max_fps)
        : impl_(std::make_unique<Impl>(std::move(callbacks), max_pixels, max_fps)) {}

    CameraCapture::~CameraCapture() { shutdown(); }

    void CameraCapture::shutdown() {
        impl_->worker_.stop();
        {
            std::scoped_lock lock(impl_->mutex_);
            impl_->state_ = CameraState{};
        }
        impl_->converter_.stop();
        std::optional<std::function<void(CameraCapture&)>> dropped;
        {
            std::scoped_lock lock(impl_->mutex_);
            dropped = std::exchange(impl_->mailbox_, std::nullopt);
        }
        set_source(nullptr);
    }

    void CameraCapture::set_source(CameraSource* source) {
        std::scoped_lock lock(impl_->capture_source_mutex_);
        impl_->capture_source_ = source;
    }

    void CameraCapture::load_device(std::string device_id) {
        std::scoped_lock lock(impl_->mutex_);
        impl_->device_ = std::move(device_id);
    }

    std::string CameraCapture::device() const {
        std::scoped_lock lock(impl_->mutex_);
        return impl_->device_;
    }

    void CameraCapture::choose_device(std::string device_id) {
        impl_->worker_.schedule([this, device_id = std::move(device_id)] { choose(device_id); });
    }

    void CameraCapture::open_preview() {
        impl_->worker_.schedule([this] { change(&CameraState::open_preview); });
    }

    void CameraCapture::close_preview() {
        impl_->worker_.schedule([this] { change(&CameraState::close_preview); });
    }

    uint64_t CameraCapture::request_start() {
        std::scoped_lock lock(impl_->mutex_);
        const auto id = impl_->requests_.request();
        impl_->worker_.schedule([this, id] { answer_start(id); });
        return id;
    }

    void CameraCapture::request_stop() {
        std::scoped_lock lock(impl_->mutex_);
        (void) impl_->requests_.request();
        impl_->worker_.schedule([this] { stop(); });
    }

    void CameraCapture::source_failed(uint64_t opening, CameraFailure failure) {
        impl_->worker_.schedule([this, opening, failure] { fail(opening, failure); });
    }

    bool CameraCapture::opening(uint64_t opening) const {
        std::scoped_lock lock(impl_->mutex_);
        return opening == impl_->opening_ && impl_->state_.open();
    }

    void CameraCapture::answer_start(uint64_t request) {
        bool overtaken = false;
        {
            std::scoped_lock lock(impl_->mutex_);
            overtaken = impl_->requests_.overtaken(request);
        }
        const auto result = overtaken ? StartResult::Overtaken : start(request);
        if (result != StartResult::Started) {
            LOG_INFO() << "Camera: start " << request << " " << to_string(result);
        }
        std::scoped_lock lock(impl_->mutex_);
        impl_->worker_.schedule([this, request, result] {
            if (impl_->callbacks_.on_start_finished) {
                impl_->callbacks_.on_start_finished(request, result);
            }
        });
    }

    StartResult CameraCapture::start(uint64_t request) {
        const bool ready = impl_->callbacks_.ready && impl_->callbacks_.ready();
        Step step;
        {
            std::scoped_lock lock(impl_->mutex_);
            if (impl_->requests_.overtaken(request)) {
                return StartResult::Overtaken;
            }
            if (!ready) {
                return StartResult::NoSession;
            }
            const auto before = impl_->state_.state();
            step = step_locked(before, impl_->state_.send());
        }
        carry_out(step);
        return StartResult::Started;
    }

    void CameraCapture::stop() { change(&CameraState::stop); }

    void CameraCapture::change(CameraState::Source (CameraState::*transition)()) {
        Step step;
        {
            std::scoped_lock lock(impl_->mutex_);
            const auto before = impl_->state_.state();
            step = step_locked(before, (impl_->state_.*transition)());
        }
        carry_out(step);
    }

    void CameraCapture::choose(const std::string& device_id) {
        Step step;
        {
            std::scoped_lock lock(impl_->mutex_);
            const auto before = impl_->state_.state();
            const bool changed = device_id != impl_->device_;
            if (changed) {
                impl_->device_ = device_id;
            }
            impl_->worker_.schedule([this, device_id] {
                if (impl_->callbacks_.on_device_chosen) {
                    impl_->callbacks_.on_device_chosen(device_id);
                }
            });
            const bool retry = changed || before == CameraState::State::Failed;
            step = step_locked(before, retry ? impl_->state_.choose_device() : CameraState::Source::Keep);
        }
        carry_out(step);
    }

    void CameraCapture::fail(uint64_t opening, CameraFailure failure) {
        Step step;
        {
            std::scoped_lock lock(impl_->mutex_);
            if (opening != impl_->opening_ || !impl_->state_.open()) {
                return;
            }
            const auto before = impl_->state_.state();
            LOG_WARNING() << "Camera: " << to_string(failure) << " while " << static_cast<int>(before);
            step = step_locked(before, impl_->state_.fail(failure));
            impl_->worker_.schedule([this, failure, before] {
                if (impl_->callbacks_.on_failed) {
                    impl_->callbacks_.on_failed(failure, before);
                }
            });
        }
        carry_out(step);
    }

    CameraCapture::Step CameraCapture::step_locked(CameraState::State before, CameraState::Source source) {
        const auto after = impl_->state_.state();
        Step step{
            .source = source,
            .opening = opens(source) ? ++impl_->opening_ : impl_->opening_,
            .device = impl_->device_,
        };
        if (after != before) {
            impl_->worker_.schedule([this, after] {
                if (impl_->callbacks_.on_changed) {
                    impl_->callbacks_.on_changed(after);
                }
            });
        }
        return step;
    }

    void CameraCapture::carry_out(const Step& step) {
        std::scoped_lock lock(impl_->capture_source_mutex_);
        if (impl_->capture_source_) {
            drive(*impl_->capture_source_, step.source, step.opening, step.device);
        }
    }

    CameraState::State CameraCapture::state() const {
        std::scoped_lock lock(impl_->mutex_);
        return impl_->state_.state();
    }

    std::optional<CameraFailure> CameraCapture::failure() const {
        std::scoped_lock lock(impl_->mutex_);
        return impl_->state_.failure();
    }

    bool CameraCapture::active() const { return sending(state()); }

    bool CameraCapture::submit_frame(const CameraFrameView& frame) {
        return active() && impl_->video_source->submit(frame);
    }

    void CameraCapture::offer_frame(std::function<void(CameraCapture&)> job) {
        std::function<void(CameraCapture&)> older;
        bool scheduled = false;
        {
            std::scoped_lock lock(impl_->mutex_);
            if (!impl_->state_.open()) {
                return;
            }
            scheduled = impl_->mailbox_.has_value();
            if (scheduled) {
                older = std::exchange(*impl_->mailbox_, std::move(job));
            } else {
                impl_->mailbox_.emplace(std::move(job));
            }
        }
        if (scheduled || impl_->converter_.schedule([this] { convert_frames(); })) {
            return;
        }
        std::optional<std::function<void(CameraCapture&)>> dropped;
        {
            std::scoped_lock lock(impl_->mutex_);
            dropped = std::exchange(impl_->mailbox_, std::nullopt);
        }
    }

    void CameraCapture::convert_frames() {
        for (;;) {
            std::function<void(CameraCapture&)> job;
            bool runs = false;
            {
                std::scoped_lock lock(impl_->mutex_);
                if (impl_->mailbox_) {
                    job = std::exchange(*impl_->mailbox_, {});
                }
                runs = job && impl_->state_.open();
                if (!runs) {
                    impl_->mailbox_.reset();
                }
            }
            if (!runs) {
                return;
            }
            job(*this);
        }
    }

    detail::CameraVideoSource* CameraCapture::video_source() const { return impl_->video_source.get(); }
    int CameraCapture::max_fps() const { return impl_->max_fps_; }

} // namespace driscord::media
