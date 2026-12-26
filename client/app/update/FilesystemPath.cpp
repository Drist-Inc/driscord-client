#include "update/FilesystemPath.h"

std::filesystem::path toFilesystemPath(const QString& path) {
    const QByteArray utf8 = path.toUtf8();
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.constData()), std::size_t(utf8.size())));
}

QString fromFilesystemPath(const std::filesystem::path& path) {
    const auto utf8 = path.generic_u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(utf8.data()), qsizetype(utf8.size()));
}
