#pragma once
#include <QColor>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>

class TileTint : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject* provider READ provider WRITE setProvider NOTIFY providerChanged)
    Q_PROPERTY(QString url READ url WRITE setUrl NOTIFY urlChanged)
    Q_PROPERTY(QColor color READ color NOTIFY colorChanged)
public:
    explicit TileTint(QObject* parent = nullptr);

    QObject* provider() const;
    void setProvider(QObject* provider);
    QString url() const;
    void setUrl(const QString& url);
    QColor color() const;

signals:
    void providerChanged();
    void urlChanged();
    void colorChanged();

private slots:
    void onColorReady(const QString& url, const QColor& color);

private:
    void resolve();
    void show(const QColor& color);

    QPointer<QObject> m_provider;
    QString m_url;
    QColor m_color = Qt::transparent;
};
