#pragma once

#include "activities/ActivityBridge.h"
#include "activities/ActivityPageRequests.h"
#include "activities/ActivityPresentation.h"
#include "activities/authorization/ActivityAuthorization.h"
#include "api/activities/protocol.hpp"
#include "api/activities/service.hpp"
#include "media/types.hpp"

#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

#include <cstdint>
#include <functional>
#include <memory>

class ApiClient;
class AuthManager;
class Call;
class UserDirectory;

driscord::activities::ActivityService::Ports makeActivityServicePorts(QObject* owner,
                                                                      AuthManager* auth,
                                                                      std::function<bool()> ended,
                                                                      std::function<bool()> voiceReady,
                                                                      Qt::TimerType timerType = Qt::CoarseTimer);

class ActivitySession final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("An activity instance belongs to the signed-in session")
    Q_PROPERTY(bool supported READ supported CONSTANT)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(bool joined READ joined NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool audioAvailable READ audioAvailable NOTIFY audioChanged)
    Q_PROPERTY(bool autoListen READ autoListen WRITE setAutoListen NOTIFY audioChanged)
    Q_PROPERTY(bool audioListening READ audioListening NOTIFY audioChanged)
    Q_PROPERTY(bool audioEnabled READ audioEnabled NOTIFY audioChanged)
    Q_PROPERTY(bool audioMuted READ audioMuted WRITE setAudioMuted NOTIFY audioChanged)
    Q_PROPERTY(bool audioSuppressed READ audioSuppressed WRITE setAudioSuppressed NOTIFY audioChanged)
    Q_PROPERTY(int audioServerId READ audioServerId NOTIFY audioChanged)
    Q_PROPERTY(int audioChannelId READ audioChannelId NOTIFY audioChanged)
    Q_PROPERTY(QVariantMap media READ media NOTIFY audioChanged)
    Q_PROPERTY(QVariantMap presentation READ presentation NOTIFY presentationChanged)
    Q_PROPERTY(QString presentationLayout READ presentationLayout NOTIFY presentationChanged)
    Q_PROPERTY(QVariantMap localAudio READ localAudio NOTIFY audioChanged)
    Q_PROPERTY(QVariantMap localVideo READ localVideo NOTIFY videoChanged)
    Q_PROPERTY(View view READ view NOTIFY viewChanged)
    Q_PROPERTY(bool pictureInPicture READ pictureInPicture NOTIFY viewChanged)
    Q_PROPERTY(QVariantList apps READ apps NOTIFY changed)
    Q_PROPERTY(QString appName READ appName NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(int participantCount READ participantCount NOTIFY changed)
    Q_PROPERTY(QUrl browserUrl READ browserUrl NOTIFY changed)
    Q_PROPERTY(ActivityBridge* bridge READ bridge NOTIFY bridgeChanged)
    Q_PROPERTY(ActivityAuthorization* authorization READ authorization CONSTANT)
    Q_PROPERTY(QString appId READ appId CONSTANT)
    Q_PROPERTY(bool previewRequested READ previewRequested NOTIFY previewRequestedChanged)
    Q_PROPERTY(int previewInterval READ previewInterval CONSTANT)
    Q_PROPERTY(QString previewScript READ previewScript CONSTANT)
    Q_PROPERTY(QString previewNavigation READ previewNavigation NOTIFY navigationChanged)
    Q_PROPERTY(qint64 previewRevision READ previewRevision NOTIFY changed)
    Q_PROPERTY(QString activityId READ activityId NOTIFY changed)
    Q_PROPERTY(QQuickItem* videoItem READ videoItem NOTIFY videoItemChanged)
    Q_PROPERTY(QRectF videoRect READ videoRect NOTIFY videoItemChanged)
    Q_PROPERTY(bool videoSurfaceRequested READ videoSurfaceRequested WRITE setVideoSurfaceRequested NOTIFY
                   videoSurfaceRequestedChanged)
public:
    enum class View
    {
        Call,
        Picker,
        Activity,
        PictureInPicture,
    };
    Q_ENUM(View)

    ActivitySession(AuthManager* auth,
                    ApiClient* api,
                    UserDirectory* users,
                    const QString& apiOrigin,
                    const QString& appId,
                    QObject* parent = nullptr,
                    driscord::gateway::Socket* socket = nullptr);
    ~ActivitySession() override;

    bool supported() const;
    bool available() const;
    bool pending() const;
    bool joined() const;
    QStringList browserLanguages() const;
    bool connected() const;
    bool audioAvailable() const;
    bool autoListen() const;
    void setAutoListen(bool enabled);
    bool audioListening() const;
    bool audioEnabled() const;
    bool audioMuted() const;
    bool audioSuppressed() const;
    int audioServerId() const;
    int audioChannelId() const;
    QVariantMap media() const;
    QVariantMap presentation() const;
    QString presentationLayout() const;
    QVariantMap localAudio() const;
    QVariantMap localVideo() const;
    QStringList videoSourceIdentity() const;
    Q_INVOKABLE bool setLocalAudioMuted(const QString& token, bool muted);
    Q_INVOKABLE bool setLocalAudioVolume(const QString& token, double value);
    Q_INVOKABLE double presentationPosition() const;
    Q_INVOKABLE void setPresentationWindow(ActivityBridge* bridge, QWindow* window);
    Q_INVOKABLE QString
    setVideoPresentation(ActivityBridge* bridge, const QString& mode, int width, int height, int fps);
    Q_INVOKABLE bool invokePresentationAction(const QString& token, const QString& mediaId, const QString& actionId);
    Q_INVOKABLE bool seekPresentation(const QString& token, const QString& mediaId, double position);
    Q_INVOKABLE bool setPresentationVolume(const QString& token, const QString& mediaId, double value, bool muted);
    Q_INVOKABLE void setAudioMuted(bool muted);
    void setAudioSuppressed(bool suppressed);
    View view() const;
    bool pictureInPicture() const;
    Q_INVOKABLE void setPictureInPicture(bool enabled);
    QVariantList apps() const;
    QString appName() const;
    QString error() const;
    int participantCount() const;
    QUrl browserUrl() const;
    ActivityBridge* bridge() const;
    ActivityAuthorization* authorization() const;
    QString appId() const;
    bool previewRequested() const;
    int previewInterval() const;
    QString previewScript() const;
    QString previewNavigation() const;
    qint64 previewRevision() const;
    QString activityId() const;
    QQuickItem* videoItem() const;
    QRectF videoRect() const;
    bool videoSurfaceRequested() const;
    Q_INVOKABLE void setVideoSurfaceRequested(bool requested);

    Q_INVOKABLE void open();
    Q_INVOKABLE void showPicker();
    Q_INVOKABLE void choose(const QString& appId);
    Q_INVOKABLE void joinForVideoSurface(const QString& appId);
    Q_INVOKABLE void setVideoItem(ActivityBridge* bridge, QQuickItem* item);
    Q_INVOKABLE void
    submitVideoRect(ActivityBridge* bridge, const QString& navigation, qint64 revision, const QRectF& rect);
    Q_INVOKABLE void minimize();
    Q_INVOKABLE void leave();
    bool allowsNavigation(const QUrl& url, bool mainFrame) const;
    Q_INVOKABLE bool acceptNavigation(const QUrl& url, bool mainFrame);
    Q_INVOKABLE bool allowFullscreen(const QUrl& origin, ActivityBridge* bridge) const;
    Q_INVOKABLE bool allowExternalOpen(const QUrl& url, ActivityBridge* bridge) const;
    Q_INVOKABLE bool canUseBrowserCapabilities(ActivityBridge* bridge) const;
    Q_INVOKABLE void browserConsoleMessage(int level, const QString& message, int line, const QString& source);
    Q_INVOKABLE void browserFailed();
    Q_INVOKABLE void cancelAuthorization(ActivityAuthorization::CancelReason reason);
    Q_INVOKABLE void
    submitPreview(ActivityBridge* bridge, const QString& navigation, qint64 revision, const QString& image);
    void submitVideoFrame(ActivityBridge* bridge,
                          const QString& navigation,
                          qint64 revision,
                          const driscord::media::BgraVideoFrameView& frame);
    void forgetVideoFrames(ActivityBridge* bridge, const QString& navigation);

    void setCall(Call* call);
    void end();
    bool ended() const;
    void replaceAvailability(const std::vector<handlers::ActivityUpdateFrame>& entries);
    void updateAvailability(const handlers::ActivityUpdateFrame& entry);
    bool bridgeCurrent(std::uint64_t generation) const;
    void appRequest(std::uint64_t generation, const driscord::activities::AppRequest& request);
    void configureRuntime(const QString& directory, bool allowUnsigned);
    void start(const std::vector<handlers::ActivityApp>& apps, bool present);

signals:
    void runtimeStopped();
    void audioChanged();
    void audioEnableBlocked();
    void changed();
    void viewChanged();
    void navigationChanged();
    void bridgeChanged();
    void availabilityChanged();
    void errorChanged();
    void previewRequestedChanged();
    void videoItemChanged();
    void videoSurfaceRequestedChanged();
    void presentationChanged();
    void pictureInPictureRequested();
    void videoChanged();
    void failed(const QString& message);

private:
    driscord::activities::ActivityService::Ports ports();
    void onChanged();
    void onSnapshot(const handlers::ActivitySnapshotFrame& snapshot);
    void onAck(const handlers::ActivityAckFrame& ack);
    void onError(const handlers::ActivityErrorFrame& error);
    void setView(View view);
    void prepareInteractiveView();
    void clearError();
    bool canInvokePresentation(const QString& token, const QString& mediaId) const;
    bool sendAudioCommand(ActivityPresentation::AudioCommand command);
    void synchronizeLocalVolume(const QString& requestId);
    void publishMessage(const QJsonObject& message);
    void publishContext(const std::string& requestId);
    bool interactiveView() const;
    void publishMediaDemand();
    void publishSnapshot(const handlers::ActivitySnapshotFrame& snapshot, const std::string& requestId = {});
    void publishParticipants(const handlers::ActivitySnapshotFrame& snapshot);
    void publishError(const QString& code, const QString& message, const std::string& requestId = {});
    void dropBridge();
    void updatePreviewSource();
    void chooseActivity(const QString& appId, bool present);
    void followMedia();
    bool canRetryListenerJoin() const;
    bool listenerRequested() const;
    bool currentActivityWasLeft() const;
    const handlers::ActivitySummary* mediaSummary() const;

    AuthManager* m_auth;
    ApiClient* m_api;
    UserDirectory* m_users;
    const QUrl m_apiOrigin;
    driscord::gateway::Socket* m_socket;
    std::unique_ptr<driscord::activities::ActivityService> m_service;
    std::unique_ptr<ActivityPageRequests> m_pageRequests;
    ActivityPresentation m_presentation;
    QPointer<Call> m_call;
    const QString m_appId;
    QMetaObject::Connection m_callState;
    QMetaObject::Connection m_previewDemand;
    ActivityBridge* m_bridge = nullptr;
    std::uint64_t m_bridgeGeneration = 0;
    std::uint64_t m_navigationSerial = 0;
    QString m_navigation;
    View m_view = View::Call;
    QString m_error;
    unsigned m_browserDiagnostics = 0;
    bool m_stopping = false;
    bool m_previewRequested = false;
    QString m_previewSource;
    QPointer<QQuickItem> m_videoItem;
    QMetaObject::Connection m_videoItemDestroyed;
    QRectF m_videoRect;
    bool m_videoSurfaceRequested = false;
    bool m_presentLaunch = true;
    bool m_autoListen = false;
    bool m_audioMuted = false;
    bool m_audioSuppressed = false;
    QString m_listenerJoinAttempt;
    QString m_leftActivity;
    QString m_mediaSource;
    QTimer m_listenerRetry{this};
    unsigned m_listenerJoinRetries = 0;
};
