#pragma once

#include <QString>
#include <expected>

enum class LogArchiveError
{
    NoLogs,
    Unreadable,
    TooLarge,
    WriteFailed,
};

std::expected<void, LogArchiveError> writeLogArchive(const QString& directory, const QString& destination);
std::expected<void, LogArchiveError> saveLogArchive(const QString& archive, const QString& destination);
