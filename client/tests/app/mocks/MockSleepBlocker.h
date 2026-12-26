#pragma once

#include <QObject>

class MockSleepBlocker final : public QObject {
    Q_OBJECT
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

    KeepAwake keepAwake() const { return m_keepAwake; }
    bool available() const { return true; }
    void setKeepAwake(KeepAwake keepAwake) {
        m_keepAwake = keepAwake;
        emit keepAwakeChanged();
    }
    void reset() { setKeepAwake(KeepAwake::SystemAndDisplays); }

signals:
    void keepAwakeChanged();

private:
    KeepAwake m_keepAwake = KeepAwake::SystemAndDisplays;
};
