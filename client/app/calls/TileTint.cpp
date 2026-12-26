#include "calls/TileTint.h"
#include <QDebug>
#include <QMetaObject>

TileTint::TileTint(QObject* parent)
    : QObject(parent) {}

void TileTint::setProvider(QObject* provider) {
    if (m_provider == provider)
        return;
    if (m_provider)
        disconnect(m_provider, nullptr, this, nullptr);
    m_provider = provider;
    if (provider && !connect(provider, SIGNAL(colorReady(QString, QColor)), this, SLOT(onColorReady(QString, QColor))))
        qWarning() << "[tint] no avatar colours from" << provider;
    emit providerChanged();
    resolve();
}

void TileTint::setUrl(const QString& url) {
    if (m_url == url)
        return;
    m_url = url;
    emit urlChanged();
    resolve();
}

void TileTint::onColorReady(const QString& url, const QColor& color) {
    if (url == m_url && color.isValid())
        show(color);
}

void TileTint::resolve() {
    QColor known;
    if (m_provider && !m_url.isEmpty()) {
        QMetaObject::invokeMethod(m_provider, "colorFor", Q_RETURN_ARG(QColor, known), Q_ARG(QString, m_url));
        if (!known.isValid())
            QMetaObject::invokeMethod(m_provider, "prefetch", Q_ARG(QString, m_url));
    }
    show(known.isValid() ? known : QColor(Qt::transparent));
}

void TileTint::show(const QColor& color) {
    if (color == m_color)
        return;
    m_color = color;
    emit colorChanged();
}

QObject* TileTint::provider() const { return m_provider; }

QString TileTint::url() const { return m_url; }

QColor TileTint::color() const { return m_color; }
