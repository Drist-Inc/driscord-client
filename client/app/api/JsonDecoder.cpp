#include "api/JsonDecoder.h"
#include "config.hpp"

#include <QMetaObject>
#include <QObject>
#include <utility>

JsonDecoder::JsonDecoder(QObject& owner)
    : m_dispatch(new QObject, [](QObject* dispatcher) { dispatcher->deleteLater(); })
    , m_generation(std::make_shared<std::atomic_uint64_t>(0))
#if QT_CONFIG(thread)
    , m_worker(driscord::client_config::kDecodeQueueJobs, driscord::client_config::kDecodeQueueBytes)
#else
    , m_queue(std::make_shared<Queue>())
#endif
{
    m_dispatch->moveToThread(owner.thread());
}

JsonDecoder::~JsonDecoder() {
    cancel();
#if QT_CONFIG(thread)
    m_worker.stop();
#endif
}

bool JsonDecoder::submit(std::size_t bytes, Work work) {
    const auto generation = m_generation;
    const auto serial = generation->load();
#if QT_CONFIG(thread)
    return m_worker.post(bytes, [dispatcher = m_dispatch, generation, serial, work = std::move(work)] {
        if (generation->load() != serial)
            return;
        auto delivery = work();
        if (generation->load() != serial)
            return;
        QMetaObject::invokeMethod(
            dispatcher.get(),
            [generation, serial, delivery = std::move(delivery)] {
                if (generation->load() == serial && delivery)
                    delivery();
            },
            Qt::QueuedConnection);
    });
#else
    const auto queue = m_queue;
    if (queue->jobs >= driscord::client_config::kDecodeQueueJobs ||
        bytes > driscord::client_config::kDecodeQueueBytes - queue->bytes)
        return false;

    ++queue->jobs;
    queue->bytes += bytes;
    const bool queued = QMetaObject::invokeMethod(
        m_dispatch.get(),
        [queue, generation, serial, bytes, work = std::move(work)] {
            auto delivery = generation->load() == serial ? work() : Delivery{};
            --queue->jobs;
            queue->bytes -= bytes;
            if (generation->load() == serial && delivery)
                delivery();
        },
        Qt::QueuedConnection);
    if (!queued) {
        --queue->jobs;
        queue->bytes -= bytes;
    }
    return queued;
#endif
}

void JsonDecoder::cancel() { m_generation->fetch_add(1); }
