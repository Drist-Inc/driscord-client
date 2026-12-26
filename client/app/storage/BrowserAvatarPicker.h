#pragma once

#include <QObject>
#include <QString>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <memory>

class QTemporaryFile;

class BrowserAvatarPicker : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)

public:
    using FileLease = std::shared_ptr<QTemporaryFile>;

    explicit BrowserAvatarPicker(QObject* parent = nullptr);
    ~BrowserAvatarPicker() override;

    bool pending() const { return m_request != 0; }
    QString error() const { return m_error; }

    Q_INVOKABLE void open();
    Q_INVOKABLE void clear();
    static FileLease retain(const QUrl& image);

signals:
    void changed();
    void selected(const QUrl& file);

private:
    void discard();

    unsigned m_request = 0;
    QString m_error;
    FileLease m_file;
};
