#pragma once

#include <QObject>
#include <QString>

class MockNotices final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("RegisterEnumClassesUnscoped", "false")
    Q_PROPERTY(QString text READ text NOTIFY textChanged)
    Q_PROPERTY(Kind kind READ kind NOTIFY textChanged)

public:
    enum class Kind
    {
        Error,
        Info,
    };
    Q_ENUM(Kind)

    QString text() const { return text_; }
    Kind kind() const { return kind_; }

    Q_INVOKABLE void show(const QString& text) { set(text, Kind::Error); }
    Q_INVOKABLE void inform(const QString& text) { set(text, Kind::Info); }
    Q_INVOKABLE void dismiss() { show({}); }

    void reset() { dismiss(); }

signals:
    void textChanged();

private:
    void set(const QString& text, Kind kind) {
        if (text_ == text && kind_ == kind)
            return;
        text_ = text;
        kind_ = kind;
        emit textChanged();
    }

    QString text_;
    Kind kind_ = Kind::Error;
};
