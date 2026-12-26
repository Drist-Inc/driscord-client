#pragma once

#include <QImage>
#include <QMutex>
#include <QRect>
#include <QRectF>
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>

class QQuickWindow;
class QSGNode;
#if defined(DRISCORD_CEF_ACTIVITIES)
class CefActivityGpuFrame;
#endif

class CefActivityFrames final {
public:
    struct Snapshot {
        QImage view;
        QImage popup;
        QRect popupRect;
        quint64 revision = 0;
        std::uint64_t contextGeneration = 0;
#if defined(DRISCORD_CEF_ACTIVITIES)
        std::shared_ptr<const CefActivityGpuFrame> gpuView;
        std::shared_ptr<const CefActivityGpuFrame> gpuPopup;
#endif
    };

    using ImportFailedCallback = std::function<void(std::uint64_t contextGeneration, const QString& error)>;

    CefActivityFrames() = default;

    std::uint64_t contextGeneration() const;
    quint64 revision() const;

    std::uint64_t resetContext();
    void setCpuFrame(bool popup, QImage image);
#if defined(DRISCORD_CEF_ACTIVITIES)
    void setGpuFrame(bool popup, std::shared_ptr<const CefActivityGpuFrame> frame);
#endif
    void clearPopup();
    void setPopupRect(const QRect& rect);

    Snapshot snapshot() const;

    QSGNode* updateNode(QSGNode* oldNode,
                        QQuickWindow* window,
                        const QRectF& bounds,
                        const ImportFailedCallback& onImportFailed) const;

private:
    mutable QMutex m_mutex;
    QImage m_view;
    QImage m_popup;
    QRect m_popupRect;
    quint64 m_revision = 0;
    std::uint64_t m_contextGeneration = 1;
#if defined(DRISCORD_CEF_ACTIVITIES)
    std::shared_ptr<const CefActivityGpuFrame> m_gpuView;
    std::shared_ptr<const CefActivityGpuFrame> m_gpuPopup;
#endif
};
