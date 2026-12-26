#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class ActivityRuntimeWorker;
class QThread;

class ActivityRuntimeBroker final : public QObject {
    Q_OBJECT
public:
    explicit ActivityRuntimeBroker(QObject* parent = nullptr);
    ~ActivityRuntimeBroker() override;

    void configure(const QString& directory, bool allowUnsigned);
    void request(const QString& id, const QJsonObject& call, const QJsonObject& context);
    void stop();

signals:
    void stopped();
    void reply(const QString& id, const QJsonObject& result, const QString& errorCode);
    void runtimeEvent(const QString& contextId, const QString& name, const QJsonObject& params);

private:
    QThread* m_thread;
    ActivityRuntimeWorker* m_worker;
    std::shared_ptr<std::atomic_bool> m_stopping;
};
