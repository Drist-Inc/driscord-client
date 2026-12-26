#pragma once

#include "activities/cef/CefActivityGpuFrames.h"

#include <memory>
#include <vector>

template<class Storage>
class CefActivityGpuPool final {
public:
    static constexpr std::size_t capacity = kCefGpuFrameSlotsPerBrowser;
    bool trim(std::size_t budget = kCefGpuIdleCacheBytes) {
        bool pending = false;
        Storage* spare = nullptr;
        if (budget != 0) {
            for (const auto& slot : m_slots) {
                if (slot && slot.use_count() == 1 && slot->size == m_recentSize && slot->ready()) {
                    spare = slot.get();
                    break;
                }
            }
        }
        for (auto it = m_slots.begin(); it != m_slots.end();) {
            auto& slot = *it;
            if (slot && slot.use_count() != 1) {
                pending = true;
                ++it;
                continue;
            }
            if (slot && !slot->ready()) {
                pending = true;
                ++it;
                continue;
            }
            const auto bytes = slot ? std::size_t(slot->size.width()) * slot->size.height() * 4 : 0;
            if (slot && slot.get() == spare) {
                ++it;
            } else if (slot && bytes <= budget) {
                budget -= bytes;
                ++it;
            } else {
                it = m_slots.erase(it);
            }
        }
        return pending;
    }

    std::shared_ptr<Storage>* available(const QSize& size, std::size_t limit = capacity) {
        m_recentSize = size;
        trim();
        for (auto it = m_slots.begin(); m_slots.size() > limit && it != m_slots.end();) {
            if (!*it || (it->use_count() == 1 && (*it)->ready()))
                it = m_slots.erase(it);
            else
                ++it;
        }
        m_slots.reserve(limit);
        for (auto& slot : m_slots) {
            if (slot && slot.use_count() == 1 && slot->size == size && slot->ready())
                return &slot;
        }
        for (auto& slot : m_slots) {
            if (!slot)
                return &slot;
        }
        if (m_slots.size() < limit) {
            m_slots.emplace_back();
            return &m_slots.back();
        }
        for (auto& slot : m_slots) {
            if (slot.use_count() == 1 && slot->ready())
                return &slot;
        }
        return nullptr;
    }

private:
    QSize m_recentSize;
    std::vector<std::shared_ptr<Storage>> m_slots;
};
