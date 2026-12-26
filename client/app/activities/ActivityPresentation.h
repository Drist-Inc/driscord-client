#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QWindow>

#include <functional>
#include <optional>

class ActivityPresentation final {
public:
    enum class AudioControl
    {
        Native,
        PendingMute,
        Activity,
    };

    enum class AudioAction
    {
        SetMuted,
        SetVolume,
        LegacyVolume,
    };

    struct AudioCommand {
        AudioAction action;
        std::optional<double> value;
        bool muted;
    };

    struct AudioSource {
        struct Volume {
            double value;
            double maximum;
            bool muted;
        };

        QString token;
        QString media;
        bool registered = false;
        bool acknowledgement = false;
        std::optional<Volume> volume;
    };

    struct VideoUpdate {
        bool valid = false;
        bool changed = false;
    };

    struct AudioUpdate {
        bool valid = false;
        bool changed = false;
        QString requestId;
    };

    struct PresentationUpdate {
        bool valid = false;
        bool presentationChanged = false;
        bool videoChanged = false;
        bool audioChanged = false;
        QString volumeRequestId;
    };

    struct ResetResult {
        bool presentationChanged = false;
        bool videoChanged = false;
        bool audioChanged = false;
    };

    struct SyncVolumeResult {
        bool audioChanged = false;
        bool persistMuted = false;
        bool persistedMuted = false;
    };

    explicit ActivityPresentation(std::function<bool(AudioCommand)> sendAudio);

    QVariantMap presentation() const;
    QString presentationLayout() const;
    QVariantMap localAudio() const;
    QVariantMap localVideo() const;
    QStringList videoSourceIdentity() const;
    double presentationPosition() const;
    AudioSource audioSource() const;
    AudioControl audioControl() const;
    bool hasLocalAudio() const;
    bool localAudioReady() const;
    bool audioMuted(bool savedMuted) const;

    void setPresentationWindow(QWindow* window);
    void clearPresentationWindow();
    bool hasVisiblePresentationWindow() const;

    QString setVideoPresentation(const QString& mode, int width, int height, int fps);
    void clearMediaDemand();
    bool videoDemand(bool interactiveView, bool videoSurfaceRequested, bool previewRequested) const;
    QJsonObject mediaDemandPayload(bool interactiveView, bool videoSurfaceRequested, bool previewRequested) const;
    std::optional<QJsonObject>
    takeMediaDemandMessage(bool interactiveView, bool videoSurfaceRequested, bool previewRequested);

    VideoUpdate updateLocalVideo(const QJsonObject& state);
    AudioUpdate updateLocalAudio(const QJsonObject& state);
    PresentationUpdate updatePresentation(const QJsonObject& descriptor);
    ResetResult clearPresentation(bool resetLayout = true);
    void clearLocalVideo();
    void resetLocalVolume();

    void deferMute(bool muted, bool registered);
    std::optional<QJsonObject> prepareAudioCommand(AudioCommand command, bool& controlChanged);
    SyncVolumeResult synchronizeLocalVolume(const QString& requestId, bool& savedMuted, bool hasCall);

    bool matchesPresentation(const QString& token, const QString& mediaId) const;
    std::optional<QJsonObject>
    buildActionCommand(const QString& token, const QString& mediaId, const QString& actionId) const;
    std::optional<QJsonObject> buildSeekCommand(const QString& token, const QString& mediaId, double position) const;

private:
    class LocalVolume final {
    public:
        explicit LocalVolume(std::function<bool(AudioCommand)> send);

        AudioControl control() const;
        void reset();
        void deferMute(bool muted, bool registered);
        std::optional<QJsonObject> prepare(const AudioSource& source, AudioCommand command);
        void synchronize(const AudioSource& source, const QString& requestId, bool savedMuted);

    private:
        struct Request {
            QString id;
            QString token;
            QString media;
            AudioCommand command;
        };

        const std::function<bool(AudioCommand)> m_send;
        AudioControl m_control = AudioControl::Native;
        std::optional<Request> m_pending;
        double m_audible = 100;
    };

    void attachMatchingSurface(const QJsonObject& source, QVariantMap& target) const;

    QVariantMap m_presentation;
    QString m_presentationLayout = QStringLiteral("video");
    QVariantMap m_localAudio;
    QVariantMap m_localVideo;
    QElapsedTimer m_presentationClock;
    QPointer<QWindow> m_presentationWindow;
    QJsonObject m_sentVideoDemand;
    QJsonObject m_videoPresentation;
    LocalVolume m_localVolume;
};
