#pragma once

#include <QByteArray>
#include <QString>

#include <filesystem>
#include <string_view>

std::filesystem::path toFilesystemPath(const QString& path);

QString fromFilesystemPath(const std::filesystem::path& path);
