#include "app/AppConfig.h"
#include "driscord/client_build_config.hpp"
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>

static QString findConfigFile(const QString& profileName) {
    QStringList candidates;
    const auto storageName = QString::fromLatin1(driscord::kStorageName);
    const QString relativePath = profileName.isEmpty()
                                     ? QStringLiteral("/%1/config.json").arg(storageName)
                                     : QStringLiteral("/%1/profiles/%2/config.json").arg(storageName, profileName);
#ifdef Q_OS_WIN
    if (const QString appData = qEnvironmentVariable("LOCALAPPDATA"); !appData.isEmpty())
        candidates << appData + relativePath;
#else
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME");
    candidates << (xdg.isEmpty() ? QDir::homePath() + "/.config" : xdg) + relativePath;
#endif
    if (profileName.isEmpty()) {
        if (storageName == QLatin1StringView("driscord"))
            candidates << QDir::currentPath() + "/config.json";
        candidates << QDir::currentPath() + QStringLiteral("/%1.json").arg(storageName);
    }

    for (const auto& path : std::as_const(candidates)) {
        if (QFile::exists(path)) {
            qDebug().noquote() << "[config] loaded from" << path;
            return path;
        }
    }

    qDebug().noquote() << "[config] no config file found, using defaults";
    return {};
}

AppConfig AppConfig::load(const QString& profileName) {
    AppConfig cfg;

    QString path = findConfigFile(profileName);
    if (path.isEmpty())
        return cfg;

    QFile f(path);
    if (!f.open(QFile::ReadOnly))
        return cfg;

    QJsonParseError parseError;
    const auto doc = QJsonDocument::fromJson(f.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        qWarning().noquote() << "[config]" << path << "is not valid JSON at offset" << parseError.offset << "-"
                             << parseError.errorString() << "- using the defaults";
        return cfg;
    }
    const auto obj = doc.object();

    if (obj.contains("screen_fps")) {
        const int configuredFps = obj["screen_fps"].toInt(cfg.screenFps);
        if (std::ranges::find(stream_defaults::kScreenFrameRates, configuredFps) !=
            stream_defaults::kScreenFrameRates.end())
            cfg.screenFps = configuredFps;
    }
    cfg.updateUrl = obj["update_url"].toString();
    cfg.updateChannel = obj["update_channel"].toString();
    cfg.updatePublicKey = obj["update_public_key"].toString();

    return cfg;
}
