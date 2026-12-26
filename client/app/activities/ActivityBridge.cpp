#include "activities/ActivityBridge.h"

#include "activities/ActivitySession.h"
#include "api/activities/protocol.hpp"
#include "config.hpp"

ActivityBridge::ActivityBridge(ActivitySession* owner, std::uint64_t generation, QObject* parent)
    : QObject(parent)
    , m_owner(owner)
    , m_generation(generation) {}

void ActivityBridge::setNavigation(const QString& navigation, const QString& origin) {
    m_navigation = navigation;
    m_origin = origin;
}

void ActivityBridge::disarm() {
    m_navigation.clear();
    m_origin.clear();
}

void ActivityBridge::publish(const QString& value) {
    if (m_owner && !m_navigation.isEmpty() && m_owner->bridgeCurrent(m_generation))
        emit message(value);
}

void ActivityBridge::relay(const QString& navigation, const QString& origin, const QString& value) {
    if (!m_owner || value.size() > static_cast<qsizetype>(driscord::activity_config::kCommandBytes) ||
        m_navigation.isEmpty() || navigation != m_navigation || origin != m_origin ||
        !m_owner->bridgeCurrent(m_generation))
        return;
    const auto bytes = value.toUtf8();
    const auto request = driscord::activities::app_request(std::string_view(bytes.constData(), bytes.size()));
    if (request)
        m_owner->appRequest(m_generation, *request);
}
