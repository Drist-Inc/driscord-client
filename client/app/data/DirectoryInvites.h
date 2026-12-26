#pragma once

#include "api/directory/directory.hpp"
#include "data/RecordModel.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <string>

class ApiClient;
class Notices;
class QTimer;
class UserDirectory;

class DirectoryInvites : public QObject {
    Q_OBJECT
public:
    using Core = driscord::directory::Directory;
    using ConnectCheck = std::function<bool(int)>;
    using CoverSubmit = std::function<bool(int serverId, const QString& code, std::string bytes, std::string mime)>;

    DirectoryInvites(ApiClient* api,
                     Notices* notices,
                     UserDirectory* userDirectory,
                     handlers::UserId userId,
                     ConnectCheck canConnectChannel,
                     CoverSubmit submitCover,
                     QObject* parent = nullptr);
    ~DirectoryInvites() override;

    RecordModel* inviteModel() const;
    RecordModel* ownInviteModel() const;

    QVariantList invites() const;
    QVariantMap ownInvites() const;
    QVariantMap allInvites() const;

    QVariantList lifetimeOptions() const;
    QVariantList targetOptions(const Core& core) const;
    bool canView(const Core& core) const;
    bool canCreate(const Core& core, const QString& lifetime, const QString& maxUses, int targetChannelId) const;
    void createConfigured(Core& core,
                          const QString& lifetime,
                          const QString& maxUses,
                          int targetChannelId,
                          const QString& greeting,
                          const QString& appearanceAccent,
                          const QVariantMap& decorations) const;

    QVariantMap inviteCard(const Core& core, const QString& code) const;
    QVariantMap invitePreview(const Core& core) const;
    QString invitePreviewError(const Core& core) const;
    QString ownInviteError(const Core& core) const;
    QString inviteError(const Core& core) const;
    QVariantMap inviteTemplate(const Core& core) const;
    QString inviteTemplateError(const Core& core) const;

    void updateAppearance(Core& core,
                          const QString& code,
                          const QString& greeting,
                          const QString& appearanceAccent,
                          const QVariantMap& decorations) const;
    void updateTemplate(Core& core,
                        const QString& greeting,
                        const QString& appearanceAccent,
                        const QVariantMap& decorations) const;

    void uploadCover(const Core& core, const QString& code, const QUrl& image);
    void uploadTemplateCover(const Core& core, const QUrl& image);
    void removeCover(Core& core, const QString& code);
    void removeTemplateCover(Core& core);

    QString inviteLink(const Core& core, const QString& code) const;
    void copyInviteCode(const QString& code) const;
    void copyInviteLink(const Core& core, const QString& code) const;

    bool hasCreator(const Core& core, qint64 userId) const;
    void onServerChanged();
    void refresh(const Core& core);
    void end(bool clearModels);

signals:
    void changed();

private:
    struct InviteClock {
        QString snapshot;
        QDateTime serverTime;
        QElapsedTimer elapsed;

        void anchor(const std::string& rawSnapshot);
        QDateTime now() const;
    };

    struct ProjectedInvite {
        QVariantMap record;
        QDateTime expiresAt;
        bool expired = false;
    };

    struct CollectionProjection {
        InviteClock clock;
        QString serverTime;
        QList<ProjectedInvite> entries;
        QVariantList records;
    };

    bool isValidTargetChannel(const Core& core, int targetChannelId) const;
    void buildCollection(CollectionProjection& projection,
                         const Core& core,
                         const handlers::ServerInviteCollection& collection,
                         const QHash<qint64, QString>& targetLabels,
                         bool canView,
                         bool canManage) const;
    bool advanceCollection(CollectionProjection& projection) const;
    void updateTicker();
    void onTick();
    void readCover(const Core& core, const QUrl& image, const QString& code);

    ApiClient* m_api;
    Notices* m_notices;
    UserDirectory* m_userDirectory;
    const handlers::UserId m_userId;
    ConnectCheck m_canConnectChannel;
    CoverSubmit m_submitCover;
    RecordModel* m_invitesModel;
    RecordModel* m_ownInvitesModel;
    QTimer* m_ticker;
    mutable CollectionProjection m_own;
    mutable CollectionProjection m_all;
    mutable bool m_modelsDirty = false;
    bool m_canView = false;
    bool m_canManage = false;
    std::uint64_t m_selectionSerial = 0;
    std::uint64_t m_coverUploadSerial = 0;
    QHash<QString, std::uint64_t> m_coverUploadSerials;
    bool m_ended = false;
};
