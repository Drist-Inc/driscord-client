#pragma once

#include <QString>

#include <expected>

std::expected<QString, QString>
linuxInviteDesktopEntry(const QString& executable, const QString& apiBaseUrl, const QString& profileName);
std::expected<void, QString> registerLinuxInviteProtocol(const QString& apiBaseUrl, const QString& profileName);
