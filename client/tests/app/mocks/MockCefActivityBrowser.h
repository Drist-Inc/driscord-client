#pragma once

#include <QColor>
#include <QMetaObject>
#include <QPointer>
#include <QQuickItem>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>
#include <QWindow>

class MockActivitySession;
class MockActivityBridge;
class ActivityAuthorization;
Q_MOC_INCLUDE("mocks/MockActivities.h")
Q_MOC_INCLUDE("activities/authorization/ActivityAuthorization.h")

class MockCefActivityBrowser : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(MockActivitySession* activities READ activities WRITE setActivities NOTIFY activitiesChanged)
    Q_PROPERTY(MockActivityBridge* bridge READ bridge WRITE setBridge NOTIFY bridgeChanged)
    Q_PROPERTY(
        ActivityAuthorization* authorization READ authorization WRITE setAuthorization NOTIFY authorizationChanged)
    Q_PROPERTY(QUrl url READ url NOTIFY urlChanged)
    Q_PROPERTY(bool audioMuted READ audioMuted WRITE setAudioMuted NOTIFY audioMutedChanged)
    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY backgroundColorChanged)
    Q_PROPERTY(QString error READ error WRITE setError NOTIFY errorChanged)
    Q_PROPERTY(bool hasFrame MEMBER m_hasFrame NOTIFY hasFrameChanged)
    Q_PROPERTY(bool fullscreen READ fullscreen WRITE setFullscreen NOTIFY fullscreenChanged)
    Q_PROPERTY(QWindow* videoWindow READ videoWindow WRITE setVideoWindow NOTIFY videoWindowChanged)
    Q_PROPERTY(QSize videoResolution MEMBER videoResolution_ NOTIFY videoProfileChanged)
    Q_PROPERTY(int videoFps MEMBER videoFps_ NOTIFY videoProfileChanged)
    Q_PROPERTY(QVariantList videoClicks READ videoClicks NOTIFY videoClicked)
    Q_PROPERTY(QStringList acceptedRequestIds READ acceptedRequestIds NOTIFY resultsChanged)
    Q_PROPERTY(QStringList rejectedRequestIds READ rejectedRequestIds NOTIFY resultsChanged)
    Q_PROPERTY(QUrl acceptedFile READ acceptedFile NOTIFY resultsChanged)
    Q_PROPERTY(QString pendingRequestId READ pendingRequestId NOTIFY requestChanged)
public:
    explicit MockCefActivityBrowser(QQuickItem* parent = nullptr);
    QSize videoResolution_{960, 540};
    int videoFps_ = 30;

    MockActivitySession* activities() const;
    void setActivities(MockActivitySession* value);
    MockActivityBridge* bridge() const;
    void setBridge(MockActivityBridge* value);
    ActivityAuthorization* authorization() const;
    void setAuthorization(ActivityAuthorization* value);
    QUrl url() const;
    bool audioMuted() const;
    void setAudioMuted(bool value);
    QColor backgroundColor() const;
    void setBackgroundColor(const QColor& value);
    QString error() const;
    void setError(const QString& value);
    bool fullscreen() const;
    void setFullscreen(bool value);
    QWindow* videoWindow() const;
    void setVideoWindow(QWindow* window);
    QVariantList videoClicks() const;
    Q_INVOKABLE void clickVideo(const QPointF& position);
    Q_INVOKABLE void exitFullscreen();

    QStringList acceptedRequestIds() const;
    QStringList rejectedRequestIds() const;
    QUrl acceptedFile() const;
    QString pendingRequestId() const;

    Q_INVOKABLE void requestFileDialog(const QString& requestId,
                                       const QString& title,
                                       const QString& defaultFileName,
                                       const QStringList& nameFilters);
    Q_INVOKABLE void finishFileDialog(const QString& requestId);
    Q_INVOKABLE void acceptFileDialog(const QString& requestId, const QUrl& file);
    Q_INVOKABLE void rejectFileDialog(const QString& requestId);
    Q_INVOKABLE QUrl textFileFixture() const;

signals:
    void activitiesChanged();
    void bridgeChanged();
    void authorizationChanged();
    void urlChanged();
    void audioMutedChanged();
    void backgroundColorChanged();
    void errorChanged();
    void hasFrameChanged();
    void fullscreenChanged();
    void videoWindowChanged();
    void videoProfileChanged();
    void videoClicked();
    void fileDialogRequested(const QString& requestId,
                             const QString& title,
                             const QString& defaultFileName,
                             const QStringList& nameFilters);
    void fileDialogFinished(const QString& requestId);
    void rejectRequested(const QString& requestId);
    void requestChanged();
    void resultsChanged();

private:
    QPointer<MockActivitySession> m_activities;
    MockActivityBridge* m_bridge = nullptr;
    QPointer<ActivityAuthorization> m_authorization;
    QMetaObject::Connection m_activitiesUrlConnection;
    QMetaObject::Connection m_activitiesDestroyedConnection;
    QMetaObject::Connection m_authorizationUrlConnection;
    QMetaObject::Connection m_authorizationDestroyedConnection;
    bool m_audioMuted = true;
    QColor m_backgroundColor;
    QString m_error;
    bool m_hasFrame = false;
    bool m_fullscreen = false;
    QPointer<QWindow> m_videoWindow;
    QVariantList m_videoClicks;
    QStringList m_acceptedRequestIds;
    QStringList m_rejectedRequestIds;
    QUrl m_acceptedFile;
    QString m_pendingRequestId;
    QTemporaryDir m_fixtureDirectory;
};
