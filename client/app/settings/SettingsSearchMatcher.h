#pragma once
#include <QList>
#include <QStringList>
#include <QStringView>
#include <span>
struct SettingsSearchDocument {
    QString key;
    QStringList titles, aliases, hints;
    int order;
};
struct SettingsSearchHit {
    QString key;
    bool fuzzy;
    bool layoutCorrected;
};
QList<SettingsSearchHit> matchSettings(QStringView query, std::span<const SettingsSearchDocument> documents);
