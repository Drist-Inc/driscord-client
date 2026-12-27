#include "app/InviteProtocol.h"
#include "driscord/client_build_config.hpp"

#include <QDir>
#include <QFileInfo>
#include <QSettings>

namespace {
    const QString kOwnerKey = QStringLiteral("DriscordProtocolOwner");
    const QString kOwner = QString::fromLatin1(driscord::kApplicationName) + QStringLiteral(" client");
    const QString kLegacyProductionOwner = QStringLiteral("Driscord production client");
    const QString kLocalOwnerKey = QStringLiteral("DriscordLocalGoOwner");
    const QString kLocalOwner = QStringLiteral("Driscord local Go launcher");

    bool availableRegistration(const QSettings& registration) {
        if (registration.allKeys().isEmpty())
            return registration.status() == QSettings::NoError;
        const auto owner = registration.value(kOwnerKey).toString();
        if (!owner.isEmpty())
            return owner == kOwner || owner == kLegacyProductionOwner;
        return registration.value(kLocalOwnerKey).toString() == kLocalOwner;
    }

    QString quotedArgument(const QString& argument) {
        QString quoted(QLatin1Char('"'));
        qsizetype backslashes = 0;
        for (const auto character : argument) {
            if (character == QLatin1Char('\\')) {
                ++backslashes;
                continue;
            }
            if (character == QLatin1Char('"')) {
                quoted += QString(backslashes * 2 + 1, QLatin1Char('\\'));
            } else {
                quoted += QString(backslashes, QLatin1Char('\\'));
            }
            quoted += character;
            backslashes = 0;
        }
        quoted += QString(backslashes * 2, QLatin1Char('\\'));
        quoted += QLatin1Char('"');
        return quoted;
    }
} // namespace

bool isInviteProtocolRegistrationLaunch(const QStringList& arguments) {
    if (qEnvironmentVariableIntValue("DRISCORD_TEST_NO_INVITE_REGISTRATION"))
        return false;
    for (const auto& argument : arguments.mid(1)) {
        if (argument == QLatin1StringView("--invite") || argument.startsWith(QLatin1StringView("--invite=")) ||
            argument == QLatin1StringView("--smoke-test") || argument == QLatin1StringView("--help") ||
            argument == QLatin1StringView("-h") || argument == QLatin1StringView("--version") ||
            argument == QLatin1StringView("-V"))
            return false;
    }
    return !arguments.isEmpty();
}

InviteProtocol::InviteProtocol(QSettings& userRegistration, const QSettings& effectiveRegistration)
    : m_userRegistration(userRegistration)
    , m_effectiveRegistration(effectiveRegistration) {}

std::expected<void, QString>
InviteProtocol::registerClient(const QString& executablePath, const QString& apiBaseUrl, const QString& profileName) {
    const QFileInfo executable(executablePath);
    if (!executable.isAbsolute() || !executable.isFile())
        return std::unexpected(QStringLiteral("the client executable is missing or not an absolute path"));
    if (!availableRegistration(m_userRegistration) || !availableRegistration(m_effectiveRegistration))
        return std::unexpected(QStringLiteral("the invite URI scheme belongs to another application"));
    if (m_userRegistration.status() != QSettings::NoError || m_effectiveRegistration.status() != QSettings::NoError ||
        !m_userRegistration.isWritable())
        return std::unexpected(QStringLiteral("the invite URI registration is not writable"));

    QString command = quotedArgument(QDir::toNativeSeparators(executable.absoluteFilePath()));
    command += QStringLiteral(" --api-url ") + quotedArgument(apiBaseUrl);
    if (!profileName.isEmpty())
        command += QStringLiteral(" --profile ") + quotedArgument(profileName);
    command += QStringLiteral(" --invite \"%1\"");

    m_userRegistration.setValue(
        QStringLiteral("."),
        QStringLiteral("URL:%1 Invite Protocol").arg(QString::fromLatin1(driscord::kApplicationName)));
    m_userRegistration.setValue(QStringLiteral("URL Protocol"), QStringLiteral(""));
    m_userRegistration.setValue(kOwnerKey, kOwner);
    m_userRegistration.setValue(QStringLiteral("DefaultIcon/."),
                                quotedArgument(QDir::toNativeSeparators(executable.absoluteFilePath())) +
                                    QStringLiteral(",0"));
    m_userRegistration.setValue(QStringLiteral("shell/."), QStringLiteral("open"));
    m_userRegistration.setValue(QStringLiteral("shell/open/command/."), command);
    m_userRegistration.remove(kLocalOwnerKey);
    m_userRegistration.remove(QStringLiteral("shell/open/ddeexec"));
    m_userRegistration.remove(QStringLiteral("shell/open/command/DelegateExecute"));
    m_userRegistration.sync();
    if (m_userRegistration.status() != QSettings::NoError)
        return std::unexpected(QStringLiteral("cannot save the driscord: URI registration"));
    return {};
}
