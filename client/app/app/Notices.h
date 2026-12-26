#pragma once
#include "api/retry.hpp"
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>

class Notices : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Notices)
    QML_UNCREATABLE("Owned by Application")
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

    explicit Notices(QObject* parent = nullptr);

    QString text() const;
    Kind kind() const;
    static QString errorText(const driscord::api::Failure& failure, const QString& action = {});
    void show(const driscord::api::Failure& failure, const QString& action);
    void show(const QString& text);
    void inform(const QString& text);
    Q_INVOKABLE void dismiss();

signals:
    void textChanged();

private:
    void set(const QString& text, Kind kind);

    QString m_text;
    Kind m_kind = Kind::Error;
};
