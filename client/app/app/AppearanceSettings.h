#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class ApiClient;

class AppearanceSettings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(QVariantMap values READ values NOTIFY valuesChanged)
    Q_PROPERTY(QString palette READ palette NOTIFY paletteChanged)
    Q_PROPERTY(QString paletteBase READ paletteBase NOTIFY paletteChanged)
    Q_PROPERTY(QVariantMap catalog READ catalog NOTIFY catalogChanged)
    Q_PROPERTY(bool catalogLoading READ catalogLoading NOTIFY catalogLoadingChanged)

public:
    explicit AppearanceSettings(QObject* parent = nullptr);

    QVariantMap values() const;
    QString palette() const;
    QString paletteBase() const;
    QVariantMap catalog() const;
    bool catalogLoading() const;
    void attachCatalog(ApiClient& api, const QString& settingsKey);
    Q_INVOKABLE void refreshCatalog();
    Q_INVOKABLE QVariantMap defaults() const;
    Q_INVOKABLE QString previewPalette(const QVariantMap& values) const;
    Q_INVOKABLE void apply(const QVariantMap& values);
    Q_INVOKABLE QString wallpaperFile(const QUrl& url) const;
    Q_INVOKABLE QVariantMap importPreset(const QUrl& url) const;
    Q_INVOKABLE bool exportPreset(const QUrl& url, const QVariantMap& values) const;

signals:
    void valuesChanged();
    void paletteChanged();
    void catalogChanged();
    void catalogLoadingChanged();

private:
    void rebuildThemeBases();
    void refreshPalette();
    QString themeBase(const QString& theme) const;

    QVariantMap m_values;
    QString m_palette;
    QString m_paletteBase;
    ApiClient* m_api = nullptr;
    QString m_catalogSettingsKey;
    QVariantMap m_catalog;
    QHash<QString, QString> m_themeBases;
    bool m_catalogLoading = false;
    QTimer m_timer;
};
