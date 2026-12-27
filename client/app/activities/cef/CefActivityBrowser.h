#pragma once

#include <QColor>
#include <QQuickItem>
#include <QStringList>
#include <QUrl>
#include <QWindow>
#include <QtQml/qqmlregistration.h>
#include <memory>

class ActivitySession;
class ActivityBridge;
class ActivityAuthorization;
Q_MOC_INCLUDE("activities/ActivitySession.h")
Q_MOC_INCLUDE("activities/ActivityBridge.h")
Q_MOC_INCLUDE("activities/authorization/ActivityAuthorization.h")

class CefActivityBrowser : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(ActivitySession* activities READ activities WRITE setActivities NOTIFY activitiesChanged)
    Q_PROPERTY(ActivityBridge* bridge READ bridge WRITE setBridge NOTIFY bridgeChanged)
    Q_PROPERTY(
        ActivityAuthorization* authorization READ authorization WRITE setAuthorization NOTIFY authorizationChanged)
    Q_PROPERTY(QUrl url READ url NOTIFY urlChanged)
    Q_PROPERTY(bool audioMuted READ audioMuted WRITE setAudioMuted NOTIFY audioMutedChanged)
    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY backgroundColorChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY hasFrameChanged)
    Q_PROPERTY(bool fullscreen READ fullscreen NOTIFY fullscreenChanged)
    Q_PROPERTY(QWindow* videoWindow READ videoWindow WRITE setVideoWindow NOTIFY videoWindowChanged)
    Q_PROPERTY(QSize videoResolution READ videoResolution WRITE setVideoResolution NOTIFY videoProfileChanged)
    Q_PROPERTY(int videoFps READ videoFps WRITE setVideoFps NOTIFY videoProfileChanged)
public:
    explicit CefActivityBrowser(QQuickItem* parent = nullptr);
    ~CefActivityBrowser() override;
    ActivitySession* activities() const;
    void setActivities(ActivitySession* value);
    ActivityBridge* bridge() const;
    void setBridge(ActivityBridge* value);
    ActivityAuthorization* authorization() const;
    void setAuthorization(ActivityAuthorization* value);
    QUrl url() const;
    bool audioMuted() const;
    void setAudioMuted(bool value);
    QColor backgroundColor() const;
    void setBackgroundColor(const QColor& value);
    QString error() const;
    bool hasFrame() const;
    bool fullscreen() const;
    QWindow* videoWindow() const;
    void setVideoWindow(QWindow* window);
    QSize videoResolution() const;
    void setVideoResolution(const QSize& size);
    int videoFps() const;
    void setVideoFps(int fps);
    Q_INVOKABLE void clickVideo(const QPointF& normalizedPosition);
    Q_INVOKABLE void exitFullscreen();
    Q_INVOKABLE void acceptFileDialog(const QString& requestId, const QUrl& selectedFile);
    Q_INVOKABLE void rejectFileDialog(const QString& requestId);
    Q_INVOKABLE void capturePreview();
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
    void fileDialogRequested(const QString& requestId,
                             const QString& title,
                             const QString& defaultFileName,
                             const QStringList& nameFilters);
    void fileDialogFinished(const QString& requestId);

protected:
    void componentComplete() override;
    void geometryChange(const QRectF& current, const QRectF& previous) override;
    void itemChange(ItemChange change, const ItemChangeData& data) override;
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void hoverMoveEvent(QHoverEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

private:
#if defined(DRISCORD_CEF_LIFECYCLE_TEST)
    friend struct CefActivityBrowserTestPeer;
#endif
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    void synchronize();
};
