#include "mocks/MockCefActivityBrowser.h"
#include "activities/authorization/ActivityAuthorization.h"
#include "mocks/MockActivities.h"

#include <QDir>
#include <QFile>

MockCefActivityBrowser::MockCefActivityBrowser(QQuickItem* parent)
    : QQuickItem(parent) {
    if (!m_fixtureDirectory.isValid())
        return;
    QFile file(QDir(m_fixtureDirectory.path()).filePath(QStringLiteral("playlist.txt")));
    if (file.open(QIODevice::WriteOnly | QIODevice::Text))
        file.write("temporary text fixture\n");
}

MockActivitySession* MockCefActivityBrowser::activities() const { return m_activities; }
void MockCefActivityBrowser::setActivities(MockActivitySession* value) {
    if (m_activities == value)
        return;
    QObject::disconnect(m_activitiesUrlConnection);
    QObject::disconnect(m_activitiesDestroyedConnection);
    m_activities = value;
    if (value) {
        m_activitiesUrlConnection =
            connect(value, &MockActivitySession::changed, this, &MockCefActivityBrowser::urlChanged);
        m_activitiesDestroyedConnection = connect(value, &QObject::destroyed, this, [this] {
            emit activitiesChanged();
            emit urlChanged();
        });
    }
    emit activitiesChanged();
    emit urlChanged();
}
MockActivityBridge* MockCefActivityBrowser::bridge() const { return m_bridge; }
void MockCefActivityBrowser::setBridge(MockActivityBridge* value) {
    if (m_bridge == value)
        return;
    m_bridge = value;
    emit bridgeChanged();
}
ActivityAuthorization* MockCefActivityBrowser::authorization() const { return m_authorization; }
void MockCefActivityBrowser::setAuthorization(ActivityAuthorization* value) {
    if (m_authorization == value)
        return;
    QObject::disconnect(m_authorizationUrlConnection);
    QObject::disconnect(m_authorizationDestroyedConnection);
    m_authorization = value;
    if (value) {
        m_authorizationUrlConnection =
            connect(value, &ActivityAuthorization::activeChanged, this, &MockCefActivityBrowser::urlChanged);
        m_authorizationDestroyedConnection = connect(value, &QObject::destroyed, this, [this] {
            emit authorizationChanged();
            emit urlChanged();
        });
    }
    emit authorizationChanged();
    emit urlChanged();
}
QUrl MockCefActivityBrowser::url() const {
    if (m_authorization && m_authorization->active())
        return m_authorization->startUrl();
    return m_activities ? m_activities->browserUrl() : QUrl{};
}
bool MockCefActivityBrowser::audioMuted() const { return m_audioMuted; }
void MockCefActivityBrowser::setAudioMuted(bool value) {
    if (m_audioMuted == value)
        return;
    m_audioMuted = value;
    emit audioMutedChanged();
}
QColor MockCefActivityBrowser::backgroundColor() const { return m_backgroundColor; }
void MockCefActivityBrowser::setBackgroundColor(const QColor& value) {
    if (m_backgroundColor == value)
        return;
    m_backgroundColor = value;
    emit backgroundColorChanged();
}
QString MockCefActivityBrowser::error() const { return m_error; }
void MockCefActivityBrowser::setError(const QString& value) {
    if (m_error == value)
        return;
    m_error = value;
    emit errorChanged();
}
bool MockCefActivityBrowser::fullscreen() const { return m_fullscreen; }
void MockCefActivityBrowser::setFullscreen(bool value) {
    if (m_fullscreen == value)
        return;
    m_fullscreen = value;
    emit fullscreenChanged();
}
void MockCefActivityBrowser::exitFullscreen() { setFullscreen(false); }
QWindow* MockCefActivityBrowser::videoWindow() const { return m_videoWindow; }
void MockCefActivityBrowser::setVideoWindow(QWindow* window) {
    if (m_videoWindow == window)
        return;
    m_videoWindow = window;
    emit videoWindowChanged();
}
QVariantList MockCefActivityBrowser::videoClicks() const { return m_videoClicks; }
void MockCefActivityBrowser::clickVideo(const QPointF& position) {
    m_videoClicks.append(position);
    emit videoClicked();
}

QStringList MockCefActivityBrowser::acceptedRequestIds() const { return m_acceptedRequestIds; }
QStringList MockCefActivityBrowser::rejectedRequestIds() const { return m_rejectedRequestIds; }
QUrl MockCefActivityBrowser::acceptedFile() const { return m_acceptedFile; }
QString MockCefActivityBrowser::pendingRequestId() const { return m_pendingRequestId; }

void MockCefActivityBrowser::requestFileDialog(const QString& requestId,
                                               const QString& title,
                                               const QString& defaultFileName,
                                               const QStringList& nameFilters) {
    m_pendingRequestId = requestId;
    emit requestChanged();
    emit fileDialogRequested(requestId, title, defaultFileName, nameFilters);
}

void MockCefActivityBrowser::finishFileDialog(const QString& requestId) {
    if (m_pendingRequestId == requestId) {
        m_pendingRequestId.clear();
        emit requestChanged();
    }
    emit fileDialogFinished(requestId);
}

void MockCefActivityBrowser::acceptFileDialog(const QString& requestId, const QUrl& file) {
    if (m_pendingRequestId != requestId || !file.isLocalFile())
        return;
    m_acceptedRequestIds.append(requestId);
    m_acceptedFile = file;
    m_pendingRequestId.clear();
    emit requestChanged();
    emit resultsChanged();
}

void MockCefActivityBrowser::rejectFileDialog(const QString& requestId) {
    if (m_pendingRequestId != requestId)
        return;
    emit rejectRequested(requestId);
    m_rejectedRequestIds.append(requestId);
    m_pendingRequestId.clear();
    emit requestChanged();
    emit resultsChanged();
}

QUrl MockCefActivityBrowser::textFileFixture() const {
    if (!m_fixtureDirectory.isValid())
        return {};
    return QUrl::fromLocalFile(QDir(m_fixtureDirectory.path()).filePath(QStringLiteral("playlist.txt")));
}
