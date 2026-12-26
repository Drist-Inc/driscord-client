#include "app/Timers.h"

#include <algorithm>
#include <utility>

CooldownTimer::CooldownTimer(QObject* context, std::function<void()> onTick) {
    m_timer.setInterval(1000);
    QObject::connect(&m_timer, &QTimer::timeout, context, [this, onTick = std::move(onTick)] {
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(m_until - std::chrono::steady_clock::now()).count();
        m_seconds = std::max(0, static_cast<int>((remaining + 999) / 1000));
        if (m_seconds == 0) {
            m_timer.stop();
        }
        if (onTick)
            onTick();
    });
}

void CooldownTimer::start(int seconds) {
    m_seconds = std::max(seconds, 0);
    if (m_seconds > 0) {
        m_until = std::chrono::steady_clock::now() + std::chrono::seconds(m_seconds);
        m_timer.start();
    } else {
        m_until = {};
        m_timer.stop();
    }
}

int CooldownTimer::seconds() const noexcept { return m_seconds; }
