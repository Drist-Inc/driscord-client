#pragma once

#include "activities/authorization/ActivityAuthorization.h"
#include "data/RecordModel.h"

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

#include <memory>

class MockActivityBridge final : public QObject {
    Q_OBJECT
public:
    explicit MockActivityBridge(QObject* parent = nullptr);
    Q_INVOKABLE void relay(const QString& navigation, const QString& origin, const QString& value);
    void reset();
    int calls() const;
    QString lastOrigin() const;
    QString lastMessage() const;

signals:
    void message(const QString& value);

private:
    int m_calls = 0;
    QString m_lastOrigin;
    QString m_lastMessage;
};

class MockActivities;

class MockActivitySession final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool joined READ joined NOTIFY changed)
    Q_PROPERTY(bool audioAvailable READ audioAvailable NOTIFY audioChanged)
    Q_PROPERTY(bool audioEnabled READ audioEnabled NOTIFY audioChanged)
    Q_PROPERTY(bool audioMuted READ audioMuted NOTIFY audioChanged)
    Q_PROPERTY(bool audioSuppressed READ audioSuppressed NOTIFY audioChanged)
    Q_PROPERTY(int audioServerId READ audioServerId NOTIFY audioChanged)
    Q_PROPERTY(int audioChannelId READ audioChannelId NOTIFY audioChanged)
    Q_PROPERTY(View view READ view NOTIFY viewChanged)
    Q_PROPERTY(bool pictureInPicture READ pictureInPicture NOTIFY viewChanged)
    Q_PROPERTY(QVariantMap presentation READ presentation WRITE setPresentation NOTIFY presentationChanged)
    Q_PROPERTY(QString presentationLayout READ presentationLayout NOTIFY presentationChanged)
    Q_PROPERTY(QVariantMap localAudio MEMBER m_localAudio NOTIFY audioChanged)
    Q_PROPERTY(QVariantMap localVideo READ localVideo WRITE setLocalVideo NOTIFY videoChanged)
    Q_PROPERTY(QVariantMap lastPresentationCommand MEMBER m_lastPresentationCommand NOTIFY presentationCommand)
    Q_PROPERTY(QString appName READ appName NOTIFY changed)
    Q_PROPERTY(QString appId READ appId NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(int participantCount READ participantCount NOTIFY changed)
    Q_PROPERTY(QUrl browserUrl READ browserUrl NOTIFY changed)
    Q_PROPERTY(MockActivityBridge* bridge READ bridge NOTIFY bridgeChanged)
    Q_PROPERTY(ActivityAuthorization* authorization READ authorization CONSTANT)
    Q_PROPERTY(QString activityId READ activityId NOTIFY changed)
    Q_PROPERTY(QQuickItem* videoItem READ videoItem NOTIFY videoItemChanged)
    Q_PROPERTY(QRectF videoRect READ videoRect NOTIFY videoItemChanged)
    Q_PROPERTY(bool videoSurfaceRequested READ videoSurfaceRequested WRITE setVideoSurfaceRequested NOTIFY changed)
    Q_PROPERTY(bool previewRequested MEMBER m_previewRequested NOTIFY previewRequestedChanged)
    Q_PROPERTY(QVariantMap lastVideoPresentation MEMBER m_lastVideoPresentation NOTIFY changed)
public:
    enum class View
    {
        Call,
        Picker,
        Activity,
        PictureInPicture
    };
    Q_ENUM(View)

    explicit MockActivitySession(MockActivities* owner);
    bool connected() const;
    bool joined() const;
    bool audioAvailable() const;
    bool audioEnabled() const;
    bool audioMuted() const;
    bool audioSuppressed() const;
    int audioServerId() const;
    int audioChannelId() const;
    View view() const;
    bool pictureInPicture() const;
    QString presentationLayout() const;
    QVariantMap presentation() const;
    void setPresentation(const QVariantMap& value);
    Q_INVOKABLE void setPictureInPicture(bool enabled);
    Q_INVOKABLE double presentationPosition() const;
    Q_INVOKABLE void setPresentationWindow(MockActivityBridge* bridge, QWindow* window);
    Q_INVOKABLE QString
    setVideoPresentation(MockActivityBridge* bridge, const QString& mode, int width, int height, int fps);
    Q_INVOKABLE bool invokePresentationAction(const QString& token, const QString& mediaId, const QString& actionId);
    Q_INVOKABLE bool seekPresentation(const QString& token, const QString& mediaId, double position);
    Q_INVOKABLE bool setPresentationVolume(const QString& token, const QString& mediaId, double value, bool muted);
    Q_INVOKABLE bool setLocalAudioMuted(const QString& token, bool muted);
    Q_INVOKABLE bool setLocalAudioVolume(const QString& token, double value);
    QVariantMap localVideo() const;
    void setLocalVideo(const QVariantMap& value);
    QString appName() const;
    QString appId() const;
    QString error() const;
    int participantCount() const;
    QUrl browserUrl() const;
    MockActivityBridge* bridge() const;
    ActivityAuthorization* authorization() const;
    QString activityId() const;
    QQuickItem* videoItem() const;
    QRectF videoRect() const;
    bool videoSurfaceRequested() const;
    void setVideoSurfaceRequested(bool requested);
    Q_INVOKABLE void open();
    Q_INVOKABLE void minimize();
    Q_INVOKABLE void leave();
    void reset();
    Q_INVOKABLE void setAudioMuted(bool muted);
    Q_INVOKABLE void cancelAuthorization(ActivityAuthorization::CancelReason reason);
    Q_INVOKABLE void setVideoItem(MockActivityBridge* bridge, QQuickItem* item);
    Q_INVOKABLE bool allowExternalOpen(const QUrl& url, MockActivityBridge* bridge) const;
    Q_INVOKABLE void browserConsoleMessage(int level, const QString& message, int line, const QString& source);
    Q_INVOKABLE void browserFailed();
    void setView(View view);

signals:
    void changed();
    void presentationChanged();
    void pictureInPictureRequested();
    void videoChanged();
    void videoSurfaceRequestedChanged();
    void previewRequestedChanged();
    void presentationCommand();
    void audioEnableBlocked();
    void viewChanged();
    void bridgeChanged();
    void audioChanged();
    void videoItemChanged();

private:
    MockActivities* m_owner;
    QVariantMap m_presentation;
    QString m_presentationLayout = QStringLiteral("video");
    QVariantMap m_localAudio;
    QVariantMap m_localVideo;
    QVariantMap m_lastPresentationCommand;
    QVariantMap m_lastVideoPresentation;
    View m_view = View::Call;
    bool m_left = false;
    bool m_videoSurfaceRequested = false;
    bool m_previewRequested = false;
};

class MockActivities final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool supported READ supported WRITE setSupported NOTIFY changed)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(bool joined READ joined NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool audioAvailable READ audioAvailable NOTIFY audioChanged)
    Q_PROPERTY(bool audioEnabled READ audioEnabled NOTIFY audioChanged)
    Q_PROPERTY(bool audioListening READ audioListening NOTIFY audioChanged)
    Q_PROPERTY(bool autoListen READ autoListen WRITE setAutoListen NOTIFY audioChanged)
    Q_PROPERTY(bool audioMuted READ audioMuted WRITE setAudioMuted NOTIFY audioChanged)
    Q_PROPERTY(bool audioSuppressed READ audioSuppressed WRITE setAudioSuppressed NOTIFY audioChanged)
    Q_PROPERTY(int audioServerId READ audioServerId NOTIFY audioChanged)
    Q_PROPERTY(int audioChannelId READ audioChannelId NOTIFY audioChanged)
    Q_PROPERTY(QVariantMap media READ media NOTIFY audioChanged)
    Q_PROPERTY(View view READ view NOTIFY viewChanged)
    Q_PROPERTY(QVariantList apps READ apps WRITE setApps NOTIFY changed)
    Q_PROPERTY(QVariantMap channelActivities MEMBER channelActivities_ NOTIFY availabilityChanged)
    Q_PROPERTY(QVariantList sessions READ sessions NOTIFY changed)
    Q_PROPERTY(RecordModel* sessionsModel READ sessionsModel CONSTANT)
    Q_PROPERTY(MockActivitySession* currentSession READ currentSession NOTIFY changed)
    Q_PROPERTY(QString appName READ appName NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(int participantCount READ participantCount NOTIFY changed)
    Q_PROPERTY(QUrl browserUrl READ browserUrl NOTIFY changed)
    Q_PROPERTY(MockActivityBridge* bridge READ bridge NOTIFY bridgeChanged)
    Q_PROPERTY(ActivityAuthorization* authorization READ authorization CONSTANT)
    Q_PROPERTY(bool previewRequested MEMBER previewRequested_ NOTIFY previewRequestedChanged)
    Q_PROPERTY(int previewInterval READ previewInterval CONSTANT)
    Q_PROPERTY(QString previewScript READ previewScript CONSTANT)
    Q_PROPERTY(QString previewNavigation READ previewNavigation NOTIFY navigationChanged)
    Q_PROPERTY(qint64 previewRevision READ previewRevision NOTIFY changed)
    Q_PROPERTY(int previewFrames MEMBER previewFrames_ NOTIFY previewFrameCaptured)
    Q_PROPERTY(QString previewImage MEMBER previewImage_ NOTIFY previewFrameCaptured)
    Q_PROPERTY(QString activityId MEMBER activityId_ NOTIFY changed)
    Q_PROPERTY(QString appId READ currentAppId NOTIFY changed)
    Q_PROPERTY(QQuickItem* videoItem READ videoItem NOTIFY videoItemChanged)
    Q_PROPERTY(QRectF videoRect MEMBER videoRect_ NOTIFY videoItemChanged)
    Q_PROPERTY(bool videoSurfaceRequested MEMBER videoSurfaceRequested_ NOTIFY videoSurfaceRequestedChanged)
    Q_PROPERTY(int openCalls READ openCalls NOTIFY changed)
    Q_PROPERTY(int leaveCalls READ leaveCalls NOTIFY changed)
    Q_PROPERTY(int fullscreenRequests READ fullscreenRequests NOTIFY fullscreenRequested)
    Q_PROPERTY(QString lastFullscreenOrigin READ lastFullscreenOrigin NOTIFY fullscreenRequested)
public:
    QVariantMap channelActivities_;
    bool previewRequested_ = false;
    int previewFrames_ = 0;
    QString previewImage_;
    QString activityId_;
    QRectF videoRect_;
    bool videoSurfaceRequested_ = false;
    QQuickItem* videoItem() const;
    Q_INVOKABLE void setVideoSurfaceRequested(bool requested);
    Q_INVOKABLE void setVideoItem(MockActivityBridge* bridge, QQuickItem* item);
    Q_INVOKABLE void submitVideoRect(MockActivityBridge* bridge, const QString&, qint64, const QRectF& rect);
    Q_INVOKABLE void joinForVideoSurface(const QString& appId);
    int previewInterval() const;
    QString previewScript() const;
    QString previewNavigation() const;
    qint64 previewRevision() const;
    Q_INVOKABLE void submitPreview(MockActivityBridge* bridge, const QString&, qint64, const QString& image);
    enum class View
    {
        Call,
        Picker,
        Activity,
    };
    Q_ENUM(View)

    explicit MockActivities(QObject* parent = nullptr);
    bool supported() const { return m_supported; }
    void setSupported(bool supported);
    bool available() const;
    bool pending() const;
    bool joined() const;
    bool connected() const;
    bool audioAvailable() const;
    bool audioEnabled() const;
    bool audioListening() const;
    bool autoListen() const;
    bool audioMuted() const;
    bool audioSuppressed() const;
    int audioServerId() const;
    int audioChannelId() const;
    QVariantMap media() const;
    View view() const;
    QVariantList apps() const;
    QString appName() const;
    QString currentAppId() const;
    QVariantList sessions() const;
    RecordModel* sessionsModel() const { return m_sessionsModel; }
    MockActivitySession* currentSession() const;
    Q_INVOKABLE MockActivitySession* sessionForActivity(const QString& activityId) const;
    QString error() const;
    int participantCount() const;
    QUrl browserUrl() const;
    MockActivityBridge* bridge();
    ActivityAuthorization* authorization();
    int openCalls() const;
    int leaveCalls() const;
    int fullscreenRequests() const;
    QString lastFullscreenOrigin() const;

    Q_INVOKABLE void setAvailable(bool available);
    Q_INVOKABLE void setAudioAvailable(bool available);
    void setAutoListen(bool enabled);
    Q_INVOKABLE void setAudioMuted(bool muted);
    Q_INVOKABLE void setAudioSuppressed(bool suppressed);
    Q_INVOKABLE MockActivitySession* createTestSession();
    void clearCall();
    void setApps(const QVariantList& apps);
    void reset();
    Q_INVOKABLE void replaceBridge();
    Q_INVOKABLE void endRemoteActivity();
    Q_INVOKABLE void open();
    Q_INVOKABLE void showPicker();
    Q_INVOKABLE void choose(const QString& appId);
    Q_INVOKABLE void toggleFavorite(const QString& appId);
    Q_INVOKABLE void present(MockActivitySession* session);
    Q_INVOKABLE void popOut(MockActivitySession* session);
    Q_INVOKABLE void minimize();
    Q_INVOKABLE void leave();
    Q_INVOKABLE void cancelAuthorization(ActivityAuthorization::CancelReason reason);
    Q_INVOKABLE bool acceptNavigation(const QUrl& url, bool mainFrame);
    Q_INVOKABLE bool allowFullscreen(const QUrl& origin, MockActivityBridge* bridge);
    Q_INVOKABLE bool allowExternalOpen(const QUrl& url, MockActivityBridge* bridge) const;
    Q_INVOKABLE bool canUseBrowserCapabilities(MockActivityBridge* bridge) const;
    Q_INVOKABLE void browserConsoleMessage(int level, const QString& message, int line, const QString& source);
    Q_INVOKABLE void browserFailed();

signals:
    void participantPopup(int serverId,
                          int channelId,
                          const QString& activity,
                          int userId,
                          const QVariantList& marks,
                          int durationMs);
    void authorizationCancelled(int reason);
    void availabilityChanged();
    void previewRequestedChanged();
    void previewFrameCaptured();
    void changed();
    void audioChanged();
    void viewChanged();
    void navigationChanged();
    void bridgeChanged();
    void errorChanged();
    void fullscreenRequested();
    void videoItemChanged();
    void videoSurfaceRequestedChanged();

private:
    friend class MockActivitySession;
    void refreshSessionsModel();
    void selectSession(MockActivitySession* session);
    enum class State
    {
        Unavailable,
        Available,
        Joined,
        JoinedDisconnected,
    };

    void setView(View view);
    void joinApp(const QString& appId, bool foreground);
    State m_state = State::Unavailable;
    bool m_supported = true;
    View m_view = View::Call;
    QVariantList m_apps;
    QString m_name;
    QString m_error;
    QUrl m_url;
    int m_openCalls = 0;
    int m_leaveCalls = 0;
    bool m_audioAvailable = false;
    bool m_autoListen = false;
    bool m_explicitAudio = false;
    bool m_audioMuted = false;
    bool m_audioSuppressed = false;
    int m_fullscreenRequests = 0;
    QString m_lastFullscreenOrigin;
    std::unique_ptr<MockActivityBridge> m_bridge;
    QString m_appId;
    std::unique_ptr<MockActivitySession> m_session;
    MockActivitySession* m_currentSession = nullptr;
    QList<MockActivitySession*> m_testSessions;
    RecordModel* m_sessionsModel;
    ActivityAuthorization m_authorization{this};
    QPointer<QQuickItem> m_videoItem;
};
