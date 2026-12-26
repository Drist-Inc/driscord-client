#pragma once

#include <QRect>
#include <QSize>
#include <QString>

#include <cstddef>
#include <expected>
#include <memory>

inline constexpr std::size_t kCefGpuFrameSlotsPerBrowser = 6;
inline constexpr std::size_t kCefGpuIdleCacheBytes = 32 * 1024 * 1024;

class QQuickWindow;
class QSGTexture;
class CefActivityGpuFrame;
class CefActivityGpuTexture;

class CefActivityGpuFrames final {
public:
    CefActivityGpuFrames();
    ~CefActivityGpuFrames();
#if defined(Q_OS_LINUX)
    std::expected<void, QString> initialize();
#endif
    bool trim();
    std::expected<std::shared_ptr<const CefActivityGpuFrame>, QString>
    copy(void* sharedHandle, const QRect& visibleRect, std::size_t maxFrames = kCefGpuFrameSlotsPerBrowser);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

class CefActivityGpuFrame final {
public:
    ~CefActivityGpuFrame();
    QSize size() const;
    std::expected<std::unique_ptr<CefActivityGpuTexture>, QString> import(QQuickWindow* window) const;

private:
    friend class CefActivityGpuFrames;
    struct Impl;
    explicit CefActivityGpuFrame(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

class CefActivityGpuTexture final {
public:
    ~CefActivityGpuTexture();
    QSGTexture* texture() const;

private:
    friend class CefActivityGpuFrame;
    struct Impl;
    explicit CefActivityGpuTexture(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
