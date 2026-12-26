#pragma once

#include <QQuickWindow>
#ifdef Q_OS_WIN
#include <QTimer>
#endif
#include <QtQml/qqmlregistration.h>

class StreamWindow : public QQuickWindow {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QWindow* transientParent READ transientParent WRITE setTransientParent NOTIFY transientParentChanged)
    Q_PROPERTY(
        bool excludeFromCapture READ excludeFromCapture WRITE setExcludeFromCapture NOTIFY excludeFromCaptureChanged)
    Q_PROPERTY(bool fullscreenVisible READ isVisible WRITE setFullscreenVisible NOTIFY fullscreenVisibleChanged)
    Q_PROPERTY(bool videoPlaying READ videoPlaying WRITE setVideoPlaying NOTIFY videoPlayingChanged)
    Q_PROPERTY(qreal cornerRadius READ cornerRadius WRITE setCornerRadius NOTIFY cornerRadiusChanged)
    Q_PROPERTY(bool activateOnPointer READ activateOnPointer WRITE setActivateOnPointer NOTIFY activateOnPointerChanged)
    Q_PROPERTY(
        qreal contentAspectRatio READ contentAspectRatio WRITE setContentAspectRatio NOTIFY contentAspectRatioChanged)
    Q_PROPERTY(
        int contentHeightInset READ contentHeightInset WRITE setContentHeightInset NOTIFY contentHeightInsetChanged)

public:
    explicit StreamWindow(QWindow* parent = nullptr);
    bool excludeFromCapture() const;
    void setExcludeFromCapture(bool excluded);
    void setFullscreenVisible(bool visible);
    bool videoPlaying() const;
    void setVideoPlaying(bool playing);
    qreal cornerRadius() const;
    void setCornerRadius(qreal radius);
    bool activateOnPointer() const;
    void setActivateOnPointer(bool activate);
    Q_INVOKABLE void setBrowserFullscreen(bool enabled);
    Q_INVOKABLE bool startSystemMove();
    Q_INVOKABLE bool startSystemResize(Qt::Edges edges);
    Q_INVOKABLE void resizeFromEdges(Qt::Edges edges, const QRect& proposed);
    qreal contentAspectRatio() const;
    void setContentAspectRatio(qreal ratio);
    int contentHeightInset() const;
    void setContentHeightInset(int inset);

signals:
    void excludeFromCaptureChanged();
    void fullscreenVisibleChanged();
    void videoPlayingChanged();
    void cornerRadiusChanged();
    void activateOnPointerChanged();
    void contentAspectRatioChanged();
    void contentHeightInsetChanged();
    void dismissed();
    void browserFullscreenExited();

protected:
    bool event(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override;

private:
    void applyCaptureExclusion();
    void applyCornerMask();
    void requestPlaybackFrame();
    void enforceAspectRatio(Qt::Edges edges = Qt::RightEdge, bool fitToScreen = false);
    QSize maximumAspectSize() const;
    void watchAspectScreen(QScreen* screen);
#ifdef Q_OS_WIN
    enum class PointerOperation
    {
        Idle,
        Move,
        Resize
    };
    bool startPointerGeometry(Qt::Edges edges);
    void updatePointerGeometry();
    void stopPointerGeometry();
    QRect constrainNativeBounds(Qt::Edges edges, const QRect& proposed) const;
    QTimer m_pointerTimer;
    PointerOperation m_pointerOperation = PointerOperation::Idle;
    QRect m_pointerBounds;
    QPoint m_pointerPress;
    Qt::Edges m_pointerEdges;
    int m_pointerButton = 0;
#endif
    bool m_excludeFromCapture = false;
    bool m_videoPlaying = false;
    qreal m_cornerRadius = 0;
    bool m_activateOnPointer = true;
    qreal m_contentAspectRatio = 0;
    int m_contentHeightInset = 0;
    bool m_enforcingAspectRatio = false;
    QMetaObject::Connection m_screenConnection;
    QMetaObject::Connection m_availableGeometryConnection;
};
