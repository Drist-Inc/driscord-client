#include "mocks/MockActivities.h"
#include "activities/ActivityBrowserPolicy.h"
#include "media/media_config.hpp"

#include <QVariantMap>

MockActivityBridge::MockActivityBridge(QObject* parent)
    : QObject(parent) {}

void MockActivityBridge::relay(const QString& navigation, const QString& origin, const QString& value) {
    if (navigation.isEmpty())
        return;
    ++m_calls;
    m_lastOrigin = origin;
    m_lastMessage = value;
}

void MockActivityBridge::reset() {
    m_calls = 0;
    m_lastOrigin.clear();
    m_lastMessage.clear();
}
int MockActivityBridge::calls() const { return m_calls; }
QString MockActivityBridge::lastOrigin() const { return m_lastOrigin; }
QString MockActivityBridge::lastMessage() const { return m_lastMessage; }

MockActivitySession::MockActivitySession(MockActivities* owner)
    : QObject(owner)
    , m_owner(owner) {
    connect(owner, &MockActivities::changed, this, &MockActivitySession::changed);
    connect(owner, &MockActivities::viewChanged, this, &MockActivitySession::viewChanged);
    connect(owner, &MockActivities::bridgeChanged, this, &MockActivitySession::bridgeChanged);
    connect(owner, &MockActivities::audioChanged, this, &MockActivitySession::audioChanged);
    connect(owner, &MockActivities::videoItemChanged, this, &MockActivitySession::videoItemChanged);
    connect(this, &MockActivitySession::presentationChanged, this, [this] {
        if (m_localVideo.isEmpty())
            emit videoChanged();
    });
}

QVariantMap MockActivitySession::localVideo() const {
    if (!m_localVideo.isEmpty())
        return m_localVideo;
    if (m_presentation.isEmpty())
        return {};
    auto legacy = m_presentation;
    legacy.insert("sourceId", legacy.value("visualId"));
    legacy.insert("kind", legacy.value("visualKind"));
    return legacy;
}
void MockActivitySession::setLocalVideo(const QVariantMap& value) {
    m_localVideo = value;
    const double width = value.value("width").toDouble(), height = value.value("height").toDouble();
    if (width > 0 && height > 0)
        m_localVideo.insert("aspectRatio", width / height);
    emit videoChanged();
}

bool MockActivitySession::connected() const { return m_owner->connected(); }
bool MockActivitySession::joined() const { return m_owner->joined() && !m_left; }
bool MockActivitySession::audioAvailable() const { return m_owner->audioAvailable(); }
bool MockActivitySession::audioEnabled() const {
    return connected() && m_owner->audioListening() && !audioSuppressed();
}
bool MockActivitySession::audioMuted() const {
    return m_localAudio.value("ready").toBool() ? m_localAudio.value("volume").toDouble() == 0 : m_owner->audioMuted();
}
bool MockActivitySession::audioSuppressed() const { return m_owner->audioSuppressed(); }
int MockActivitySession::audioServerId() const { return m_owner->audioServerId(); }
int MockActivitySession::audioChannelId() const { return m_owner->audioChannelId(); }
MockActivitySession::View MockActivitySession::view() const { return m_view; }
bool MockActivitySession::pictureInPicture() const { return m_view == View::PictureInPicture; }
QString MockActivitySession::presentationLayout() const { return m_presentationLayout; }
QVariantMap MockActivitySession::presentation() const { return m_presentation; }
void MockActivitySession::setPresentation(const QVariantMap& value) {
    m_presentation = value;
    if (value.contains(QStringLiteral("layout")))
        m_presentationLayout = value.value(QStringLiteral("layout")).toString();
    emit presentationChanged();
}
double MockActivitySession::presentationPosition() const {
    return m_presentation.value(QStringLiteral("timeline")).toMap().value(QStringLiteral("position")).toDouble();
}
void MockActivitySession::setPresentationWindow(MockActivityBridge*, QWindow*) {}
bool MockActivitySession::setLocalAudioMuted(const QString& token, bool muted) {
    if (token != m_localAudio.value(QStringLiteral("token")).toString())
        return false;
    m_lastPresentationCommand = {{"kind", "setMuted"}, {"token", token}, {"muted", muted}};
    emit presentationCommand();
    return true;
}
bool MockActivitySession::setLocalAudioVolume(const QString& token, double value) {
    if (token != m_localAudio.value(QStringLiteral("token")).toString())
        return false;
    m_lastPresentationCommand = {{"kind", "setVolume"}, {"token", token}, {"value", value}};
    emit presentationCommand();
    return true;
}
bool MockActivitySession::invokePresentationAction(const QString& token,
                                                   const QString& mediaId,
                                                   const QString& actionId) {
    m_lastPresentationCommand = {{QStringLiteral("token"), token},
                                 {QStringLiteral("mediaId"), mediaId},
                                 {QStringLiteral("kind"), QStringLiteral("action")},
                                 {QStringLiteral("actionId"), actionId}};
    emit presentationCommand();
    return true;
}
bool MockActivitySession::seekPresentation(const QString& token, const QString& mediaId, double position) {
    m_lastPresentationCommand = {{QStringLiteral("token"), token},
                                 {QStringLiteral("mediaId"), mediaId},
                                 {QStringLiteral("kind"), QStringLiteral("seek")},
                                 {QStringLiteral("position"), position}};
    emit presentationCommand();
    return true;
}
bool MockActivitySession::setPresentationVolume(const QString& token,
                                                const QString& mediaId,
                                                double value,
                                                bool muted) {
    m_lastPresentationCommand = {{QStringLiteral("token"), token},
                                 {QStringLiteral("mediaId"), mediaId},
                                 {QStringLiteral("kind"), QStringLiteral("volume")},
                                 {QStringLiteral("value"), value},
                                 {QStringLiteral("muted"), muted}};
    emit presentationCommand();
    return true;
}
void MockActivitySession::setPictureInPicture(bool enabled) {
    if (enabled) {
        if (!joined() || !bridge())
            return;
        m_owner->m_explicitAudio = true;
        emit m_owner->audioChanged();
        setView(View::PictureInPicture);
        if (m_owner->currentSession() == this)
            m_owner->setView(MockActivities::View::Call);
    } else if (pictureInPicture()) {
        setView(View::Call);
    }
}
QString MockActivitySession::appName() const { return m_owner->appName(); }
QString
MockActivitySession::setVideoPresentation(MockActivityBridge*, const QString& mode, int width, int height, int fps) {
    m_lastVideoPresentation = {{"presentation", mode}, {"width", width}, {"height", height}, {"fps", fps}};
    return QStringLiteral("mock-") + mode;
}
QString MockActivitySession::appId() const { return m_owner->currentAppId(); }
QString MockActivitySession::error() const { return m_owner->error(); }
int MockActivitySession::participantCount() const { return m_owner->participantCount(); }
QUrl MockActivitySession::browserUrl() const { return m_owner->browserUrl(); }
MockActivityBridge* MockActivitySession::bridge() const { return m_owner->bridge(); }
ActivityAuthorization* MockActivitySession::authorization() const { return m_owner->authorization(); }
QString MockActivitySession::activityId() const { return m_owner->activityId_; }
QQuickItem* MockActivitySession::videoItem() const { return m_owner->videoItem(); }
QRectF MockActivitySession::videoRect() const { return m_owner->videoRect_; }
bool MockActivitySession::videoSurfaceRequested() const { return m_videoSurfaceRequested; }
void MockActivitySession::setVideoSurfaceRequested(bool requested) {
    if (m_videoSurfaceRequested == requested)
        return;
    m_videoSurfaceRequested = requested;
    emit videoSurfaceRequestedChanged();
    emit changed();
}
void MockActivitySession::open() {
    if (!joined())
        return;
    m_owner->selectSession(this);
    m_owner->setView(MockActivities::View::Activity);
    setView(View::Activity);
}
void MockActivitySession::minimize() {
    if (pictureInPicture())
        return;
    setView(View::Call);
    if (m_owner->currentSession() == this)
        m_owner->setView(MockActivities::View::Call);
}
void MockActivitySession::reset() {
    m_left = false;
    m_presentation.clear();
    m_presentationLayout = QStringLiteral("video");
    m_localAudio.clear();
    m_localVideo.clear();
    emit videoChanged();
    m_lastPresentationCommand.clear();
    emit presentationChanged();
    emit presentationCommand();
    setView(View::Call);
}
void MockActivitySession::leave() {
    if (this == m_owner->m_session.get() && m_owner->currentSession() == this) {
        m_owner->leave();
        return;
    }
    const bool wasCurrent = m_owner->currentSession() == this;
    m_left = true;
    setView(View::Call);
    if (wasCurrent) {
        m_owner->m_currentSession = m_owner->m_session.get();
        m_owner->m_session->setView(View::Call);
        m_owner->setView(MockActivities::View::Call);
    }
    m_owner->refreshSessionsModel();
    emit m_owner->changed();
}
void MockActivitySession::setAudioMuted(bool muted) {
    if (!m_localAudio.isEmpty())
        setLocalAudioMuted(m_localAudio.value("token").toString(), muted);
    else
        m_owner->setAudioMuted(muted);
}
void MockActivitySession::cancelAuthorization(ActivityAuthorization::CancelReason reason) {
    m_owner->cancelAuthorization(reason);
}
void MockActivitySession::setVideoItem(MockActivityBridge* bridge, QQuickItem* item) {
    m_owner->setVideoItem(bridge, item);
}
bool MockActivitySession::allowExternalOpen(const QUrl& url, MockActivityBridge* bridge) const {
    return joined() && (m_view == View::Activity || pictureInPicture()) && bridge == this->bridge() && url.isValid() &&
           url.scheme() == QLatin1StringView("https") && !url.host().isEmpty() && url.userInfo().isEmpty() &&
           !url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@'));
}
void MockActivitySession::browserConsoleMessage(int level, const QString& message, int line, const QString& source) {
    m_owner->browserConsoleMessage(level, message, line, source);
}
void MockActivitySession::browserFailed() { m_owner->browserFailed(); }
void MockActivitySession::setView(View view) {
    if (m_view == view)
        return;
    m_view = view;
    emit viewChanged();
    emit changed();
}

MockActivities::MockActivities(QObject* parent)
    : QObject(parent)
    , m_bridge(std::make_unique<MockActivityBridge>(this))
    , m_session(std::make_unique<MockActivitySession>(this))
    , m_sessionsModel(new RecordModel({"id", "session"}, this)) {
    m_currentSession = m_session.get();
}

QQuickItem* MockActivities::videoItem() const { return m_videoItem; }
void MockActivities::setVideoSurfaceRequested(bool requested) {
    if (videoSurfaceRequested_ == requested)
        return;
    videoSurfaceRequested_ = requested;
    if (!requested) {
        videoRect_ = {};
        emit videoItemChanged();
    }
    emit videoSurfaceRequestedChanged();
}
void MockActivities::setVideoItem(MockActivityBridge* bridge, QQuickItem* item) {
    if (bridge != m_bridge.get())
        return;
    m_videoItem = item;
    videoRect_ = {};
    emit videoItemChanged();
}
void MockActivities::submitVideoRect(MockActivityBridge* bridge, const QString&, qint64, const QRectF& rect) {
    if (!videoSurfaceRequested_ || bridge != m_bridge.get() || !m_videoItem)
        return;
    videoRect_ = rect;
    emit videoItemChanged();
}
void MockActivities::joinForVideoSurface(const QString& appId) {
    if (joined())
        return;
    joinApp(appId, false);
}

int MockActivities::previewInterval() const {
    return (1000 + driscord::media::kRemotePreviewMaxFps - 1) / driscord::media::kRemotePreviewMaxFps;
}
QString MockActivities::previewScript() const {
    using namespace driscord::media;
    return activityPreviewCaptureSource(kRemotePreviewMaxWidth, kRemotePreviewMaxHeight, kRemotePreviewJpegQuality);
}
QString MockActivities::previewNavigation() const { return QStringLiteral("preview-test-navigation"); }
qint64 MockActivities::previewRevision() const { return 0; }
void MockActivities::submitPreview(MockActivityBridge* bridge, const QString&, qint64, const QString& image) {
    if (!previewRequested_ || bridge != m_bridge.get())
        return;
    ++previewFrames_;
    previewImage_ = image;
    emit previewFrameCaptured();
}

bool MockActivities::available() const { return m_state == State::Available || m_state == State::Joined; }
bool MockActivities::pending() const { return false; }
bool MockActivities::joined() const { return m_state == State::Joined || m_state == State::JoinedDisconnected; }
bool MockActivities::connected() const { return m_state == State::Joined; }
bool MockActivities::audioAvailable() const { return m_audioAvailable; }
bool MockActivities::audioEnabled() const {
    return connected() && m_audioAvailable && audioListening() && !m_audioSuppressed;
}
bool MockActivities::audioListening() const { return !m_audioMuted && (m_autoListen || m_explicitAudio); }
bool MockActivities::audioMuted() const { return m_audioMuted; }
bool MockActivities::autoListen() const { return m_autoListen; }
bool MockActivities::audioSuppressed() const { return m_audioSuppressed; }
int MockActivities::audioServerId() const { return 1; }
int MockActivities::audioChannelId() const { return 10; }
QVariantMap MockActivities::media() const {
    return m_audioAvailable ? QVariantMap{{QStringLiteral("id"), activityId_},
                                          {QStringLiteral("title"), m_name},
                                          {QStringLiteral("audio"), true}}
                            : QVariantMap{};
}
MockActivities::View MockActivities::view() const { return m_view; }
QVariantList MockActivities::apps() const { return m_apps; }
QString MockActivities::appName() const { return m_name; }
QString MockActivities::currentAppId() const { return m_appId; }
QVariantList MockActivities::sessions() const {
    QVariantList result;
    if (joined())
        result.push_back(QVariant::fromValue(m_session.get()));
    for (auto* activitySession : m_testSessions) {
        if (activitySession->joined())
            result.push_back(QVariant::fromValue(activitySession));
    }
    return result;
}
void MockActivities::refreshSessionsModel() {
    QVariantList records;
    if (joined())
        records.push_back(QVariantMap{{QStringLiteral("id"), m_appId},
                                      {QStringLiteral("session"), QVariant::fromValue(m_session.get())}});
    for (int i = 0; i < m_testSessions.size(); ++i) {
        auto* activitySession = m_testSessions.at(i);
        if (!activitySession->joined())
            continue;
        records.push_back(QVariantMap{{QStringLiteral("id"), m_appId + QStringLiteral("-test-%1").arg(i)},
                                      {QStringLiteral("session"), QVariant::fromValue(activitySession)}});
    }
    m_sessionsModel->setRecords(records);
}
MockActivitySession* MockActivities::currentSession() const {
    return joined() && m_currentSession && m_currentSession->joined() ? m_currentSession : nullptr;
}
void MockActivities::selectSession(MockActivitySession* activitySession) {
    if (!activitySession || !activitySession->joined() || m_currentSession == activitySession)
        return;
    if (m_currentSession)
        m_currentSession->minimize();
    m_currentSession = activitySession;
    m_currentSession->setView(MockActivitySession::View::Activity);
    setView(View::Activity);
    emit changed();
}
MockActivitySession* MockActivities::sessionForActivity(const QString& activityId) const {
    return joined() && activityId_ == activityId ? m_session.get() : nullptr;
}
QString MockActivities::error() const { return m_error; }
int MockActivities::participantCount() const { return joined() ? 2 : 0; }
QUrl MockActivities::browserUrl() const { return m_url; }
MockActivityBridge* MockActivities::bridge() { return m_bridge.get(); }
ActivityAuthorization* MockActivities::authorization() { return &m_authorization; }
MockActivitySession* MockActivities::createTestSession() {
    if (!joined())
        return nullptr;
    auto* activitySession = new MockActivitySession(this);
    m_testSessions.push_back(activitySession);
    activitySession->setView(MockActivitySession::View::Activity);
    refreshSessionsModel();
    emit changed();
    return activitySession;
}
void MockActivities::cancelAuthorization(ActivityAuthorization::CancelReason reason) {
    emit authorizationCancelled(static_cast<int>(reason));
    m_authorization.cancel(reason);
}
int MockActivities::openCalls() const { return m_openCalls; }
int MockActivities::leaveCalls() const { return m_leaveCalls; }

void MockActivities::setSupported(bool supported) {
    if (m_supported == supported)
        return;
    m_supported = supported;
    emit changed();
}

void MockActivities::setAvailable(bool available) {
    m_state = joined() ? (available ? State::Joined : State::JoinedDisconnected)
                       : (available ? State::Available : State::Unavailable);
    emit changed();
    emit audioChanged();
}

void MockActivities::setAudioAvailable(bool available) {
    if (m_audioAvailable == available)
        return;
    m_audioAvailable = available;
    emit audioChanged();
}

void MockActivities::setAutoListen(bool enabled) {
    if (m_autoListen == enabled)
        return;
    m_autoListen = enabled;
    emit audioChanged();
}

void MockActivities::setAudioMuted(bool muted) {
    if (m_audioMuted == muted)
        return;
    m_audioMuted = muted;
    emit audioChanged();
}

void MockActivities::setAudioSuppressed(bool suppressed) {
    if (m_audioSuppressed == suppressed)
        return;
    m_audioSuppressed = suppressed;
    emit audioChanged();
}

void MockActivities::clearCall() {
    for (const auto& value : sessions()) value.value<MockActivitySession*>()->setPictureInPicture(false);
    m_videoItem.clear();
    videoRect_ = {};
    activityId_.clear();
    m_appId.clear();
    m_url.clear();
    m_audioAvailable = false;
    m_explicitAudio = false;
    m_audioMuted = false;
    m_audioSuppressed = false;
    emit videoItemChanged();
    m_state = State::Unavailable;
    m_currentSession = m_session.get();
    setView(View::Call);
    m_session->setView(MockActivitySession::View::Call);
    refreshSessionsModel();
    emit changed();
    emit audioChanged();
}

void MockActivities::setApps(const QVariantList& apps) {
    m_apps = apps;
    emit changed();
}

void MockActivities::toggleFavorite(const QString& appId) {
    for (auto& item : m_apps) {
        auto app = item.toMap();
        if (app.value(QStringLiteral("appId")).toString() != appId)
            continue;
        app.insert(QStringLiteral("favorite"), !app.value(QStringLiteral("favorite")).toBool());
        item = app;
        emit changed();
        return;
    }
}

void MockActivities::setView(View view) {
    if (m_view == view)
        return;
    m_view = view;
    emit viewChanged();
}

void MockActivities::open() {
    if (!available() && !joined())
        return;
    ++m_openCalls;
    if (joined()) {
        m_explicitAudio = true;
        setView(View::Call);
        m_session->open();
    } else {
        setView(View::Picker);
    }
    emit changed();
    emit audioChanged();
}

void MockActivities::choose(const QString& appId) {
    if (joined() && m_appId == appId) {
        ++m_openCalls;
        setView(View::Call);
        m_session->open();
        return;
    }
    joinApp(appId, true);
}

void MockActivities::present(MockActivitySession* session) {
    if (!session || (session != m_session.get() && !m_testSessions.contains(session)) || !session->joined())
        return;
    session->open();
}

void MockActivities::popOut(MockActivitySession* session) {
    if (!session || (session != m_session.get() && !m_testSessions.contains(session)) || !session->joined())
        return;
    session->setPictureInPicture(true);
    for (const auto& value : sessions()) {
        auto* other = value.value<MockActivitySession*>();
        if (other != session)
            other->setPictureInPicture(false);
    }
}

void MockActivities::showPicker() {
    if (!available())
        return;
    if (currentSession())
        currentSession()->minimize();
    setView(View::Picker);
    emit changed();
}

void MockActivities::joinApp(const QString& appId, bool foreground) {
    if (!available())
        return;
    for (const auto& value : m_apps) {
        const auto app = value.toMap();
        if (app.value(QStringLiteral("appId")).toString() != appId)
            continue;
        if (m_view != View::Picker && !app.value(QStringLiteral("running")).toBool())
            return;
        if (!m_bridge) {
            m_bridge = std::make_unique<MockActivityBridge>(this);
            emit bridgeChanged();
        }
        m_state = State::Joined;
        m_currentSession = m_session.get();
        m_url = QUrl(QStringLiteral("https://activities.example.test/"));
        m_url.setPath(QLatin1Char('/') + appId);
        m_name = app.value(QStringLiteral("name")).toString();
        m_appId = appId;
        activityId_ = app.value(QStringLiteral("activityId"), QStringLiteral("activity-one")).toString();
        m_explicitAudio = foreground;
        setView(View::Call);
        m_session->setView(foreground ? MockActivitySession::View::Activity : MockActivitySession::View::Call);
        if (foreground)
            setView(View::Activity);
        refreshSessionsModel();
        emit changed();
        emit audioChanged();
        return;
    }
}

void MockActivities::minimize() {
    if (currentSession())
        currentSession()->minimize();
    setView(View::Call);
}

void MockActivities::leave() {
    ++m_leaveCalls;
    for (const auto& value : sessions()) value.value<MockActivitySession*>()->setPictureInPicture(false);
    m_explicitAudio = false;
    m_state = available() ? State::Available : State::Unavailable;
    m_videoItem.clear();
    videoRect_ = {};
    activityId_.clear();
    m_appId.clear();
    m_url.clear();
    emit videoItemChanged();
    setView(View::Call);
    m_session->setView(MockActivitySession::View::Call);
    refreshSessionsModel();
    emit changed();
    emit audioChanged();
}

bool MockActivities::acceptNavigation(const QUrl& url, bool mainFrame) {
    return mainFrame ? !m_url.isEmpty() && url == m_url
                     : url.scheme() == QLatin1StringView("http") || url.scheme() == QLatin1StringView("https") ||
                           url == QUrl(QStringLiteral("about:blank"));
}

int MockActivities::fullscreenRequests() const { return m_fullscreenRequests; }
QString MockActivities::lastFullscreenOrigin() const { return m_lastFullscreenOrigin; }

bool MockActivities::allowFullscreen(const QUrl& origin, MockActivityBridge* bridge) {
    ++m_fullscreenRequests;
    m_lastFullscreenOrigin = origin.toString();
    emit fullscreenRequested();
    return joined() && bridge == m_bridge.get() && origin.scheme() == m_url.scheme() && origin.host() == m_url.host() &&
           origin.port() == m_url.port() && origin.userInfo().isEmpty() && !origin.hasQuery() && !origin.hasFragment();
}

bool MockActivities::canUseBrowserCapabilities(MockActivityBridge* bridge) const {
    return joined() && m_view == View::Activity && bridge == m_bridge.get() && !m_url.isEmpty();
}

bool MockActivities::allowExternalOpen(const QUrl& url, MockActivityBridge* bridge) const {
    return canUseBrowserCapabilities(bridge) && url.isValid() && url.scheme() == QLatin1StringView("https") &&
           !url.host().isEmpty() && url.userInfo().isEmpty() &&
           !url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@'));
}

void MockActivities::browserConsoleMessage(int, const QString&, int, const QString&) {}

void MockActivities::browserFailed() {
    m_error = QStringLiteral("The activity page could not be loaded.");
    emit errorChanged();
}

void MockActivities::reset() {
    m_authorization.cancel(ActivityAuthorization::CancelReason::Shutdown);
    m_videoItem.clear();
    videoRect_ = {};
    activityId_.clear();
    m_appId.clear();
    videoSurfaceRequested_ = false;
    emit videoItemChanged();
    emit videoSurfaceRequestedChanged();
    previewFrames_ = 0;
    previewImage_.clear();
    emit previewFrameCaptured();
    previewRequested_ = false;
    emit previewRequestedChanged();
    channelActivities_.clear();
    emit availabilityChanged();
    m_state = State::Unavailable;
    m_currentSession = m_session.get();
    m_supported = true;
    setView(View::Call);
    m_session->reset();
    refreshSessionsModel();
    qDeleteAll(m_testSessions);
    m_testSessions.clear();
    m_apps.clear();
    m_name.clear();
    m_appId.clear();
    m_error.clear();
    m_url.clear();
    m_openCalls = 0;
    m_leaveCalls = 0;
    m_audioAvailable = false;
    m_autoListen = false;
    m_explicitAudio = false;
    m_audioMuted = false;
    m_audioSuppressed = false;
    m_fullscreenRequests = 0;
    m_lastFullscreenOrigin.clear();
    if (!m_bridge) {
        m_bridge = std::make_unique<MockActivityBridge>(this);
        emit bridgeChanged();
    }
    m_bridge->reset();
    emit changed();
    emit audioChanged();
    emit errorChanged();
    emit navigationChanged();
    emit fullscreenRequested();
}

void MockActivities::replaceBridge() {
    m_authorization.cancel(ActivityAuthorization::CancelReason::BridgeChanged);
    for (const auto& value : sessions()) value.value<MockActivitySession*>()->setPictureInPicture(false);
    m_videoItem.clear();
    videoRect_ = {};
    emit videoItemChanged();
    auto* previous = m_bridge.release();
    m_bridge = std::make_unique<MockActivityBridge>(this);
    emit bridgeChanged();
    if (previous)
        previous->deleteLater();
}

void MockActivities::endRemoteActivity() {
    for (const auto& value : sessions()) value.value<MockActivitySession*>()->setPictureInPicture(false);
    m_state = State::Available;
    m_currentSession = m_session.get();
    m_explicitAudio = false;
    m_audioAvailable = false;
    m_videoItem.clear();
    videoRect_ = {};
    activityId_.clear();
    m_url.clear();
    emit videoItemChanged();
    auto* previous = m_bridge.release();
    // The real service drops its bridge before changing the foreground view.
    emit bridgeChanged();
    if (previous)
        previous->deleteLater();
    setView(View::Call);
    m_session->setView(MockActivitySession::View::Call);
    refreshSessionsModel();
    emit changed();
    emit audioChanged();
}
