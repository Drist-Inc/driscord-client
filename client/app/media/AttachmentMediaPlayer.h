#pragma once

#include "api/messages/messages.hpp"
#include <QMediaPlayer>
#include <QMetaObject>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <memory>

class ApiClient;
class AttachmentStream;
class QVideoSink;

class AttachmentMediaPlayer : public QMediaPlayer {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(qint64 presentationPosition READ presentationPosition NOTIFY presentationPositionChanged)
public:
    explicit AttachmentMediaPlayer(QObject* parent = nullptr);
    ~AttachmentMediaPlayer() override;

    void stream(ApiClient* api,
                const driscord::messages::Messages::AttachmentSource& source,
                bool poster = false,
                QString posterSavePath = {});
    QObject* beginPosterLookup();
    Q_INVOKABLE bool openBrowserVideo(const QUrl& file);
    Q_INVOKABLE void clearSource();
    Q_INVOKABLE void playFromControl();
    Q_INVOKABLE void seekTo(qint64 position);
    qint64 presentationPosition() const;

signals:
    void posterReady(const QUrl& source, bool cached);
    void presentationPositionChanged();

private:
    void observeVideoSink();
    void resetPresentationPosition();
    void preparePoster(QString posterSavePath);
    void stopSourceInternal();
    void finishPoster(const QUrl& source);

    std::unique_ptr<AttachmentStream> m_stream;
    std::unique_ptr<QObject> m_posterLookup;
    QVideoSink* m_posterSink = nullptr;
    QMetaObject::Connection m_presentationConnection;
    qint64 m_presentedPosition = 0;
    std::uint64_t m_presentationGeneration = 0;
    std::uint64_t m_posterGeneration = 0;
#ifdef Q_OS_WASM
    QUrl m_browserVideoSource;
#endif
};
