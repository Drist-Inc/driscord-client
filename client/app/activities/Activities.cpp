#include "activities/Activities.h"
#include "activities/ActivityBrowserPolicy.h"
#include "activities/cef/CefActivityRuntime.h"

#include "api/ApiClient.h"
#include "api/QtGatewaySocket.h"
#include "calls/Call.h"
#include "config.hpp"
#include "session/AuthManager.h"
#include "storage/ActivitySettingsStore.h"
#include "storage/AudioSettingsStore.h"
#include "storage/SecretStore.h"
#include "utils/log.hpp"

#include <algorithm>
#include <utility>

namespace {
    namespace activity = driscord::activities;
    using Phase = activity::ActivityService::Phase;
    QString text(const std::string& value) { return QString::fromStdString(value); }
} // namespace

Activities::Activities(AuthManager* auth,
                       ApiClient* api,
                       UserDirectory* users,
                       const QString& apiOrigin,
                       QObject* parent,
                       driscord::gateway::Socket* socket,
                       std::function<driscord::gateway::Socket*()> socketFactory)
    : QObject(parent)
    , m_auth(auth)
    , m_api(api)
    , m_users(users)
    , m_apiOrigin(apiOrigin)
    , m_favoritesAccount(
          SecretStore::namespaceId(apiOrigin, auth->loggedIn() ? auth->userId() : auth->restoringUserId()))
    , m_favorites(activity_settings_store::favorites(m_favoritesAccount))
    , m_initialSocket(socket)
    , m_socketFactory(std::move(socketFactory))
    , m_sessionsModel(new RecordModel({"id", "session"}, this))
    , m_autoListen(audio_settings_store::activityAutoListen()) {
    connect(m_api, &ApiClient::languageChanged, this, &Activities::changed);
    connect(m_api, &ApiClient::languageChanged, this, &Activities::availabilityChanged);
    auto* catalogSocket = new QtGatewaySocket(this, {}, driscord::activity_config::kFrameBytes, api->route());
    m_catalog = std::make_unique<activity::ActivityService>(
        handlers::RestApi{*api},
        *catalogSocket,
        apiOrigin.toStdString(),
        ports(),
        activity::ActivityService::Listener{
            .changed = [this] { emit changed(); },
            .availability =
                [this] {
                    if (ended())
                        return;
                    const QPointer<Activities> guard(this);
                    std::vector<handlers::ActivityUpdateFrame> entries;
                    for (const auto& [place, summaries] : m_catalog->availability())
                        entries.push_back(
                            {.server_id = place.first, .channel_id = place.second, .activities = summaries});
                    for (const auto& session : snapshotSessions()) {
                        if (!session)
                            continue;
                        session->replaceAvailability(entries);
                        if (!guard || ended())
                            return;
                    }
                    emit availabilityChanged();
                    if (!guard || ended())
                        return;
                    emit changed();
                    if (!guard || ended())
                        return;
                    emit audioChanged();
                    if (!guard || ended())
                        return;
                    followMedia();
                },
            .snapshot = {},
            .ack = {},
            .error =
                [this](const auto& frame) {
                    m_error = text(frame.message);
                    emit errorChanged();
                    emit failed(m_error);
                },
        });
}

Activities::~Activities() { end(); }

activity::ActivityService::Ports Activities::ports() {
    return makeActivityServicePorts(
        this,
        m_auth,
        [this] { return ended(); },
        [this] { return m_call && m_call->connected(); });
}

QList<QPointer<ActivitySession>> Activities::snapshotSessions() const {
    QList<QPointer<ActivitySession>> snapshot;
    snapshot.reserve(m_sessions.size());
    for (auto* session : m_sessions) snapshot.append(session);
    return snapshot;
}

void Activities::setCall(Call* call) {
    if (ended() || m_call == call)
        return;
    const QPointer<Activities> guard(this);
    const QPointer<Call> target(call);
    const auto serial = ++m_callSerial;
    disconnect(m_callState);
    for (const auto& connection : std::as_const(m_videoDestroyed)) disconnect(connection);
    m_videoDestroyed.clear();
    m_videoOwners.clear();

    QList<QPointer<ActivitySession>> retiring;
    if (m_call) {
        const auto oldSessions = std::exchange(m_sessions, {});
        retiring.reserve(oldSessions.size());
        for (auto* session : oldSessions) retiring.append(session);
        m_current.clear();
    }
    m_call = call;
    if (!retiring.isEmpty())
        showSessions();
    const auto stillCurrent = [&] { return guard && !ended() && m_callSerial == serial && (!call || target); };
    for (const auto& session : retiring) {
        if (!session)
            continue;
        session->end();
        if (session)
            session->deleteLater();
    }
    if (!stillCurrent())
        return;

    for (const auto& session : snapshotSessions()) {
        if (!session)
            continue;
        session->setCall(call);
        if (!stillCurrent())
            return;
    }
    setView(View::Call);
    if (!stillCurrent())
        return;

    if (call) {
        m_catalog->set_call(call->id(), call->serverId(), call->channelId());
        m_callState = connect(call, &Call::stateChanged, this, [this] {
            if (ended())
                return;
            if (m_call && m_call->ended())
                return setCall(nullptr);
            emit changed();
            followMedia();
        });
    } else {
        m_catalog->clear_call();
    }
    emit sessionsChanged();
    if (!stillCurrent())
        return;
    emit changed();
    if (!stillCurrent())
        return;
    emit audioChanged();
    if (!stillCurrent())
        return;
    emit videoItemChanged();
    if (!stillCurrent())
        return;
    emit videoSurfaceRequestedChanged();
    if (!stillCurrent())
        return;
    followMedia();
}

ActivitySession* Activities::ensureSession(const QString& appId) {
    if (appId.isEmpty() || ended())
        return nullptr;
    for (auto* session : std::as_const(m_sessions))
        if (session->appId() == appId)
            return session;
    auto* socket = m_initialSocket   ? std::exchange(m_initialSocket, nullptr)
                   : m_socketFactory ? m_socketFactory()
                                     : nullptr;
    auto* session = new ActivitySession(m_auth, m_api, m_users, m_apiOrigin, appId, this, socket);
    m_sessions.append(session);
    session->configureRuntime(m_runtimeDirectory, m_allowUnsigned);
    session->setAudioSuppressed(m_audioSuppressed);
    connect(session, &ActivitySession::changed, this, [this] {
        if (ended())
            return;
        updateVideoDemand();
        if (!ended())
            emit changed();
    });
    connect(session, &ActivitySession::audioChanged, this, &Activities::audioChanged);
    connect(session, &ActivitySession::videoItemChanged, this, &Activities::videoItemChanged);
    connect(session, &ActivitySession::videoSurfaceRequestedChanged, this, &Activities::videoSurfaceRequestedChanged);
    connect(session, &ActivitySession::runtimeStopped, this, &Activities::runtimeStopped);
    connect(session, &ActivitySession::failed, this, &Activities::failed);
    connect(session, &ActivitySession::errorChanged, this, &Activities::errorChanged);
    connect(session, &ActivitySession::viewChanged, this, [this, session] {
        if (ended() || m_current != session || m_view == View::Picker)
            return;
        switch (session->view()) {
            case ActivitySession::View::Call:
            case ActivitySession::View::PictureInPicture:
                setView(View::Call);
                return;
            case ActivitySession::View::Picker:
                setView(View::Picker);
                return;
            case ActivitySession::View::Activity:
                setView(View::Activity);
                return;
        }
        LOG_ERROR() << "Activity: unknown view " << static_cast<int>(session->view());
    });
    session->setCall(m_call);
    std::vector<handlers::ActivityUpdateFrame> entries;
    for (const auto& [place, summaries] : m_catalog->availability())
        entries.push_back({.server_id = place.first, .channel_id = place.second, .activities = summaries});
    session->replaceAvailability(entries);
    session->setAutoListen(m_autoListen);
    if (!m_current)
        select(session);
    showSessions();
    emit sessionsChanged();
    return session;
}

void Activities::select(ActivitySession* session) {
    if (m_current == session)
        return;
    auto* previous = m_current.data();
    m_current = session;
    if (previous)
        previous->minimize();
    emit changed();
    emit audioChanged();
    emit videoItemChanged();
}

void Activities::present(ActivitySession* session) {
    if (ended() || !m_sessions.contains(session) || !session->joined())
        return;
    select(session);
    setView(View::Activity);
    session->open();
}

void Activities::popOut(ActivitySession* session) {
    if (ended() || !m_sessions.contains(session) || !session->joined())
        return;
    const QPointer<Activities> guard(this);
    const QPointer<ActivitySession> target(session);
    session->setPictureInPicture(true);
    if (!guard || ended() || !target || !target->pictureInPicture())
        return;
    for (const auto& other : snapshotSessions()) {
        if (!other || other == target)
            continue;
        other->setPictureInPicture(false);
        if (!guard || ended())
            return;
    }
}

void Activities::open() {
    if (ended())
        return;
    if (!m_current || (!m_current->joined() && !m_current->pending())) {
        const auto existing = std::ranges::find_if(m_sessions, [](auto* session) { return session->joined(); });
        if (existing == m_sessions.end())
            return showPicker();
        select(*existing);
    }
    setView(View::Activity);
    if (m_current && !ended())
        m_current->start(m_catalog->apps(), true);
}

void Activities::showPicker() {
    if (!available())
        return;
    m_error.clear();
    emit errorChanged();
    setView(View::Picker);
    if (m_current)
        m_current->minimize();
    m_catalog->list_apps();
}

void Activities::toggleFavorite(const QString& appId) {
    if (ended() || appId.isEmpty() ||
        std::ranges::none_of(m_catalog->apps(), [&appId](const auto& app) { return text(app.app_id) == appId; }))
        return;

    if (!m_favorites.removeAll(appId))
        m_favorites.append(appId);
    activity_settings_store::saveFavorites(m_favoritesAccount, m_favorites);
    emit changed();
}

void Activities::choose(const QString& appId) {
    if (!supported() || !m_call || ended() ||
        (!m_catalog->availability(m_catalog->server(), m_catalog->channel(), appId.toStdString()) &&
         std::ranges::none_of(m_catalog->apps(), [&appId](const auto& app) { return text(app.app_id) == appId; })))
        return;
    auto* session = ensureSession(appId);
    if (!session)
        return;
    select(session);
    setView(View::Activity);
    session->start(m_catalog->apps(), true);
}

ActivitySession* Activities::joinForVideoSurface(const QString& appId) {
    auto* session = ensureSession(appId);
    if (session)
        session->start(m_catalog->apps(), false);
    return session;
}

void Activities::setVideoSurface(QObject* owner, const QString& activityId, bool active) {
    if (!owner || ended())
        return;
    if (!active || activityId.isEmpty()) {
        m_videoOwners.remove(owner);
        disconnect(m_videoDestroyed.take(owner));
    } else {
        m_videoOwners.insert(owner, activityId);
        if (!m_videoDestroyed.contains(owner))
            m_videoDestroyed.insert(owner, connect(owner, &QObject::destroyed, this, [this, owner] {
                                        m_videoOwners.remove(owner);
                                        m_videoDestroyed.remove(owner);
                                        if (!ended())
                                            updateVideoDemand();
                                    }));
    }
    updateVideoDemand();
}

void Activities::updateVideoDemand() {
    if (ended())
        return;
    const QPointer<Activities> guard(this);
    for (const auto& session : snapshotSessions()) {
        if (!session)
            continue;
        auto activityId = session->activityId();
        if (activityId.isEmpty())
            activityId = session->media().value(QStringLiteral("id")).toString();
        session->setVideoSurfaceRequested(!activityId.isEmpty() && m_videoOwners.values().contains(activityId));
        if (!guard || ended())
            return;
    }
    emit videoSurfaceRequestedChanged();
}

void Activities::followMedia() {
    if (!m_autoListen || !available())
        return;
    const auto found = m_catalog->availability().find({m_call->serverId(), m_call->channelId()});
    if (found == m_catalog->availability().end())
        return;
    const auto summaries = found->second;
    const QPointer<Activities> guard(this);
    for (const auto& summary : summaries) {
        if (summary.preview && summary.preview->audio.value_or(false))
            ensureSession(text(summary.app_id));
        if (!guard || !available())
            return;
    }
}

void Activities::setAutoListen(bool enabled) {
    if (std::exchange(m_autoListen, enabled) == enabled)
        return;
    audio_settings_store::saveActivityAutoListen(enabled);
    const QPointer<Activities> guard(this);
    for (const auto& session : snapshotSessions()) {
        if (!session)
            continue;
        session->setAutoListen(enabled);
        if (!guard || ended())
            return;
    }
    followMedia();
    emit audioChanged();
}

void Activities::setAudioSuppressed(bool suppressed) {
    if (std::exchange(m_audioSuppressed, suppressed) == suppressed)
        return;
    const QPointer<Activities> guard(this);
    for (const auto& session : snapshotSessions()) {
        if (!session)
            continue;
        session->setAudioSuppressed(suppressed);
        if (!guard || ended())
            return;
    }
    emit audioChanged();
}

void Activities::setAudioMuted(bool muted) {
    if (m_current)
        m_current->setAudioMuted(muted);
}

void Activities::minimize() {
    if (m_current)
        m_current->minimize();
    setView(View::Call);
}

void Activities::setView(View view) {
    if (std::exchange(m_view, view) == view)
        return;
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (view == View::Picker || view == View::Activity)
        prepareCefActivities();
#endif
    emit viewChanged();
}

void Activities::configureRuntime(const QString& directory, bool allowUnsigned) {
    m_runtimeDirectory = directory;
    m_allowUnsigned = allowUnsigned;
    for (const auto& session : snapshotSessions())
        if (session)
            session->configureRuntime(directory, allowUnsigned);
}

void Activities::replaceAvailability(const std::vector<handlers::ActivityUpdateFrame>& entries) {
    m_catalog->replace_availability(entries);
}

void Activities::updateAvailability(const handlers::ActivityUpdateFrame& entry) {
    const QPointer<Activities> guard(this);
    for (const auto& popup : m_catalog->update_availability(entry)) {
        if (!guard || ended())
            return;
        QVariantList marks;
        for (const auto& mark : popup.marks)
            marks.append(QVariantMap{{"label", text(mark.label)},
                                     {"color", text(mark.color)},
                                     {"sides", static_cast<int>(mark.sides)},
                                     {"dimmed", mark.dimmed}});
        emit participantPopup(static_cast<int>(entry.server_id.value),
                              static_cast<int>(entry.channel_id.value),
                              text(popup.activity),
                              static_cast<int>(popup.actor.value),
                              marks,
                              popup.duration_ms);
    }
}

void Activities::end() {
    if (m_stopping || !m_catalog || m_catalog->phase() == Phase::Ended)
        return;
    const QPointer<Activities> guard(this);
    m_stopping = true;
    ++m_callSerial;
    disconnect(m_callState);
    m_call.clear();
    for (const auto& connection : std::as_const(m_videoDestroyed)) disconnect(connection);
    m_videoDestroyed.clear();
    m_videoOwners.clear();

    const auto oldSessions = std::exchange(m_sessions, {});
    QList<QPointer<ActivitySession>> retiring;
    retiring.reserve(oldSessions.size());
    for (auto* session : oldSessions) retiring.append(session);
    m_current.clear();
    if (!retiring.isEmpty())
        showSessions();

    for (const auto& session : retiring) {
        if (!session)
            continue;
        session->end();
        if (session)
            session->deleteLater();
    }
    if (!guard)
        return;

    setView(View::Call);
    m_catalog->end();
    if (!retiring.isEmpty())
        emit sessionsChanged();
    if (!guard)
        return;
    emit videoSurfaceRequestedChanged();
}

bool Activities::ended() const { return m_stopping || !m_catalog || m_catalog->phase() == Phase::Ended; }

bool Activities::supported() const {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return false;
#elif defined(Q_OS_WASM)
    return !QStringLiteral(DRISCORD_WEB_ACTIVITY_ORIGINS).isEmpty();
#else
    return true;
#endif
}

bool Activities::available() const { return supported() && m_call && m_call->connected() && !ended(); }
bool Activities::pending() const { return m_catalog->phase() == Phase::Listing; }
bool Activities::joined() const {
    return std::ranges::any_of(m_sessions, [](auto* session) { return session->joined(); });
}
bool Activities::connected() const { return m_current && m_current->connected(); }
bool Activities::autoListen() const { return m_autoListen; }
bool Activities::audioAvailable() const { return m_current && m_current->audioAvailable(); }
bool Activities::audioListening() const { return m_current && m_current->audioListening(); }
bool Activities::audioEnabled() const { return m_current && m_current->audioEnabled(); }
bool Activities::audioMuted() const { return m_current && m_current->audioMuted(); }
bool Activities::audioSuppressed() const { return m_audioSuppressed; }
int Activities::audioServerId() const { return m_call ? m_call->qmlServerId() : 0; }
int Activities::audioChannelId() const { return m_call ? m_call->qmlChannelId() : 0; }
QVariantMap Activities::media() const { return m_current ? m_current->media() : QVariantMap{}; }
Activities::View Activities::view() const { return m_view; }
QString Activities::error() const { return !m_error.isEmpty() ? m_error : m_current ? m_current->error() : QString{}; }
ActivitySession* Activities::currentSession() const { return m_current; }
bool Activities::videoSurfaceRequested() const { return !m_videoOwners.isEmpty(); }
QQuickItem* Activities::videoItem() const { return m_current ? m_current->videoItem() : nullptr; }
QRectF Activities::videoRect() const { return m_current ? m_current->videoRect() : QRectF{}; }

ActivitySession* Activities::sessionForActivity(const QString& activityId) const {
    if (activityId.isEmpty())
        return nullptr;
    for (auto* session : m_sessions)
        if (session->activityId() == activityId)
            return session;
    return nullptr;
}

QVariantList Activities::sessions() const {
    QVariantList sessions;
    for (auto* session : m_sessions) sessions.append(QVariant::fromValue(session));
    return sessions;
}

RecordModel* Activities::sessionsModel() const { return m_sessionsModel; }

void Activities::showSessions() {
    QVariantList records;
    for (auto* session : std::as_const(m_sessions))
        records.append(QVariantMap{{QStringLiteral("id"), session->appId()},
                                   {QStringLiteral("session"), QVariant::fromValue(session)}});
    m_sessionsModel->setRecords(records);
}

QVariantList Activities::apps() const {
    QVariantList apps;
    for (const auto& app : m_catalog->apps()) {
        const auto appId = text(app.app_id);
        const auto* running = m_catalog->availability(m_catalog->server(), m_catalog->channel(), app.app_id);
        apps.append(QVariantMap{
            {QStringLiteral("appId"), appId},
            {QStringLiteral("name"), text(activity::display_name(app.name, app.name_ru, m_api->language() == "ru"))},
            {QStringLiteral("category"), text(app.category.value_or(""))},
            {QStringLiteral("favorite"), m_favorites.contains(appId)},
            {QStringLiteral("iconUrl"), activityIconUrl(text(app.icon_url.value_or("")), QUrl(m_apiOrigin))},
            {QStringLiteral("running"), running != nullptr},
            {QStringLiteral("participantCount"), running ? static_cast<int>(running->participant_count) : 0}});
    }
    return apps;
}

QVariantMap Activities::channelActivities() const {
    QVariantMap entries;
    if (!supported())
        return entries;
    const bool russian = m_api->language() == "ru";
    for (const auto& [place, summaries] : m_catalog->availability()) {
        QVariantList activities;
        for (const auto& summary : summaries) {
            QVariantList participants, mediaUsers;
            for (auto id : summary.participant_user_ids) participants.append(static_cast<qint64>(id.value));
            for (auto id : summary.media_user_ids.value_or(summary.participant_user_ids))
                mediaUsers.append(static_cast<qint64>(id.value));
            activities.append(QVariantMap{
                {QStringLiteral("id"), text(summary.activity_id)},
                {QStringLiteral("activityId"), text(summary.activity_id)},
                {QStringLiteral("appId"), text(summary.app_id)},
                {QStringLiteral("appName"), text(activity::display_name(summary.app_name, summary.name_ru, russian))},
                {QStringLiteral("iconUrl"), activityIconUrl(text(summary.icon_url.value_or("")), QUrl(m_apiOrigin))},
                {QStringLiteral("participantCount"), static_cast<int>(summary.participant_count)},
                {QStringLiteral("participantUserIds"), participants},
                {QStringLiteral("mediaUserIds"), mediaUsers},
                {QStringLiteral("previewTitle"),
                 summary.preview ? text(activity::preview_title(summary, russian)) : QString{}},
                {QStringLiteral("previewVideo"), summary.preview && summary.preview->video.value_or(false)},
                {QStringLiteral("compact"), summary.preview && summary.preview->compact.value_or(false)},
                {QStringLiteral("previewAudio"), summary.preview && summary.preview->audio.value_or(false)},
                {QStringLiteral("previewSubtitle"),
                 summary.preview ? text(summary.preview->subtitle.value_or("")) : QString{}}});
        }
        entries.insert(QStringLiteral("%1:%2").arg(place.first.value).arg(place.second.value), activities);
    }
    return entries;
}
