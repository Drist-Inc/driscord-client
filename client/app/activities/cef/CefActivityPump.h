#pragma once

#include <QDeadlineTimer>
#include <QTimer>
#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

class CefActivityPump final {
public:
    static constexpr int kFallbackMs = 33;
    static constexpr int kQuiescentFallbackMs = 1000;

    explicit CefActivityPump(std::function<void()> work)
        : work_(std::move(work)) {
        timer_.setSingleShot(true);
        timer_.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer_, &QTimer::timeout, &timer_, [this] { pump(); });
    }

    static QDeadlineTimer deadline(qint64 delay) {
        return QDeadlineTimer(std::clamp<qint64>(delay, 0, kQuiescentFallbackMs), Qt::PreciseTimer);
    }

    void schedule(QDeadlineTimer due) {
        if (!running_)
            return;
        if (due.remainingTime() <= 0) {
            explicitDue_.reset();
            if (pumping_) {
                immediateWake_ = true;
                return;
            }
            pump();
            return;
        }
        // Per CEF's OnScheduleMessagePumpWork contract, a positive delay replaces
        // any previously scheduled explicit request without cancelling immediate
        // activation wakeups or extending the independent watchdog bound.
        explicitDue_ = due;
        rearm();
    }

    void setQuiescent(bool quiescent) {
        if (!running_)
            return;
        const bool nextActive = !quiescent;
        if (active_ == nextActive)
            return;
        active_ = nextActive;
        if (active_) {
            immediateWake_ = true;
        } else if (lastWorkDone_) {
            watchdogDue_ = QDeadlineTimer::addNSecs(*lastWorkDone_, qint64{kQuiescentFallbackMs} * 1'000'000);
        }
        rearm();
    }

    [[nodiscard]] bool quiescent() const noexcept { return !active_; }

    void start() {
        running_ = true;
        active_ = true;
        immediateWake_ = true;
        explicitDue_.reset();
        watchdogDue_.reset();
        lastWorkDone_.reset();
        rearm();
    }

    void stop() {
        running_ = false;
        immediateWake_ = false;
        explicitDue_.reset();
        watchdogDue_.reset();
        lastWorkDone_.reset();
        timer_.stop();
    }

private:
    [[nodiscard]] int fallbackMs() const noexcept { return active_ ? kFallbackMs : kQuiescentFallbackMs; }

    void startTimer(int delayMs, Qt::TimerType type) {
        timer_.setTimerType(type);
        timer_.start(delayMs);
    }

    void rearm() {
        if (!running_ || pumping_)
            return;
        if (immediateWake_) {
            startTimer(0, Qt::PreciseTimer);
            return;
        }
        std::optional<QDeadlineTimer> earliest;
        bool explicitWins = false;
        if (watchdogDue_)
            earliest = *watchdogDue_;
        if (explicitDue_ && (!earliest || *explicitDue_ <= *earliest)) {
            earliest = *explicitDue_;
            explicitWins = true;
        }
        if (!earliest) {
            timer_.stop();
            return;
        }
        const qint64 remaining = earliest->remainingTime();
        if (remaining <= 0) {
            startTimer(0, Qt::PreciseTimer);
            return;
        }
        const Qt::TimerType type =
            (!active_ && !explicitWins && remaining > kFallbackMs) ? Qt::CoarseTimer : Qt::PreciseTimer;
        startTimer(static_cast<int>(remaining), type);
    }

    void pump() {
        if (!running_)
            return;
        if (pumping_) {
            immediateWake_ = true;
            return;
        }
        immediateWake_ = false;
        if (explicitDue_ && explicitDue_->hasExpired())
            explicitDue_.reset();
        watchdogDue_.reset();
        timer_.stop();
        pumping_ = true;
        work_();
        pumping_ = false;
        if (!running_)
            return;
        lastWorkDone_ = QDeadlineTimer::current(Qt::PreciseTimer);
        watchdogDue_ = QDeadlineTimer::addNSecs(*lastWorkDone_, qint64{fallbackMs()} * 1'000'000);
        rearm();
    }

    std::function<void()> work_;
    QTimer timer_;
    bool active_ = true;
    bool running_ = false;
    bool immediateWake_ = false;
    bool pumping_ = false;
    std::optional<QDeadlineTimer> explicitDue_;
    std::optional<QDeadlineTimer> watchdogDue_;
    std::optional<QDeadlineTimer> lastWorkDone_;
};
