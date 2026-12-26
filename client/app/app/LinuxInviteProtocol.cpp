#include "app/LinuxInviteProtocol.h"
#include "driscord/client_build_config.hpp"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

namespace {
    const QString kDesktopId = QString::fromLatin1(driscord::kStorageName) + QStringLiteral("-invite.desktop");
    const QString kScheme = QStringLiteral("x-scheme-handler/") + QString::fromLatin1(driscord::kInviteScheme);

    QString desktopArgument(QString argument) {
        // Desktop files unescape their strings before parsing Exec's quotes.
        argument.replace(QLatin1Char('\\'), QStringLiteral("\\\\\\\\"));
        argument.replace(QLatin1Char('"'), QStringLiteral("\\\\\""));
        argument.replace(QLatin1Char('$'), QStringLiteral("\\\\$"));
        argument.replace(QLatin1Char('`'), QStringLiteral("\\\\`"));
        argument.replace(QLatin1Char('%'), QStringLiteral("%%"));
        return QLatin1Char('"') + argument + QLatin1Char('"');
    }

    void associateDesktopFile(const QString& xdgMime) {
        auto* query = new QProcess(QCoreApplication::instance());
        QObject::connect(query, &QProcess::errorOccurred, query, [query] {
            qWarning() << "Cannot query the Driscord URL association:" << query->errorString();
            query->deleteLater();
        });
        QObject::connect(query, &QProcess::finished, query, [query, xdgMime](int exitCode) {
            const auto current = QString::fromUtf8(query->readAllStandardOutput()).trimmed();
            query->deleteLater();
            if (exitCode != 0 || (!current.isEmpty() && current != kDesktopId))
                return;
            auto* registration = new QProcess(QCoreApplication::instance());
            QObject::connect(registration, &QProcess::errorOccurred, registration, [registration] {
                qWarning() << "Cannot register Driscord URLs:" << registration->errorString();
                registration->deleteLater();
            });
            QObject::connect(registration, &QProcess::finished, registration, [registration](int code) {
                if (code != 0)
                    qWarning() << "Cannot register Driscord URLs: xdg-mime exited with" << code;
                registration->deleteLater();
            });
            registration->start(xdgMime, {QStringLiteral("default"), kDesktopId, kScheme});
        });
        query->start(xdgMime, {QStringLiteral("query"), QStringLiteral("default"), kScheme});
    }
} // namespace

std::expected<QString, QString>
linuxInviteDesktopEntry(const QString& executable, const QString& apiBaseUrl, const QString& profileName) {
    for (const auto& argument : {executable, apiBaseUrl, profileName}) {
        if (argument.contains(QLatin1Char('\n')) || argument.contains(QLatin1Char('\r')))
            return std::unexpected(QStringLiteral("Invite handler arguments cannot contain newlines"));
    }
    if (executable.isEmpty() || !QFileInfo(executable).isAbsolute())
        return std::unexpected(QStringLiteral("The invite executable must have an absolute path"));
    if (executable.contains(QLatin1Char('=')))
        return std::unexpected(QStringLiteral("Desktop entry executable paths cannot contain an equal sign"));
    // GIO checks the program before expanding %% in Exec. Keeping the image as
    // an argument also supports executable filenames containing a literal %.
    QString command = QStringLiteral("/usr/bin/env -- ") + desktopArgument(executable) + QStringLiteral(" --api-url ") +
                      desktopArgument(apiBaseUrl);
    if (!profileName.isEmpty())
        command += QStringLiteral(" --profile ") + desktopArgument(profileName);
    command += QStringLiteral(" --invite %u");
    return QStringLiteral("[Desktop Entry]\nType=Application\nName=%1 invitations\nNoDisplay=true\n"
                          "Terminal=false\nX-Driscord-InviteHandler=true\nMimeType=%2;\nExec=")
               .arg(QString::fromLatin1(driscord::kApplicationName), kScheme) +
           command + QLatin1Char('\n');
}

std::expected<void, QString> registerLinuxInviteProtocol(const QString& apiBaseUrl, const QString& profileName) {
    const auto image = qEnvironmentVariable("APPIMAGE");
    const auto executable = image.isEmpty() ? QCoreApplication::applicationFilePath() : image;
    const auto entry = linuxInviteDesktopEntry(executable, apiBaseUrl, profileName);
    if (!entry)
        return std::unexpected(entry.error());
    const auto directory = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
                               .filePath(QStringLiteral("applications"));
    if (!QDir().mkpath(directory))
        return std::unexpected(QStringLiteral("Cannot create the user applications directory"));
    const auto path = QDir(directory).filePath(kDesktopId);
    if (QFileInfo::exists(path)) {
        QSettings existing(path, QSettings::IniFormat);
        existing.setFallbacksEnabled(false);
        const auto owner = existing.value(QStringLiteral("Desktop Entry/X-Driscord-InviteHandler")).toString();
        if (owner != QLatin1StringView("true") || existing.status() != QSettings::NoError)
            return std::unexpected(QStringLiteral("The invite desktop entry belongs to another application"));
    }
    QSaveFile file(path);
    const auto bytes = entry->toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return std::unexpected(QStringLiteral("Cannot write the invite desktop entry"));
    const auto xdgMime = QStandardPaths::findExecutable(QStringLiteral("xdg-mime"));
    if (xdgMime.isEmpty())
        return std::unexpected(QStringLiteral("xdg-mime is required to associate Driscord invitation URLs"));
    associateDesktopFile(xdgMime);
    return {};
}
