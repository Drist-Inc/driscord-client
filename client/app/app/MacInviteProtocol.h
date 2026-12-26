#pragma once

#include <QString>
#include <expected>

[[nodiscard]] std::expected<void, QString> registerMacInviteProtocol();
