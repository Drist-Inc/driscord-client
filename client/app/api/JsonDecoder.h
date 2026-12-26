#pragma once

#include <QtCore/qglobal.h>
#if QT_CONFIG(thread)
#include "utils/serial_worker.hpp"
#endif

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

class QObject;

class JsonDecoder final {
public:
    using Delivery = std::function<void()>;
    using Work = std::function<Delivery()>;

    explicit JsonDecoder(QObject& owner);
    ~JsonDecoder();

    bool submit(std::size_t bytes, Work work);
    void cancel();

private:
    std::shared_ptr<QObject> m_dispatch;
    std::shared_ptr<std::atomic_uint64_t> m_generation;
#if QT_CONFIG(thread)
    utils::SerialWorker m_worker;
#else
    struct Queue {
        std::size_t jobs = 0;
        std::size_t bytes = 0;
    };
    std::shared_ptr<Queue> m_queue;
#endif
};
