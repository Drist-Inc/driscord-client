#pragma once

#include "api/soundboard/service.hpp"
#include <QByteArray>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <cstdint>

class ApiClient;
class Call;
class CallBackend;
class Directory;
class QAudioDecoder;

class Soundboard final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by Session")
    Q_PROPERTY(QVariantList sounds READ sounds NOTIFY soundsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool canPlay READ canPlay NOTIFY changed)
    Q_PROPERTY(bool canManage READ canManage NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY volumeChanged)
public:
    Soundboard(ApiClient* api,
               CallBackend* calls,
               Directory* directory,
               handlers::UserId self,
               QObject* parent = nullptr);
    ~Soundboard() override;
    void setCall(Call* call);
    void receive(const handlers::SoundboardPlayedFrame& frame);
    void end();
    QVariantList sounds() const;
    bool busy() const;
    bool canPlay() const;
    bool canManage() const;
    QString error() const;
    double volume() const;
    void setVolume(double volume);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void play(int id);
    Q_INVOKABLE void preview(int id);
    Q_INVOKABLE void remove(int id);
    Q_INVOKABLE void upload(const QUrl& file, const QString& name);
    Q_INVOKABLE void uploadFromBrowser(const QString& name);
    Q_INVOKABLE void stop();
    Q_INVOKABLE bool userMuted(int userId) const;
    Q_INVOKABLE void setUserMuted(int userId, bool muted);

signals:
    void playbackStarted(int userId, int durationMs);
    void changed();
    void soundsChanged();
    void busyChanged();
    void errorChanged();
    void volumeChanged();
    void userMutesChanged();

private:
    void followCall();
    void playPCM(const std::string& encoded, handlers::UserId sender);
    void clearError();
    void fail(const QString& error);
    void flushVolumeSave();
    void stopPlayback();
    void releaseDecoder();
    void stopDecoder();
    QPointer<CallBackend> m_calls;
    Directory* m_directory;
    const handlers::UserId m_self;
    QPointer<Call> m_call;
    QMetaObject::Connection m_callState;
    QMetaObject::Connection m_permissions;
    QMetaObject::Connection m_peerSound;
    QString m_sender;
    QPointer<QAudioDecoder> m_decoder;
#ifdef Q_OS_WASM
    unsigned m_browserUpload = 0;
#endif
    QTimer m_decodeTimeout{this};
    QTimer m_volumeSaveTimer{this};
    QByteArray m_pcm;
    QString m_error;
    double m_volume = 1;
    bool m_volumeDirty = false;
    bool m_encodingUpload = false;
    std::uint64_t m_playSerial = 0;
    std::uint64_t m_uploadSerial = 0;
    bool m_ended = false;
    driscord::soundboard::Service m_service;
};
