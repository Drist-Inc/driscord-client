#pragma once

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <array>

class AudioEngine;
class Call;
class LocalMedia;
class Session;

class AndroidCallService final : public QObject {
    Q_OBJECT
public:
    AndroidCallService(AudioEngine* audio, LocalMedia* media, QObject* parent = nullptr);
    ~AndroidCallService() override;

    void setSession(Session* session);
    bool backgroundCall();
    void stop();

signals:
    void showRequested();

private:
    enum Action
    {
        ToggleMute = 1,
        ToggleDeafen,
        Disconnect,
        OpenCall
    };
    void followCall();
    void sync();
    void dispatch(int action, qint64 token);

#ifdef Q_OS_ANDROID
    AudioEngine* m_audio;
    LocalMedia* m_media;
    QPointer<Session> m_session;
    QPointer<Call> m_call;
    QMetaObject::Connection m_sessionChanged;
    QMetaObject::Connection m_sessionDestroyed;
    std::array<QMetaObject::Connection, 4> m_callConnections;
    qint64 m_token = 0;
#endif
    bool m_stopped = false;
};
