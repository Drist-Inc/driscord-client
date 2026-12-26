#include "app/MacInviteProtocol.h"
#include "driscord/client_build_config.hpp"

#ifdef Q_OS_MACOS
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>

#include <CoreServices/CoreServices.h>
#endif

std::expected<void, QString> registerMacInviteProtocol() {
#ifdef Q_OS_MACOS
    const auto bundlePath =
        QDir::cleanPath(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("../..")));
    if (!bundlePath.endsWith(QLatin1StringView(".app")) ||
        !QFileInfo(QDir(bundlePath).filePath(QStringLiteral("Contents/Info.plist"))).isFile())
        return std::unexpected(QStringLiteral("Driscord URL registration requires a macOS application bundle"));
    const auto encodedPath = QFile::encodeName(bundlePath);
    auto* bundleUrl = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
                                                              reinterpret_cast<const UInt8*>(encodedPath.constData()),
                                                              encodedPath.size(),
                                                              true);
    if (!bundleUrl)
        return std::unexpected(QStringLiteral("Cannot create the Driscord application bundle URL"));
    const auto releaseUrl = qScopeGuard([bundleUrl] { CFRelease(bundleUrl); });
    const auto schemeBytes = QString::fromLatin1(driscord::kInviteScheme).toUtf8();
    const auto bundleBytes = QString::fromLatin1(driscord::kApplicationId).toUtf8();
    auto* scheme = CFStringCreateWithCString(kCFAllocatorDefault, schemeBytes.constData(), kCFStringEncodingUTF8);
    auto* bundleId = CFStringCreateWithCString(kCFAllocatorDefault, bundleBytes.constData(), kCFStringEncodingUTF8);
    if (!scheme || !bundleId) {
        if (scheme)
            CFRelease(scheme);
        if (bundleId)
            CFRelease(bundleId);
        return std::unexpected(QStringLiteral("Cannot create the Driscord URL identity"));
    }
    const auto releaseIdentity = qScopeGuard([scheme, bundleId] {
        CFRelease(scheme);
        CFRelease(bundleId);
    });
    auto* currentHandler = LSCopyDefaultHandlerForURLScheme(scheme);
    const auto releaseHandler = qScopeGuard([currentHandler] {
        if (currentHandler)
            CFRelease(currentHandler);
    });
    if (currentHandler && CFStringCompare(currentHandler, bundleId, kCFCompareCaseInsensitive) != kCFCompareEqualTo)
        return std::unexpected(QStringLiteral("The driscord: URI scheme belongs to another application"));
    const auto registered = LSRegisterURL(bundleUrl, true);
    if (registered != noErr)
        return std::unexpected(QStringLiteral("Cannot register the Driscord bundle: %1").arg(registered));
    const auto associated = LSSetDefaultHandlerForURLScheme(scheme, bundleId);
    if (associated != noErr)
        return std::unexpected(QStringLiteral("Cannot associate Driscord invitation URLs: %1").arg(associated));
    return {};
#else
    return std::unexpected(QStringLiteral("Driscord URL registration requires macOS"));
#endif
}
