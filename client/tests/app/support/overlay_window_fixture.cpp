#include "window/OverlayWindow.h"

#include <QGuiApplication>
#include <QPainter>
#include <QQuickPaintedItem>
#include <QScreen>
#include <QTimer>

namespace {
    class OverlaySample final : public QQuickPaintedItem {
    public:
        explicit OverlaySample(QQuickWindow& window)
            : QQuickPaintedItem(window.contentItem()) {
            setSize(window.size());
        }

        void paint(QPainter* painter) override {
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(30, 30, 40, 220));
            painter->drawRoundedRect(QRectF(8, 8, 260, 40), 12, 12);
            painter->setPen(Qt::white);
            painter->drawText(QRectF(20, 8, 240, 40), Qt::AlignVCenter, QStringLiteral("Native voice overlay"));
        }
    };
} // namespace

int main(int argc, char** argv) {
    QGuiApplication application(argc, argv);
    QQuickWindow owner;
    owner.setTitle(QStringLiteral("Driscord overlay native fixture"));
    owner.resize(480, 240);
    owner.setColor(QColor(60, 65, 80));
    if (!application.arguments().contains(QStringLiteral("--no-owner")))
        owner.show();

    OverlayWindow overlay;
    overlay.setTitle(QStringLiteral("Driscord overlay layer fixture"));
    overlay.setColor(Qt::transparent);
    overlay.setInteractive(application.arguments().contains(QStringLiteral("--interactive")));
    overlay.setOverlayScreen(owner.screen());
    const auto area = owner.screen()->geometry();
    overlay.setOverlayGeometry(QRect(area.topLeft() + QPoint(50, 60), QSize(300, 120)));
    new OverlaySample(overlay);
    overlay.show();
    if (application.arguments().contains(QStringLiteral("--auto-screen-change"))) {
        QPointer<QScreen> destination;
        for (auto* screen : application.screens()) {
            if (screen != overlay.screen()) {
                destination = screen;
                break;
            }
        }
        if (destination) {
            QTimer::singleShot(1000, &overlay, [&overlay, destination] {
                if (!destination)
                    return;
                // Exercise Qt's automatic screen-change notification path,
                // without calling the overlay's explicit screen helper.
                overlay.setScreen(destination);
                overlay.setOverlayGeometry(QRect(destination->geometry().topLeft() + QPoint(50, 60), QSize(300, 120)));
                qInfo() << "Overlay fixture reassigned to" << destination->name();
            });
        } else {
            qWarning() << "Overlay screen-change check needs a second screen";
        }
    }
    qInfo() << "Overlay native fixture:" << QGuiApplication::platformName()
            << "layer-shell-requested=" << overlay.usesLayerShell() << "geometry=" << overlay.overlayGeometry()
            << "interactive=" << overlay.interactive();
    QTimer::singleShot(60000, &application, &QGuiApplication::quit);
    return application.exec();
}
