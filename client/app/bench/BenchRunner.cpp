#include "bench/BenchRunner.h"

#include "app/SystemInfo.h"

#include "driscord/version.hpp"
#include "media/FusedVideoOutput.h"
#include "media/VideoSinks.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QRunnable>
#include <QSGRendererInterface>
#include <QScreen>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>

#include <array>
#include <optional>

namespace {
    using driscord::media::BenchPhase;
    using driscord::media::BenchRow;
    using driscord::media::BenchSide;

    constexpr std::array kTimings{
        std::pair{"stage", &BenchRow::stage},
        std::pair{"queue", &BenchRow::queue},
        std::pair{"delivery_interval", &BenchRow::delivery_intervals},
        std::pair{"delivered_to_encoded", &BenchRow::delivered_to_encoded},
        std::pair{"decode_callback", &BenchRow::decode_callback},
        std::pair{"sink_handoff", &BenchRow::sink_handoff},
        std::pair{"window_interval", &BenchRow::window_intervals},
    };

    QString timingHeader(const QString& prefix) {
        QStringList fields;
        for (const auto* suffix : {"samples", "avg_ms", "p50_ms", "p95_ms", "p99_ms", "max_ms"})
            fields << prefix + QLatin1Char('_') + QLatin1StringView(suffix);
        return fields.join(QLatin1Char(','));
    }

    QStringList timingFields(const driscord::media::TimingStats* stats) {
        if (!stats || !stats->count)
            return {QString(), QString(), QString(), QString(), QString(), QString()};
        return {QString::number(stats->count),
                QString::number(stats->average(), 'f', 3),
                QString::number(stats->percentile(50), 'f', 3),
                QString::number(stats->percentile(95), 'f', 3),
                QString::number(stats->percentile(99), 'f', 3),
                QString::number(stats->max, 'f', 3)};
    }

    QString sideName(BenchSide side) {
        switch (side) {
            case BenchSide::Baseline:
                return QStringLiteral("baseline");
            case BenchSide::Streamer:
                return QStringLiteral("streamer");
            case BenchSide::Viewer:
                return QStringLiteral("viewer");
        }
        qWarning() << "[bench] no side" << static_cast<int>(side);
        return QStringLiteral("?");
    }

    QString percent(const std::optional<int>& value) { return value ? QString::number(*value) : QString(); }

    QString engine(const std::optional<driscord::media::BenchEngines>& engines,
                   int driscord::media::BenchEngines::* field) {
        return engines ? QString::number((*engines).*field) : QString();
    }

    QString quality(const std::optional<double>& value, int digits) {
        return value ? QString::number(*value, 'f', digits) : QString();
    }

    QString csvField(QString value) {
        if (value.contains(QLatin1Char(',')) || value.contains(QLatin1Char('"')) || value.contains(QLatin1Char('\n')) ||
            value.contains(QLatin1Char('\r')))
            return QLatin1Char('"') + value.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
        return value;
    }
} // namespace

BenchRunner::BenchRunner(VideoSinks& sinks, QObject* parent)
    : QObject(parent)
    , m_sinks(sinks)
    , m_windowTiming(std::make_shared<WindowTiming>())
    , m_status(tr("Waiting for the window")) {
    m_csv << QStringLiteral(
        "side,encoder,codec,width,height,target_fps,implementation,gpu_frames,frames,fps,dropped,"
        "rendered_fps,cpu_percent,"
        "stage_ms_avg,stage_ms_p95,bitrate_kbps,gpu_percent,engine_percent,gpu_3d,gpu_encode,gpu_decode,gpu_processing,"
        "gpu_copy,psnr_db,ssim,error,seconds,cpu_raw_percent,cpu_baseline_percent,window_fps,pattern_fps,"
        "captured,queue_dropped,codec_dropped,quality_samples,changed_samples,"
        "pw_received,pw_rate_limited,pw_converted,pw_replaced,pw_consumed,pw_no_slot,pw_upstream_skipped");
    for (const auto& [name, field] : kTimings) {
        (void) field;
        m_csv[0] += QLatin1Char(',') + timingHeader(QString::fromLatin1(name));
    }
    for (const auto* name : {"pw_interval", "pw_conversion", "pw_age", "pw_pts_interval"})
        m_csv[0] += QLatin1Char(',') + timingHeader(QString::fromLatin1(name));
    m_csv[0] += QStringLiteral(",video_delivered,video_changed_swaps,video_changed_fps");
}

BenchRunner::~BenchRunner() { m_benchmark.reset(); }

void BenchRunner::patternUpdated() { ++m_patternUpdates; }

bool BenchRunner::watch(QQuickWindow& window) {
    auto* video = window.findChild<FusedVideoOutput*>();
    if (!video) {
        qCritical() << "[bench] Missing video output";
        return false;
    }
    connect(video, &FusedVideoOutput::videoFrameChanged, this, [timing = m_windowTiming, video] {
        if (video->hasFrame())
            ++timing->delivered;
    });
    connect(
        &window,
        &QQuickWindow::afterSynchronizing,
        video,
        [timing = m_windowTiming, video] { timing->prepared = video->preparedSerial(); },
        Qt::DirectConnection);
    connect(
        &window,
        &QQuickWindow::frameSwapped,
        this,
        [timing = m_windowTiming] {
            ++timing->swaps;
            if (timing->prepared && timing->prepared != timing->swapped) {
                timing->swapped = timing->prepared;
                ++timing->changedSwaps;
            }
            const auto now = utils::MetricsClock::now();
            std::scoped_lock lock(timing->mutex);
            if (timing->last)
                timing->intervals.add(now - *timing->last);
            timing->last = now;
        },
        Qt::DirectConnection);
    const auto report = [this, &window] {
        auto* rhi =
            static_cast<QRhi*>(window.rendererInterface()->getResource(&window, QSGRendererInterface::RhiResource));
        const auto adapter = rhi != nullptr ? VideoSinks::renderAdapter(*rhi) : std::nullopt;
        QMetaObject::invokeMethod(
            this,
            [this, adapter, &window] {
                begin(adapter.value_or(0), window.screen() != nullptr ? qRound(window.screen()->refreshRate()) : 0);
            },
            Qt::QueuedConnection);
    };
    connect(&window, &QQuickWindow::sceneGraphInitialized, this, report, Qt::DirectConnection);
    if (window.rhi() != nullptr)
        window.scheduleRenderJob(QRunnable::create(report), QQuickWindow::BeforeSynchronizingStage);
    return true;
}

void BenchRunner::begin(int64_t renderAdapter, int refreshRate) {
    if (m_benchmark)
        return;
    m_benchmark = std::make_unique<driscord::media::MediaBenchmark>(
        driscord::media::BenchCallbacks{
            .on_phase =
                [this](BenchPhase phase, std::string status) {
                    QMetaObject::invokeMethod(
                        this,
                        [this, phase, status = QString::fromStdString(status)] {
                            m_phase = phase;
                            m_status = status;
                            Q_EMIT changed();
                        },
                        Qt::QueuedConnection);
                },
            .on_frame = [this](driscord::media::VideoFrameView frame) { m_sinks.show(kSinkId, frame); },
            .rendered_frames = [this] { return m_windowTiming->swaps.load(); },
            .video_counts =
                [this] {
                    return driscord::media::BenchVideoCounts{m_windowTiming->delivered.load(),
                                                             m_windowTiming->changedSwaps.load()};
                },
            .pattern_updates = [this] { return m_patternUpdates.load(); },
            .window_intervals =
                [this](bool reset) {
                    std::scoped_lock lock(m_windowTiming->mutex);
                    const auto result = m_windowTiming->intervals;
                    if (reset) {
                        m_windowTiming->intervals = {};
                        m_windowTiming->last.reset();
                    }
                    return result;
                },
            .on_row =
                [this](BenchRow row) {
                    QMetaObject::invokeMethod(this, [this, row] { addRow(row); }, Qt::QueuedConnection);
                },
            .on_finished =
                [this](std::string devices) {
                    QMetaObject::invokeMethod(this, [this, devices] { finish(devices); }, Qt::QueuedConnection);
                },
        },
        renderAdapter,
        refreshRate);
    m_benchmark->start();
}

void BenchRunner::addRow(const BenchRow& row) {
    const double fps = row.seconds > 0 ? row.frames / row.seconds : 0;
    const double rendered = row.seconds > 0 ? row.rendered / row.seconds : 0;
    const auto implementation = QString::fromStdString(row.implementation);
    const auto error = QString::fromStdString(row.error);
    QStringList fields{sideName(row.side),
                       QString::fromStdString(row.encoder),
                       QString::fromStdString(row.codec),
                       QString::number(row.width),
                       QString::number(row.height),
                       QString::number(row.target_fps),
                       csvField(implementation),
                       row.gpu_frames ? QStringLiteral("1") : QStringLiteral("0"),
                       QString::number(row.frames),
                       QString::number(fps, 'f', 1),
                       QString::number(row.dropped),
                       QString::number(rendered, 'f', 1),
                       QString::number(row.cpu_percent, 'f', 0),
                       QString::number(row.stage_ms_avg, 'f', 2),
                       QString::number(row.stage_ms_p95, 'f', 2),
                       QString::number(row.bitrate_kbps, 'f', 0),
                       percent(row.gpu_percent),
                       percent(row.engine_percent),
                       engine(row.engines, &driscord::media::BenchEngines::three_d),
                       engine(row.engines, &driscord::media::BenchEngines::encode),
                       engine(row.engines, &driscord::media::BenchEngines::decode),
                       engine(row.engines, &driscord::media::BenchEngines::processing),
                       engine(row.engines, &driscord::media::BenchEngines::copy),
                       quality(row.psnr, 2),
                       quality(row.ssim, 4),
                       csvField(error),
                       QString::number(row.seconds, 'f', 3),
                       QString::number(row.cpu_raw_percent, 'f', 2),
                       QString::number(row.cpu_baseline_percent, 'f', 2),
                       QString::number(row.seconds > 0 ? row.window_swaps / row.seconds : 0, 'f', 2),
                       QString::number(row.seconds > 0 ? row.pattern_updates / row.seconds : 0, 'f', 2),
                       QString::number(row.captured),
                       QString::number(row.queue_dropped),
                       QString::number(row.codec_dropped),
                       QString::number(row.quality_samples),
                       QString::number(row.changed_samples)};
    if (row.capture) {
        const auto& c = *row.capture;
        fields << QString::number(c.received) << QString::number(c.rate_limited) << QString::number(c.converted)
               << QString::number(c.replaced) << QString::number(c.consumed) << QString::number(c.no_slot)
               << QString::number(c.upstream_skipped);
    } else {
        for (int i = 0; i < 7; ++i) fields << QString();
    }
    for (const auto& [name, field] : kTimings) {
        (void) name;
        fields << timingFields(&(row.*field));
    }
    fields << timingFields(row.capture ? &row.capture->intervals : nullptr)
           << timingFields(row.capture ? &row.capture->conversion : nullptr)
           << timingFields(row.capture ? &row.capture->age : nullptr)
           << timingFields(row.capture ? &row.capture->pts_intervals : nullptr);
    if (row.side == BenchSide::Viewer && row.seconds > 0) {
        fields << QString::number(row.video.delivered) << QString::number(row.video.changed_swaps)
               << QString::number(row.video.changed_swaps / row.seconds, 'f', 2);
    } else {
        fields << QString() << QString() << QString();
    }
    m_csv << fields.join(QLatin1Char(','));
    qInfo().noquote() << "[bench] row:" << m_csv.back();
    const auto engines = row.engines ? QStringLiteral("%1/%2/%3/%4")
                                           .arg(row.engines->three_d)
                                           .arg(row.engines->encode)
                                           .arg(row.engines->decode)
                                           .arg(row.engines->processing)
                                     : QString();
    m_table << QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9 %10 %11")
                   .arg(sideName(row.side), -9)
                   .arg(QString::fromStdString(row.encoder), -9)
                   .arg(row.side == BenchSide::Baseline ? QString()
                                                        : QStringLiteral("%1x%2").arg(row.width).arg(row.height),
                        -10)
                   .arg(QString::fromStdString(row.codec), -5)
                   .arg(row.side == BenchSide::Baseline
                            ? QString()
                            : QStringLiteral("%1/%2").arg(fps, 0, 'f', 1).arg(row.target_fps),
                        9)
                   .arg(QString::number(row.cpu_percent, 'f', 0), 6)
                   .arg(row.side == BenchSide::Baseline
                            ? QString()
                            : QStringLiteral("%1/%2").arg(row.stage_ms_avg, 0, 'f', 1).arg(row.stage_ms_p95, 0, 'f', 1),
                        11)
                   .arg(percent(row.gpu_percent) + QLatin1Char('/') + percent(row.engine_percent), 8)
                   .arg(engines, 13)
                   .arg(quality(row.psnr, 1), 5)
                   .arg(error.isEmpty() ? implementation + (row.gpu_frames ? tr(", GPU frames") : QString())
                                        : tr("error: %1").arg(error));
    m_results = m_table.join(QLatin1Char('\n'));
    Q_EMIT changed();
}

void BenchRunner::finish(const std::string& devices) {
    const QString header =
        QStringLiteral("Driscord %1 | %2 | %3 (%4 threads) | %5 | Qt %6 | %7 | render_loop=%8 | simple_animation=%9")
            .arg(QString::fromLatin1(driscord::kVersion),
                 QSysInfo::prettyProductName(),
                 processorName(),
                 QString::number(QThread::idealThreadCount()),
                 QString::fromStdString(devices),
                 QString::fromLatin1(qVersion()),
                 QGuiApplication::platformName(),
                 QString::fromLocal8Bit(qgetenv("QSG_RENDER_LOOP")).isEmpty()
                     ? QStringLiteral("auto")
                     : QString::fromLocal8Bit(qgetenv("QSG_RENDER_LOOP")),
                 QString::fromLocal8Bit(qgetenv("QSG_USE_SIMPLE_ANIMATION_DRIVER")));
    const QString legend =
        tr("Timing percentiles: 0.25 ms histogram upper bounds; overflow uses the observed maximum. "
           "CSV includes raw CPU, source cadence, queue time and PipeWire receive-to-poll age. "
           "Window swaps are presentation cadence, not verified unique video frames. "
           "Quality samples are collected during warmup. This is local record/replay, not network latency. "
           "CPU: process time, 100 = one core; streamer CPU excludes the baseline test pattern. ms: encode latency "
           "(frame in to encoded frame out) or decode call, average/p95. GPU/eng: NVIDIA load and its encoder or "
           "decoder engine (NVML), %. 3D/enc/dec/vp: this process on each Windows GPU engine (3D, video encode, "
           "video decode, video processing), %. PSNR: decoded picture against the captured one, dB; auto+h264 runs "
           "add the H.264 backup a viewer without AV1 decoding requests.");
    const QString columns = QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9 %10 %11")
                                .arg(tr("side"), -9)
                                .arg(tr("encoder"), -9)
                                .arg(tr("size"), -10)
                                .arg(tr("codec"), -5)
                                .arg(tr("fps"), 9)
                                .arg(tr("CPU"), 6)
                                .arg(tr("ms"), 11)
                                .arg(tr("GPU/eng"), 8)
                                .arg(tr("3D/enc/dec/vp"), 13)
                                .arg(tr("PSNR"), 5)
                                .arg(tr("implementation"));
    m_results = header + QLatin1Char('\n') + legend + QStringLiteral("\n\n") + columns + QLatin1Char('\n') +
                m_table.join(QLatin1Char('\n'));
    QDir directory(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    if (!directory.exists())
        directory = QDir::home();
    const QString path =
        directory.filePath(QStringLiteral("driscord-bench-%1-%2.csv")
                               .arg(QString::fromLatin1(driscord::kVersion),
                                    QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(QStringLiteral("# %1\n").arg(header).toUtf8());
        file.write(m_csv.join(QLatin1Char('\n')).toUtf8());
        file.write("\n");
        m_reportPath = QDir::toNativeSeparators(path);
    } else {
        qWarning() << "[bench] cannot write" << path << file.errorString();
    }
    m_phase = BenchPhase::Finished;
    Q_EMIT changed();
}

QmlBenchPhase::Value BenchRunner::phase() const { return QmlBenchPhase::fromCore(m_phase); }

QString BenchRunner::status() const { return m_status; }

QString BenchRunner::results() const { return m_results; }

QString BenchRunner::reportPath() const { return m_reportPath; }

QString BenchRunner::sinkId() const { return kSinkId; }
