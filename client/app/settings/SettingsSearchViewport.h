#pragma once

#include <QObject>
#include <QQuickItem>
#include <QtQml/qqmlregistration.h>

class SettingsSearchViewport : public QObject {
    Q_OBJECT
    QML_ELEMENT

public:
    explicit SettingsSearchViewport(QObject* parent = nullptr);
    Q_INVOKABLE bool
    reveal(QQuickItem* target, QQuickItem* viewport, QQuickItem* focusItem, QQuickItem* caption = nullptr);
};
