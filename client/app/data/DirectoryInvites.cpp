#include "data/DirectoryInvites.h"

#include "api/ApiClient.h"
#include "api/directory/invites.hpp"
#include "api/validation.hpp"
#include "app/Notices.h"
#include "data/UserDirectory.h"
#include "data/UserModels.h"
#include "storage/DocumentFiles.h"
#include "utils/log.hpp"

#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <optional>
#include <utility>

namespace {
    namespace api = driscord::api;

    QString trDir(const char* source) { return QCoreApplication::translate("Directory", source); }

    QString text(const std::string& value) { return QString::fromStdString(value); }
    QString text(std::string_view value) {
        return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    }

    QString optionalText(const std::optional<api::Nullable<std::string>>& value) {
        return value && *value ? text(**value) : QString{};
    }

    std::optional<api::Nullable<std::string>> inviteDecorationUpdate(const QVariantMap& decorations,
                                                                     const QString& key) {
        const auto found = decorations.constFind(key);
        if (found == decorations.cend())
            return std::nullopt;
        const auto value = found->toString();
        return value.isEmpty() ? api::Nullable<std::string>{} : api::Nullable<std::string>{value.toStdString()};
    }

    handlers::InviteAppearanceUpdate inviteDecorationPatch(const QVariantMap& decorations) {
        return {
            .appearance_effect = inviteDecorationUpdate(decorations, QStringLiteral("appearanceEffect")),
            .appearance_frame = inviteDecorationUpdate(decorations, QStringLiteral("appearanceFrame")),
            .appearance_font = inviteDecorationUpdate(decorations, QStringLiteral("appearanceFont")),
        };
    }

    QList<QByteArray> inviteRoles() {
        return {"code",
                "creatorId",
                "creatorName",
                "creatorUsername",
                "createdAt",
                "link",
                "expiresAt",
                "maxUses",
                "usesCount",
                "targetChannelId",
                "targetName",
                "usageCountSince",
                "status",
                "canRevoke"};
    }
} // namespace

void DirectoryInvites::InviteClock::anchor(const std::string& rawSnapshot) {
    const auto stamp = text(rawSnapshot);
    if (snapshot == stamp)
        return;
    snapshot = stamp;
    serverTime = QDateTime::fromString(stamp, Qt::ISODateWithMs);
    if (serverTime.isValid())
        elapsed.start();
    else
        elapsed.invalidate();
}

QDateTime DirectoryInvites::InviteClock::now() const {
    return elapsed.isValid() ? serverTime.addMSecs(elapsed.elapsed()) : QDateTime{};
}

DirectoryInvites::DirectoryInvites(ApiClient* api,
                                   Notices* notices,
                                   UserDirectory* userDirectory,
                                   handlers::UserId userId,
                                   ConnectCheck canConnectChannel,
                                   CoverSubmit submitCover,
                                   QObject* parent)
    : QObject(parent)
    , m_api(api)
    , m_notices(notices)
    , m_userDirectory(userDirectory)
    , m_userId(userId)
    , m_canConnectChannel(std::move(canConnectChannel))
    , m_submitCover(std::move(submitCover))
    , m_invitesModel(new RecordModel(inviteRoles(), this))
    , m_ownInvitesModel(new RecordModel(inviteRoles(), this))
    , m_ticker(new QTimer(this)) {
    m_ticker->setInterval(1000);
    connect(m_ticker, &QTimer::timeout, this, &DirectoryInvites::onTick);
}

DirectoryInvites::~DirectoryInvites() { end(false); }

RecordModel* DirectoryInvites::inviteModel() const { return m_invitesModel; }
RecordModel* DirectoryInvites::ownInviteModel() const { return m_ownInvitesModel; }

QVariantList DirectoryInvites::invites() const {
    if (m_canManage) {
        if (advanceCollection(m_all))
            m_modelsDirty = true;
        return m_all.records;
    }
    if (advanceCollection(m_own))
        m_modelsDirty = true;
    return m_own.records;
}

QVariantMap DirectoryInvites::ownInvites() const {
    if (advanceCollection(m_own))
        m_modelsDirty = true;
    return {{"items", m_own.records}, {"serverTime", m_own.serverTime}};
}

QVariantMap DirectoryInvites::allInvites() const {
    if (m_canManage && advanceCollection(m_all))
        m_modelsDirty = true;
    return {{"items", m_canManage ? m_all.records : QVariantList{}},
            {"serverTime", m_canManage ? m_all.serverTime : QString{}}};
}

QVariantList DirectoryInvites::lifetimeOptions() const {
    return {QVariantMap{{"value", "30m"}, {"label", trDir("30 minutes")}},
            QVariantMap{{"value", "1h"}, {"label", trDir("1 hour")}},
            QVariantMap{{"value", "6h"}, {"label", trDir("6 hours")}},
            QVariantMap{{"value", "12h"}, {"label", trDir("12 hours")}},
            QVariantMap{{"value", "1d"}, {"label", trDir("1 day")}},
            QVariantMap{{"value", "7d"}, {"label", trDir("7 days")}},
            QVariantMap{{"value", "14d"}, {"label", trDir("14 days")}},
            QVariantMap{{"value", "30d"}, {"label", trDir("30 days")}},
            QVariantMap{{"value", "never"}, {"label", trDir("Never")}}};
}

bool DirectoryInvites::canView(const Core& core) const {
    const auto selected = core.selection().server;
    return selected && core.confirmed(*selected);
}

bool DirectoryInvites::isValidTargetChannel(const Core& core, int targetChannelId) const {
    if (targetChannelId <= 0 || !canView(core))
        return false;
    const auto id = handlers::ChannelId{targetChannelId};
    const auto* channel = core.channel(id);
    return channel != nullptr && channel->kind == handlers::ChannelKind::Voice &&
           m_canConnectChannel(targetChannelId) && core.has_permission(handlers::Permission::ViewChannel, id);
}

QVariantList DirectoryInvites::targetOptions(const Core& core) const {
    QVariantList options{QVariantMap{{"id", 0}, {"label", trDir("On server")}}};
    if (!canView(core))
        return options;
    for (const auto& channel : core.channels()) {
        if (channel.kind == handlers::ChannelKind::Voice && m_canConnectChannel(static_cast<int>(channel.id.value)) &&
            core.has_permission(handlers::Permission::ViewChannel, channel.id))
            options.append(QVariantMap{{"id", static_cast<int>(channel.id.value)}, {"label", text(channel.name)}});
    }
    return options;
}

bool DirectoryInvites::canCreate(const Core& core,
                                 const QString& lifetime,
                                 const QString& maxUses,
                                 int targetChannelId) const {
    if (!core.has_permission(handlers::Permission::CreateInvite) || targetChannelId < 0)
        return false;
    if (!driscord::directory::parse_invite_lifetime(lifetime.toStdString()) ||
        !driscord::directory::normalize_invite_max_uses(maxUses.toStdString()))
        return false;
    return targetChannelId == 0 || isValidTargetChannel(core, targetChannelId);
}

void DirectoryInvites::createConfigured(Core& core,
                                        const QString& lifetime,
                                        const QString& maxUses,
                                        int targetChannelId,
                                        const QString& greeting,
                                        const QString& appearanceAccent,
                                        const QVariantMap& decorations) const {
    if (!canCreate(core, lifetime, maxUses, targetChannelId))
        return;
    const auto target = targetChannelId > 0 ? std::optional(handlers::ChannelId{targetChannelId}) : std::nullopt;
    const auto greetingUtf8 = greeting.toUtf8();
    auto options = driscord::directory::parse_configured_invite(
        lifetime.toStdString(),
        maxUses.toStdString(),
        target,
        std::string_view(greetingUtf8.constData(), static_cast<std::size_t>(greetingUtf8.size())),
        appearanceAccent.toStdString(),
        inviteDecorationPatch(decorations));
    if (options)
        core.server_invites().create(std::move(*options));
}

QVariantMap DirectoryInvites::inviteCard(const Core& core, const QString& code) const {
    using State = driscord::directory::InviteCards::State;
    const auto* card = core.invite_card(code.toStdString());
    QString state = QStringLiteral("loading");
    QString reason;
    QString error;
    if (card) {
        switch (card->state) {
            case State::Loading:
                break;
            case State::Ready:
                state = QStringLiteral("ready");
                break;
            case State::Invalid:
                state = QStringLiteral("invalid");
                reason = QStringLiteral("invite_invalid");
                error = trDir("This invite is invalid or has been revoked");
                break;
            case State::Expired:
                state = QStringLiteral("invalid");
                reason = QStringLiteral("invite_expired");
                error = trDir("This invite has expired");
                break;
            case State::Exhausted:
                state = QStringLiteral("invalid");
                reason = QStringLiteral("invite_exhausted");
                error = trDir("This invite has reached its use limit");
                break;
            case State::Unavailable:
                state = QStringLiteral("unavailable");
                break;
        }
    }
    const auto* preview = card && card->preview ? &*card->preview : nullptr;
    if (!preview)
        return {{"state", state},
                {"reason", reason},
                {"error", error},
                {"serverName", QString()},
                {"serverDescription", QString()},
                {"avatarUrl", QString()},
                {"appearanceAccent", QString()},
                {"appearanceEffect", QString()},
                {"appearanceFrame", QString()},
                {"appearanceFont", QString()},
                {"greeting", QString()},
                {"coverUrl", QString()},
                {"memberCount", 0LL},
                {"onlineCount", 0LL}};
    return {{"state", state},
            {"reason", reason},
            {"error", error},
            {"serverName", text(preview->server_name)},
            {"serverDescription", preview->server_description ? text(*preview->server_description) : QString()},
            {"avatarUrl", m_userDirectory->avatarUrl(text(preview->avatar_url.as_optional().value_or(std::string())))},
            {"appearanceAccent", optionalText(preview->appearance_accent)},
            {"appearanceEffect", optionalText(preview->appearance_effect)},
            {"appearanceFrame", optionalText(preview->appearance_frame)},
            {"appearanceFont", optionalText(preview->appearance_font)},
            {"greeting", preview->greeting && *preview->greeting ? text(**preview->greeting) : QString{}},
            {"coverUrl",
             m_userDirectory->avatarUrl(
                 text(preview->cover_url && *preview->cover_url ? **preview->cover_url : std::string{}))},
            {"memberCount", static_cast<qlonglong>(preview->member_count)},
            {"onlineCount", static_cast<qlonglong>(preview->online_count)}};
}

QVariantMap DirectoryInvites::invitePreview(const Core& core) const {
    const auto& preview = core.invite_preview();
    if (!preview)
        return {};
    return {{"serverName", text(preview->server_name)},
            {"serverDescription", preview->server_description ? text(*preview->server_description) : QString{}},
            {"avatarUrl", m_userDirectory->avatarUrl(text(preview->avatar_url.as_optional().value_or(std::string())))},
            {"appearanceAccent", optionalText(preview->appearance_accent)},
            {"appearanceEffect", optionalText(preview->appearance_effect)},
            {"appearanceFrame", optionalText(preview->appearance_frame)},
            {"appearanceFont", optionalText(preview->appearance_font)},
            {"greeting", preview->greeting && *preview->greeting ? text(**preview->greeting) : QString{}},
            {"coverUrl",
             m_userDirectory->avatarUrl(
                 text(preview->cover_url && *preview->cover_url ? **preview->cover_url : std::string{}))},
            {"memberCount", static_cast<qlonglong>(preview->member_count)},
            {"onlineCount", static_cast<qlonglong>(preview->online_count)}};
}

QString DirectoryInvites::invitePreviewError(const Core& core) const {
    const auto problem = core.invite_preview_problem();
    if (!problem)
        return {};
    switch (*problem) {
        case Core::InvitePreviewProblem::Invalid:
            return trDir("This invite is invalid or has been revoked");
        case Core::InvitePreviewProblem::Expired:
            return trDir("This invite has expired");
        case Core::InvitePreviewProblem::Exhausted:
            return trDir("This invite has reached its use limit");
        case Core::InvitePreviewProblem::Unavailable:
            return trDir("Couldn't load this invite. Please try again.");
    }
    LOG_ERROR() << "[directory] an unknown invite preview problem" << static_cast<int>(*problem);
    return {};
}

QString DirectoryInvites::ownInviteError(const Core& core) const {
    const auto problem = core.server_invites().own_problem();
    if (!problem)
        return {};
    switch (*problem) {
        case Core::OwnInviteProblem::Unavailable:
            return trDir("Failed to load your invite. Try again.");
        case Core::OwnInviteProblem::Denied:
            return trDir("You can no longer view invites on this server.");
    }
    LOG_ERROR() << "[directory] an unknown own invite problem" << static_cast<int>(*problem);
    return {};
}

QString DirectoryInvites::inviteError(const Core& core) const {
    const auto& invites = core.server_invites();
    const auto problem = invites.problem();
    if (!problem)
        return {};
    switch (*problem) {
        case Core::Problem::InvitesFailed:
            return trDir("Failed to load invites. Try again.");
        case Core::Problem::CreateInviteFailed:
            return trDir("Failed to create an invite. Try again.");
        case Core::Problem::DeleteInviteFailed:
            return trDir("Failed to revoke the invite. Try again.");
        case Core::Problem::InviteAppearanceFailed:
            return invites.appearance_error().empty() ? trDir("Failed to update the invitation appearance")
                                                      : text(invites.appearance_error());
        case Core::Problem::InviteLimitReached:
            return trDir("This server has reached its invite limit. Revoke an invite before creating another.");
        case Core::Problem::InvitesDenied:
            return trDir("You do not have permission to manage these invites.");
        case Core::Problem::UsernameTaken:
        case Core::Problem::SearchServersFailed:
        case Core::Problem::JoinServerFailed:
        case Core::Problem::PublicServerUnavailable:
        case Core::Problem::MembershipLimit:
        case Core::Problem::CreateServerFailed:
        case Core::Problem::CreateChannelFailed:
        case Core::Problem::RenameChannelFailed:
        case Core::Problem::ChannelMediaFailed:
        case Core::Problem::UpdateChannelAppearanceFailed:
        case Core::Problem::RenameServerFailed:
        case Core::Problem::ServerAvatarFailed:
        case Core::Problem::UpdateServerFailed:
        case Core::Problem::DeleteChannelFailed:
        case Core::Problem::ChannelDeleteDenied:
        case Core::Problem::ChannelDeleteRefreshFailed:
        case Core::Problem::InvalidInvite:
        case Core::Problem::ExpiredInvite:
        case Core::Problem::ExhaustedInvite:
        case Core::Problem::AcceptInviteFailed:
        case Core::Problem::UsersFailed:
        case Core::Problem::NotOwner:
        case Core::Problem::SendInviteFailed:
        case Core::Problem::LeaveServerFailed:
        case Core::Problem::DeleteServerFailed:
        case Core::Problem::KickMemberFailed:
        case Core::Problem::KickDenied:
        case Core::Problem::RoleChangeFailed:
        case Core::Problem::RolesDenied:
        case Core::Problem::OverwritesFailed:
            return {};
    }
    LOG_ERROR() << "[directory] an unknown invite problem" << static_cast<int>(*problem);
    return {};
}

QVariantMap DirectoryInvites::inviteTemplate(const Core& core) const {
    if (!core.has_permission(handlers::Permission::ManageInvites))
        return {};
    const auto& style = core.server_invites().invite_template();
    const auto& cover = core.server_invites().template_cover();
    const auto coverUrl = cover.empty()
                              ? QString{}
                              : QStringLiteral("data:image/png;base64,") +
                                    QString::fromLatin1(QByteArray::fromRawData(cover.data(), cover.size()).toBase64());
    return {{"greeting", style.greeting ? text(*style.greeting) : QString{}},
            {"appearanceAccent", style.appearance_accent ? text(*style.appearance_accent) : QString{}},
            {"appearanceEffect", optionalText(style.appearance_effect)},
            {"appearanceFrame", optionalText(style.appearance_frame)},
            {"appearanceFont", optionalText(style.appearance_font)},
            {"coverUrl", coverUrl},
            {"hasCover", style.cover_revision.has_value()}};
}

QString DirectoryInvites::inviteTemplateError(const Core& core) const {
    const auto& failure = core.server_invites().template_failure();
    if (!failure)
        return {};
    if (!failure->message.empty())
        return text(failure->message);
    return trDir("Failed to update the invitation appearance");
}

void DirectoryInvites::updateAppearance(Core& core,
                                        const QString& code,
                                        const QString& greeting,
                                        const QString& appearanceAccent,
                                        const QVariantMap& decorations) const {
    if (core.has_permission(handlers::Permission::ManageInvites) && !code.isEmpty())
        core.server_invites().update_appearance(code.toStdString(),
                                                greeting.toStdString(),
                                                appearanceAccent.toUpper().toStdString(),
                                                inviteDecorationPatch(decorations));
}

void DirectoryInvites::updateTemplate(Core& core,
                                      const QString& greeting,
                                      const QString& appearanceAccent,
                                      const QVariantMap& decorations) const {
    core.server_invites().update_template(greeting.toStdString(),
                                          appearanceAccent.toUpper().toStdString(),
                                          inviteDecorationPatch(decorations));
}

void DirectoryInvites::uploadCover(const Core& core, const QString& code, const QUrl& image) {
    if (!code.isEmpty())
        readCover(core, image, code);
}

void DirectoryInvites::uploadTemplateCover(const Core& core, const QUrl& image) { readCover(core, image, {}); }

void DirectoryInvites::readCover(const Core& core, const QUrl& image, const QString& code) {
    const auto path = document_files::path(image);
    const auto selected = core.selection().server;
    const int server = selected ? static_cast<int>(selected->value) : -1;
    if (!core.has_permission(handlers::Permission::ManageInvites) || server < 0)
        return;
    if (!path) {
        m_notices->show(trDir("Could not read the invitation cover image"));
        return;
    }

    const auto selection = m_selectionSerial;
    const auto serial = ++m_coverUploadSerial;
    m_coverUploadSerials.insert(code, serial);
    QThreadPool::globalInstance()->start(
        [self = QPointer<DirectoryInvites>(this), path = *path, code, server, selection, serial] {
            auto [bytes, mime] = user_models::readAppearanceImage(path);
            if (auto* app = QCoreApplication::instance())
                QMetaObject::invokeMethod(
                    app,
                    [self, bytes = std::move(bytes), mime = std::move(mime), code, server, selection, serial] {
                        if (!self || self->m_ended || self->m_selectionSerial != selection ||
                            self->m_coverUploadSerials.value(code) != serial)
                            return;
                        if (bytes.isEmpty()) {
                            self->m_notices->show(trDir("Could not read the invitation cover image"));
                            return;
                        }
                        self->m_submitCover(server, code, bytes.toStdString(), mime.toStdString());
                    },
                    Qt::QueuedConnection);
        });
}

void DirectoryInvites::removeCover(Core& core, const QString& code) {
    if (core.has_permission(handlers::Permission::ManageInvites) && !code.isEmpty()) {
        m_coverUploadSerials.insert(code, ++m_coverUploadSerial);
        core.server_invites().remove_cover(code.toStdString());
    }
}

void DirectoryInvites::removeTemplateCover(Core& core) {
    if (core.has_permission(handlers::Permission::ManageInvites))
        m_coverUploadSerials.insert({}, ++m_coverUploadSerial);
    core.server_invites().remove_template_cover();
}

QString DirectoryInvites::inviteLink(const Core& core, const QString& code) const {
    return text(core.invite_link(code.toStdString(), m_api->baseUrl().toStdString()));
}

void DirectoryInvites::copyInviteCode(const QString& code) const {
    if (api::valid_invite_code(code.toStdString())) {
        if (auto* clipboard = QGuiApplication::clipboard())
            clipboard->setText(code.trimmed());
    }
}

void DirectoryInvites::copyInviteLink(const Core& core, const QString& code) const {
    const auto link = inviteLink(core, code);
    if (!link.isEmpty()) {
        if (auto* clipboard = QGuiApplication::clipboard())
            clipboard->setText(link);
    }
}

bool DirectoryInvites::hasCreator(const Core& core, qint64 userId) const {
    const auto authored = [userId](const auto& invite) { return invite.creator_id.value == userId; };
    return std::ranges::any_of(core.server_invites().own_invites().items, authored) ||
           std::ranges::any_of(core.server_invites().all_invites().items, authored);
}

void DirectoryInvites::onServerChanged() {
    ++m_selectionSerial;
    m_coverUploadSerials.clear();
}

void DirectoryInvites::buildCollection(CollectionProjection& projection,
                                       const Core& core,
                                       const handlers::ServerInviteCollection& collection,
                                       const QHash<qint64, QString>& targetLabels,
                                       bool canView,
                                       bool canManage) const {
    projection.clock.anchor(collection.server_time);
    projection.serverTime = text(collection.server_time);
    projection.entries.clear();
    projection.records.clear();
    if (!canView)
        return;

    const auto now = projection.clock.now();
    projection.entries.reserve(static_cast<qsizetype>(collection.items.size()));
    projection.records.reserve(static_cast<qsizetype>(collection.items.size()));
    for (const auto& invite : collection.items) {
        const auto code = text(invite.code);
        const auto creator = invite.creator ? m_userDirectory->shown(m_userDirectory->cache().newest(*invite.creator))
                                            : m_userDirectory->user(invite.creator_id).value_or(QVariantMap{});
        const auto target = invite.target_channel_id.as_optional();
        const QString targetName =
            target ? targetLabels.value(target->value, trDir("Unavailable voice channel")) : trDir("On server");
        auto status = text(handlers::to_string(invite.status));
        const auto expires = text(invite.expires_at.as_optional().value_or(""));
        const auto expiryTime = QDateTime::fromString(expires, Qt::ISODateWithMs);
        bool expired = status == QStringLiteral("expired");
        if (!expired && now.isValid() && expiryTime.isValid() && now >= expiryTime) {
            status = QStringLiteral("expired");
            expired = true;
        }
        QVariantMap record{
            {"id", code},
            {"code", code},
            {"creatorId", static_cast<int>(invite.creator_id.value)},
            {"creatorName", creator.value(QStringLiteral("displayName"), trDir("Unknown user"))},
            {"creatorUsername", creator.value(QStringLiteral("username"), QString())},
            {"createdAt", text(invite.created_at)},
            {"link", inviteLink(core, code)},
            {"expiresAt", expires},
            {"maxUses", text(invite.max_uses.as_optional().value_or(""))},
            {"usesCount", text(invite.uses_count)},
            {"targetChannelId", target ? static_cast<int>(target->value) : 0},
            {"targetName", targetName},
            {"status", status},
            {"usageCountSince", text(invite.usage_count_since)},
            {"greeting", invite.greeting && *invite.greeting ? text(**invite.greeting) : QString{}},
            {"appearanceAccent", optionalText(invite.appearance_accent)},
            {"appearanceEffect", optionalText(invite.appearance_effect)},
            {"appearanceFrame", optionalText(invite.appearance_frame)},
            {"appearanceFont", optionalText(invite.appearance_font)},
            {"coverUrl",
             m_userDirectory->avatarUrl(
                 text(invite.cover_url && *invite.cover_url ? **invite.cover_url : std::string{}))},
            {"canRevoke", invite.creator_id == m_userId || canManage},
        };
        projection.records.append(record);
        projection.entries.append(
            ProjectedInvite{.record = std::move(record), .expiresAt = expiryTime, .expired = expired});
    }
}

bool DirectoryInvites::advanceCollection(CollectionProjection& projection) const {
    const auto now = projection.clock.now();
    if (!now.isValid())
        return false;
    bool changedAny = false;
    for (qsizetype i = 0; i < projection.entries.size(); ++i) {
        auto& entry = projection.entries[i];
        if (!entry.expired && entry.expiresAt.isValid() && now >= entry.expiresAt) {
            entry.expired = true;
            entry.record.insert(QStringLiteral("status"), QStringLiteral("expired"));
            projection.records[i] = entry.record;
            changedAny = true;
        }
    }
    return changedAny;
}

void DirectoryInvites::updateTicker() {
    const auto hasPending = [](const CollectionProjection& projection) {
        return std::ranges::any_of(projection.entries, [](const ProjectedInvite& entry) {
            return !entry.expired && entry.expiresAt.isValid();
        });
    };
    if (!m_ended && (m_modelsDirty || hasPending(m_own) || (m_canManage && hasPending(m_all)))) {
        if (!m_ticker->isActive())
            m_ticker->start();
    } else {
        m_ticker->stop();
    }
}

void DirectoryInvites::onTick() {
    if (m_ended) {
        m_ticker->stop();
        return;
    }
    const bool ownChanged = advanceCollection(m_own);
    const bool allChanged = m_canManage && advanceCollection(m_all);
    if (!ownChanged && !allChanged && !m_modelsDirty)
        return;
    m_modelsDirty = false;
    m_invitesModel->setRecords(m_canManage ? m_all.records : m_own.records);
    m_ownInvitesModel->setRecords(m_own.records);
    updateTicker();
    emit changed();
}

void DirectoryInvites::refresh(const Core& core) {
    m_modelsDirty = false;
    m_canView = canView(core);
    m_canManage = core.has_permission(handlers::Permission::ManageInvites);
    QHash<qint64, QString> targetLabels;
    if (m_canView) {
        for (const auto& channel : core.channels()) {
            if (channel.kind == handlers::ChannelKind::Voice &&
                m_canConnectChannel(static_cast<int>(channel.id.value)) &&
                core.has_permission(handlers::Permission::ViewChannel, channel.id))
                targetLabels.insert(channel.id.value, text(channel.name));
        }
    }
    buildCollection(m_own, core, core.server_invites().own_invites(), targetLabels, m_canView, m_canManage);
    if (m_canManage) {
        buildCollection(m_all, core, core.server_invites().all_invites(), targetLabels, m_canView, m_canManage);
    } else {
        m_all.clock.anchor(core.server_invites().all_invites().server_time);
        m_all.serverTime.clear();
        m_all.entries.clear();
        m_all.records.clear();
    }
    m_invitesModel->setRecords(m_canManage ? m_all.records : m_own.records);
    m_ownInvitesModel->setRecords(m_own.records);
    updateTicker();
    emit changed();
}

void DirectoryInvites::end(bool clearModels) {
    m_ended = true;
    ++m_selectionSerial;
    m_coverUploadSerials.clear();
    m_ticker->stop();
    m_own.entries.clear();
    m_own.records.clear();
    m_all.entries.clear();
    m_all.records.clear();
    if (clearModels) {
        m_invitesModel->setRecords({});
        m_ownInvitesModel->setRecords({});
    }
}
