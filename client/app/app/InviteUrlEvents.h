#pragma once

#include <QObject>
#include <QString>

class QCoreApplication;

class InviteUrlEvents final : public QObject {
    Q_OBJECT
public:
    explicit InviteUrlEvents(QCoreApplication& application);

signals:
    void inviteReceived(const QString& url);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
};
