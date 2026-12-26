#pragma once

#include <QString>
#include <QStringList>
#include <expected>

class QSettings;

bool isInviteProtocolRegistrationLaunch(const QStringList& arguments);

class InviteProtocol final {
public:
    InviteProtocol(QSettings& userRegistration, const QSettings& effectiveRegistration);

    [[nodiscard]] std::expected<void, QString>
    registerClient(const QString& executablePath, const QString& apiBaseUrl, const QString& profileName);

private:
    QSettings& m_userRegistration;
    const QSettings& m_effectiveRegistration;
};
