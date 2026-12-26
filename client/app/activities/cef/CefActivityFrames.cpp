#include "activities/cef/CefActivityFrames.h"

#if defined(DRISCORD_CEF_ACTIVITIES)
#include "activities/cef/CefActivityGpuFrames.h"
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#endif

#include <QMutexLocker>

#include <utility>

namespace {
#if defined(DRISCORD_CEF_ACTIVITIES)
    struct ImageNode final : QSGSimpleTextureNode {
        quint64 revision = 0;
        std::unique_ptr<CefActivityGpuTexture> gpuTexture;
    };
#endif
} // namespace

std::uint64_t CefActivityFrames::contextGeneration() const {
    QMutexLocker lock(&m_mutex);
    return m_contextGeneration;
}

quint64 CefActivityFrames::revision() const {
    QMutexLocker lock(&m_mutex);
    return m_revision;
}

std::uint64_t CefActivityFrames::resetContext() {
    QMutexLocker lock(&m_mutex);
    m_view = {};
    m_popup = {};
    m_popupRect = {};
#if defined(DRISCORD_CEF_ACTIVITIES)
    m_gpuView.reset();
    m_gpuPopup.reset();
#endif
    ++m_revision;
    ++m_contextGeneration;
    return m_contextGeneration;
}

void CefActivityFrames::setCpuFrame(bool popup, QImage image) {
    QMutexLocker lock(&m_mutex);
#if defined(DRISCORD_CEF_ACTIVITIES)
    (popup ? m_gpuPopup : m_gpuView).reset();
#endif
    (popup ? m_popup : m_view) = std::move(image);
    ++m_revision;
}

#if defined(DRISCORD_CEF_ACTIVITIES)
void CefActivityFrames::setGpuFrame(bool popup, std::shared_ptr<const CefActivityGpuFrame> frame) {
    QMutexLocker lock(&m_mutex);
    (popup ? m_popup : m_view) = {};
    (popup ? m_gpuPopup : m_gpuView) = std::move(frame);
    ++m_revision;
}
#endif

void CefActivityFrames::clearPopup() {
    QMutexLocker lock(&m_mutex);
    m_popup = {};
#if defined(DRISCORD_CEF_ACTIVITIES)
    m_gpuPopup.reset();
#endif
    ++m_revision;
}

void CefActivityFrames::setPopupRect(const QRect& rect) {
    QMutexLocker lock(&m_mutex);
    m_popupRect = rect;
}

CefActivityFrames::Snapshot CefActivityFrames::snapshot() const {
    QMutexLocker lock(&m_mutex);
    Snapshot result{
        .view = m_view,
        .popup = m_popup,
        .popupRect = m_popupRect,
        .revision = m_revision,
        .contextGeneration = m_contextGeneration,
#if defined(DRISCORD_CEF_ACTIVITIES)
        .gpuView = m_gpuView,
        .gpuPopup = m_gpuPopup,
#endif
    };
    return result;
}

QSGNode* CefActivityFrames::updateNode(QSGNode* oldNode,
                                       QQuickWindow* window,
                                       const QRectF& bounds,
                                       const ImportFailedCallback& onImportFailed) const {
#if defined(DRISCORD_CEF_ACTIVITIES)
    auto* node = static_cast<ImageNode*>(oldNode);
    const auto current = snapshot();
    if (current.view.isNull() && !current.gpuView) {
        delete node;
        return nullptr;
    }
    if (!node)
        node = new ImageNode;
    if (node->revision != current.revision) {
        const auto install = [window, &onImportFailed, generation = current.contextGeneration](
                                 ImageNode* target,
                                 const QImage& image,
                                 const std::shared_ptr<const CefActivityGpuFrame>& gpu) {
            std::unique_ptr<CefActivityGpuTexture> lease;
            QSGTexture* texture = nullptr;
            if (!image.isNull()) {
                texture = window->createTextureFromImage(image);
            } else {
                auto imported = gpu->import(window);
                if (!imported) {
                    if (onImportFailed)
                        onImportFailed(generation, imported.error());
                    return false;
                }
                lease = std::move(*imported);
                texture = lease->texture();
            }
            if (target->ownsTexture())
                delete target->texture();
            target->setOwnsTexture(false);
            target->setTexture(texture);
            target->gpuTexture = std::move(lease);
            target->setOwnsTexture(!image.isNull());
            target->setFiltering(QSGTexture::Linear);
            return true;
        };
        if (!install(node, current.view, current.gpuView)) {
            delete node;
            return nullptr;
        }
        while (auto* child = node->firstChild()) {
            node->removeChildNode(child);
            delete child;
        }
        if ((!current.popup.isNull() || current.gpuPopup) && !current.popupRect.isEmpty()) {
            auto* child = new ImageNode;
            if (!install(child, current.popup, current.gpuPopup)) {
                delete child;
                delete node;
                return nullptr;
            }
            child->setRect(QRectF(current.popupRect));
            node->appendChildNode(child);
        }
        node->revision = current.revision;
    }
    node->setRect(bounds);
    return node;
#else
    Q_UNUSED(window);
    Q_UNUSED(bounds);
    Q_UNUSED(onImportFailed);
    return oldNode;
#endif
}
