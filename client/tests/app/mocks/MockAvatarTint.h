#pragma once

#include "api/directory/users.hpp"

#include <QColor>
#include <QHash>
#include <QObject>
#include <QString>

class MockAvatarTint final : public QObject {
    Q_OBJECT
    Q_PROPERTY(int prefetchCalls READ prefetchCalls NOTIFY prefetchCallsChanged)
    Q_PROPERTY(QObject* images READ images CONSTANT)

public:
    QObject* images() const { return nullptr; }
    int prefetchCalls() const { return prefetchCalls_; }

    Q_INVOKABLE QColor colorFor(const QString& url) const { return colors_.value(url); }
    Q_INVOKABLE int colorIndex(const QString& name, int paletteSize) const {
        const auto index =
            paletteSize > 0
                ? driscord::directory::avatar_color_index(name.toStdString(), static_cast<std::size_t>(paletteSize))
                : std::nullopt;
        return index ? static_cast<int>(*index) : -1;
    }
    Q_INVOKABLE void prefetch(const QString&) {
        ++prefetchCalls_;
        emit prefetchCallsChanged();
    }
    Q_INVOKABLE void setColor(const QString& url, const QColor& color) {
        colors_.insert(url, color);
        emit colorReady(url, color);
    }

    void reset() {
        colors_.clear();
        prefetchCalls_ = 0;
        emit prefetchCallsChanged();
    }

signals:
    void colorReady(const QString& url, const QColor& color);
    void prefetchCallsChanged();

private:
    QHash<QString, QColor> colors_;
    int prefetchCalls_ = 0;
};
