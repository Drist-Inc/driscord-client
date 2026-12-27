#pragma once

#include <QFile>

#include <optional>
#include <string>

struct PendingCrashReport {
    QString version;
    qint64 startUtcMs;
    qint64 uptimeMs;
    std::string operationId;
    std::string outcome;
};

class CrashSentinel final {
public:
    explicit CrashSentinel(const QString& path);
    ~CrashSentinel();

    static std::optional<PendingCrashReport> takePendingReport(bool apiEnabled);

private:
    QFile m_file;
};
