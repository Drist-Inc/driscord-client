#pragma once
#include "config.hpp"
#include <QString>

struct AppConfig {
    int screenFps = stream_defaults::kDefaultScreenFps;
    QString updateUrl;
    QString updateChannel;
    QString updatePublicKey;
    QString activityRuntimeDirectory;
    bool allowUnsignedActivityRuntimes = false;
    bool prepareUpdatesBeforeAuth = false;

    static AppConfig load(const QString& profileName = {});
};
