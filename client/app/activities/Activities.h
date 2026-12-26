#pragma once

#include "activities/ActivitySession.h"
#include "data/RecordModel.h"
#include <QHash>
#include <QPointer>
#include <QStringList>

#include <cstdint>

class Activities final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Activities belong to the signed-in session")
    Q_PROPERTY(bool supported READ supported CONSTANT)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(bool joined READ joined NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool autoListen READ autoListen WRITE setAutoListen NOTIFY audioChanged)
    Q_PROPERTY(bool audioAvailable READ audioAvailable NOTIFY audioChanged)
    Q_PROPERTY(bool audioListening READ audioListening NOTIFY audioChanged)
    Q_PROPERTY(bool audioEnabled READ audioEnabled NOTIFY audioChanged)
    Q_PROPERTY(bool audioMuted READ audioMuted WRITE setAudioMuted NOTIFY audioChanged)
    Q_PROPERTY(bool audioSuppressed READ audioSuppressed WRITE setAudioSuppressed NOTIFY audioChanged)
    Q_PROPERTY(int audioServerId READ audioServerId NOTIFY audioChanged)
    Q_PROPERTY(int audioChannelId READ audioChannelId NOTIFY audioChanged)
    Q_PROPERTY(QVariantMap media READ media NOTIFY audioChanged)
    Q_PROPERTY(View view READ view NOTIFY viewChanged)
    Q_PROPERTY(QVariantList apps READ apps NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(QVariantMap channelActivities READ channelActivities NOTIFY availabilityChanged)
    Q_PROPERTY(QVariantList sessions READ sessions NOTIFY sessionsChanged)
    Q_PROPERTY(RecordModel* sessionsModel READ sessionsModel CONSTANT)
    Q_PROPERTY(ActivitySession* currentSession READ currentSession NOTIFY changed)
    Q_PROPERTY(bool videoSurfaceRequested READ videoSurfaceRequested NOTIFY videoSurfaceRequestedChanged)
    Q_PROPERTY(QQuickItem* videoItem READ videoItem NOTIFY videoItemChanged)
    Q_PROPERTY(QRectF videoRect READ videoRect NOTIFY videoItemChanged)
public:
    enum class View
    {
        Call,
        Picker,
        Activity
    };
    Q_ENUM(View)
    Activities(AuthManager* auth,
               ApiClient* api,
               UserDirectory* users,
               const QString& apiOrigin,
               QObject* parent = nullptr,
               driscord::gateway::Socket* socket = nullptr,
               std::function<driscord::gateway::Socket*()> socketFactory = {});
    ~Activities() override;
    bool supported() const;
    bool available() const;
    bool pending() const;
    bool joined() const;
    bool connected() const;
    bool autoListen() const;
    void setAutoListen(bool enabled);
    bool audioAvailable() const;
    bool audioListening() const;
    bool audioEnabled() const;
    bool audioMuted() const;
    Q_INVOKABLE void setAudioMuted(bool muted);
    bool audioSuppressed() const;
    void setAudioSuppressed(bool suppressed);
    int audioServerId() const;
    int audioChannelId() const;
    QVariantMap media() const;
    View view() const;
    QVariantList apps() const;
    QString error() const;
    QVariantMap channelActivities() const;
    QVariantList sessions() const;
    RecordModel* sessionsModel() const;
    ActivitySession* currentSession() const;
    Q_INVOKABLE ActivitySession* sessionForActivity(const QString& activityId) const;
    Q_INVOKABLE void open();
    Q_INVOKABLE void showPicker();
    Q_INVOKABLE void toggleFavorite(const QString& appId);
    Q_INVOKABLE void choose(const QString& appId);
    Q_INVOKABLE void present(ActivitySession* session);
    Q_INVOKABLE void popOut(ActivitySession* session);
    Q_INVOKABLE ActivitySession* joinForVideoSurface(const QString& appId);
    Q_INVOKABLE void minimize();
    void setCall(Call* call);
    void end();
    bool ended() const;
    void replaceAvailability(const std::vector<handlers::ActivityUpdateFrame>& entries);
    void updateAvailability(const handlers::ActivityUpdateFrame& entry);
    void configureRuntime(const QString& directory, bool allowUnsigned);
    void setVideoSurface(QObject* owner, const QString& activityId, bool active);
    bool videoSurfaceRequested() const;
    QQuickItem* videoItem() const;
    QRectF videoRect() const;

signals:
    void participantPopup(int serverId,
                          int channelId,
                          const QString& activity,
                          int userId,
                          const QVariantList& marks,
                          int durationMs);
    void runtimeStopped();
    void audioChanged();
    void changed();
    void viewChanged();
    void availabilityChanged();
    void sessionsChanged();
    void errorChanged();
    void videoItemChanged();
    void videoSurfaceRequestedChanged();
    void failed(const QString& message);

private:
    driscord::activities::ActivityService::Ports ports();
    QList<QPointer<ActivitySession>> snapshotSessions() const;
    ActivitySession* ensureSession(const QString& appId);
    void followMedia();
    void updateVideoDemand();
    void showSessions();
    void select(ActivitySession* session);
    void setView(View view);
    AuthManager* m_auth;
    ApiClient* m_api;
    UserDirectory* m_users;
    const QString m_apiOrigin;
    const QString m_favoritesAccount;
    QStringList m_favorites;
    driscord::gateway::Socket* m_initialSocket;
    std::function<driscord::gateway::Socket*()> m_socketFactory;
    std::unique_ptr<driscord::activities::ActivityService> m_catalog;
    QPointer<Call> m_call;
    QMetaObject::Connection m_callState;
    RecordModel* m_sessionsModel;
    QList<ActivitySession*> m_sessions;
    QPointer<ActivitySession> m_current;
    QHash<QObject*, QString> m_videoOwners;
    QHash<QObject*, QMetaObject::Connection> m_videoDestroyed;
    std::uint64_t m_callSerial = 0;
    View m_view = View::Call;
    QString m_error;
    QString m_runtimeDirectory;
    bool m_stopping = false;
    bool m_allowUnsigned = false;
    bool m_autoListen = false;
    bool m_audioSuppressed = false;
};
