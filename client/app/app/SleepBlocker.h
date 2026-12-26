#pragma once
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include <functional>

class SleepBlocker : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(SleepBlocker)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(KeepAwake keepAwake READ keepAwake WRITE setKeepAwake NOTIFY keepAwakeChanged)
    Q_PROPERTY(bool available READ available CONSTANT)
public:
    enum class KeepAwake
    {
        Off,
        System,
        SystemAndDisplays,
    };
    Q_ENUM(KeepAwake)

    explicit SleepBlocker(QObject* parent = nullptr);
    ~SleepBlocker() override;

    KeepAwake keepAwake() const;
    bool available() const;
    void setKeepAwake(KeepAwake keepAwake);
    void setInCall(bool inCall);

signals:
    void keepAwakeChanged();

private:
    enum class State
    {
        Off,
        Requesting,
        Held,
    };

    void update();
    void hold();
    void held(std::function<void()> release);
    void failed(const QString& why);
    void release();

    KeepAwake m_keepAwake;
    bool m_inCall = false;
    State m_state = State::Off;
    KeepAwake m_requested = KeepAwake::Off;
    std::function<void()> m_release;
};
