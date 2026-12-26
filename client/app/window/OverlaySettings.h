#pragma once

#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QSize>
#include <QWindow>
#include <QtQml/qqmlregistration.h>
#include <memory>
#include <optional>

class QAbstractNativeEventFilter;

class OverlaySettings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(bool onlySpeaking READ onlySpeaking WRITE setOnlySpeaking NOTIFY onlySpeakingChanged)
    Q_PROPERTY(Corner corner READ corner WRITE setCorner NOTIFY cornerChanged)
    Q_PROPERTY(bool applicationActive READ applicationActive NOTIFY applicationActiveChanged)
    Q_PROPERTY(bool editing READ editing WRITE setEditing NOTIFY editingChanged)
    Q_PROPERTY(QPointF position READ position NOTIFY positionChanged)
    Q_PROPERTY(QSize viewportSize READ viewportSize WRITE setViewportSize NOTIFY viewportSizeChanged)

public:
    enum class Corner
    {
        TopLeft,
        TopRight,
        BottomLeft,
        BottomRight,
    };
    Q_ENUM(Corner)

    explicit OverlaySettings(QObject* parent = nullptr);
    ~OverlaySettings() override;

    bool enabled() const;
    void setEnabled(bool enabled);
    bool onlySpeaking() const;
    void setOnlySpeaking(bool onlySpeaking);
    Corner corner() const;
    void setCorner(Corner corner);
    bool applicationActive() const;
    bool editing() const;
    void setEditing(bool editing);
    QPointF position() const;
    Q_INVOKABLE void setPosition(const QPointF& topLeft, const QRect& bounds, const QSize& size);
    Q_INVOKABLE void resetPosition();
    QSize viewportSize() const;
    void setViewportSize(const QSize& size);
    Q_INVOKABLE bool startMove(QWindow* window, const QPointF& pointer);
    Q_INVOKABLE bool startResize(QWindow* window, Qt::Edges edges, const QPointF& pointer);
    Q_INVOKABLE static QRect workArea(QWindow* window);
    Q_INVOKABLE static void matchScreen(QWindow* window, QWindow* owner);

signals:
    void enabledChanged();
    void onlySpeakingChanged();
    void cornerChanged();
    void applicationActiveChanged();
    void editingChanged();
    void positionChanged();
    void viewportSizeChanged();
    void interactionFinished(QWindow* window);
    void workAreasChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Interaction
    {
        Idle,
        NativeMove,
        NativeResize,
        PointerMove,
        PointerResize
    };
    bool startInteraction(QWindow* window, Qt::Edges edges, const QPointF& pointer);
    void finishInteraction(bool cancel = false);
    void movePointer(const QPointF& position);

    bool m_enabled = false;
    bool m_onlySpeaking = false;
    Corner m_corner = Corner::TopLeft;
    std::optional<QPointF> m_position;
    QSize m_viewportSize;
    bool m_editing = false;
    Interaction m_interaction = Interaction::Idle;
    QPointer<QWindow> m_interactionWindow;
    QMetaObject::Connection m_windowDestroyed;
    Qt::Edges m_resizeEdges;
    QPointF m_pointerOrigin;
    QRect m_windowOrigin;
    QRect m_interactionBounds;
    quint64 m_interactionSerial = 0;
    std::unique_ptr<QAbstractNativeEventFilter> m_nativeEvents;
};
