#pragma once
#include "api/gen/schemas.hpp"
#include <QString>

struct TextChannel {
    handlers::ChannelId id;
    QString name;
    bool voice = false;
    bool canSend = false;
    bool canAttach = false;
    bool canManage = false;
    bool permissionsKnown = true;

    bool operator==(const TextChannel&) const = default;
};
