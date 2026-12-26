#pragma once

#include "app/QmlEnums.h"
#include "media/bench/benchmark.hpp"
#include "media/enums.hpp"
#include "utils/metrics.hpp"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

class QQuickWindow;
class VideoSinks;

class BenchRunner : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(BenchRunner)
    QML_UNCREATABLE("Owned by main")
    Q_PROPERTY(QmlBenchPhase::Value phase READ phase NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString results READ results NOTIFY changed)
    Q_PROPERTY(QString reportPath READ reportPath NOTIFY changed)
    Q_PROPERTY(QString sinkId READ sinkId CONSTANT)

public:
    static inline const QString kSinkId = QStringLiteral("bench");

    explicit BenchRunner(VideoSinks& sinks, QObject* parent = nullptr);
    ~BenchRunner() override;

    [[nodiscard]] bool watch(QQuickWindow& window);
    Q_INVOKABLE void patternUpdated();

    [[nodiscard]] QmlBenchPhase::Value phase() const;
    [[nodiscard]] QString status() const;
    [[nodiscard]] QString results() const;
    [[nodiscard]] QString reportPath() const;
    [[nodiscard]] QString sinkId() const;

Q_SIGNALS:
    void changed();

private:
    void begin(int64_t renderAdapter, int refreshRate);
    void addRow(const driscord::media::BenchRow& row);
    void finish(const std::string& devices);

    VideoSinks& m_sinks;
    std::unique_ptr<driscord::media::MediaBenchmark> m_benchmark;
    struct WindowTiming {
        std::atomic<uint64_t> swaps{0};
        std::atomic<uint64_t> delivered{0};
        std::atomic<uint64_t> changedSwaps{0};
        uint64_t prepared = 0;
        uint64_t swapped = 0;
        std::mutex mutex;
        driscord::media::TimingStats intervals;
        std::optional<utils::MetricsClock::time_point> last;
    };
    std::shared_ptr<WindowTiming> m_windowTiming;
    std::atomic<uint64_t> m_patternUpdates{0};
    driscord::media::BenchPhase m_phase = driscord::media::BenchPhase::Pattern;
    QString m_status;
    QStringList m_csv;
    QStringList m_table;
    QString m_results;
    QString m_reportPath;
};
