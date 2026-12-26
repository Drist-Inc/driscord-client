#pragma once

#include <QObject>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <functional>
#include <optional>
#include <utility>

template<typename Clock, typename Fn>
void scheduleAt(QObject* context,
                typename Clock::time_point at,
                Fn&& wake,
                std::optional<Qt::TimerType> timerType = std::nullopt) {
    const auto delay =
        std::max(std::chrono::ceil<std::chrono::milliseconds>(at - Clock::now()), std::chrono::milliseconds{0});
    if (timerType)
        QTimer::singleShot(delay, *timerType, context, std::forward<Fn>(wake));
    else
        QTimer::singleShot(delay, context, std::forward<Fn>(wake));
}

class CooldownTimer {
public:
    CooldownTimer(QObject* context, std::function<void()> onTick);

    void start(int seconds);
    [[nodiscard]] int seconds() const noexcept;

private:
    QTimer m_timer;
    int m_seconds = 0;
    std::chrono::steady_clock::time_point m_until{};
};
