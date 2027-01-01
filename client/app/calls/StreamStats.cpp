#include "calls/StreamStats.h"
#include "calls/StreamStatsSource.h"
#include <QClipboard>
#include <QCoreApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QStringList>
#include <QVariantMap>
#include <cmath>
#include <optional>
#include <utility>

namespace {
    using driscord::media::ScreenStreamStats;

    QString overlayText(const char* text) { return QCoreApplication::translate("StreamStatsOverlay", text); }

    QString delayText(double ms) {
        return ms >= 0 ? StreamStats::tr("%1 ms").arg(std::lround(ms)) : QStringLiteral("--");
    }

    QString rateText(double perSecond) {
        if (perSecond < 0)
            return QStringLiteral("--");
        return perSecond >= 10 ? QString::number(std::lround(perSecond)) : QString::number(perSecond, 'f', 1);
    }

    QVariantMap point(const ScreenStreamStats::Sample& sample) {
        const auto ms = [](const std::optional<double>& value) { return value.value_or(-1.0); };
        return {
            {QStringLiteral("videoActual"), ms(sample.video.actual_ms)},
            {QStringLiteral("videoTarget"), ms(sample.video.target_ms)},
            {QStringLiteral("audioActual"), ms(sample.audio.actual_ms)},
            {QStringLiteral("audioTarget"), ms(sample.audio.target_ms)},
        };
    }
} // namespace

StreamStats::StreamStats(QObject* parent)
    : QObject(parent) {
    m_timer.setInterval(kRefreshMs);
    connect(&m_timer, &QTimer::timeout, this, &StreamStats::refresh);
}

void StreamStats::setCall(QObject* call) {
    if (m_call == call)
        return;
    disconnect(m_callDestroyed);
    m_source = qobject_cast<StreamStatsSource*>(call);
    if (call && !m_source)
        qWarning() << "[call] no stream stats in" << call;
    m_call = call;
    if (call) {
        m_callDestroyed = connect(call, &QObject::destroyed, this, [this] {
            m_source = nullptr;
            m_timer.stop();
            show({});
        });
    }
    emit callChanged();
    restart();
}

void StreamStats::setKey(const QString& key) {
    if (m_key == key)
        return;
    m_key = key;
    emit keyChanged();
    restart();
}

void StreamStats::setActive(bool active) {
    if (m_active == active)
        return;
    m_active = active;
    emit activeChanged();
    restart();
}

QString StreamStats::delays(double actualMs, double targetMs) const {
    return delayText(actualMs) + QStringLiteral(" / ") + delayText(targetMs);
}

QString StreamStats::rates(double first, double second) const {
    return rateText(first) + QStringLiteral(" / ") + rateText(second);
}

void StreamStats::copyToClipboard() const { copyToClipboard(outgoing()); }

void StreamStats::copyToClipboard(bool outgoing) const {
    if (auto* clipboard = QGuiApplication::clipboard())
        clipboard->setText(textReport(outgoing));
}

QString StreamStats::textReport(bool outgoing) const {
    QStringList lines{outgoing ? overlayText("YOUR STREAM") : overlayText("STREAM"),
                      overlayText("%1 kbps").arg(measuredKbps())};
    const auto row = [&lines](const QString& label, const QString& value) {
        lines.append(label + QStringLiteral(": ") + value);
    };
    const auto present = [](const QString& value) { return value.isEmpty() ? QStringLiteral("--") : value; };
    const auto fixed = [](double value, int decimals) { return QString::number(value, 'f', decimals); };
    if (!outgoing) {
        row(overlayText("V jitter buffer / target"), delays(videoActualDelayMs(), videoTargetDelayMs()));
        row(overlayText("A jitter buffer / target"), delays(audioActualDelayMs(), audioTargetDelayMs()));
        row(overlayText("V loss / drop - s⁻¹"), rates(videoPacketsLostPerSecond(), videoFramesDroppedPerSecond()));
        row(overlayText("A conceal / loss - s⁻¹"),
            rates(audioConcealedSamplesPerSecond(), audioPacketsLostPerSecond()));
        row(overlayText("Received size"), videoResolution());
        row(overlayText("Decoded size"), decodedResolution());
        if (videoBufferOutputFps() >= 0)
            row(overlayText("V buffer out / decode FPS"), rates(videoBufferOutputFps(), videoFramesDecodedPerSecond()));
        else
            row(overlayText("V receive / decode FPS"),
                rates(videoFramesReceivedPerSecond(), videoFramesDecodedPerSecond()));
        row(overlayText("V keyframes - s⁻¹"),
            videoFramesDecodedPerSecond() >= 0 ? fixed(videoKeyFramesPerSecond(), 1) : QStringLiteral("--"));
        row(overlayText("Local decoder"), present(videoDecoder()));
        row(overlayText("Decode time"),
            decodeMs() >= 0 ? overlayText("%1 ms/frame").arg(fixed(decodeMs(), 2)) : QStringLiteral("--"));
    }
    row(overlayText("V / A packets - s⁻¹"), rates(videoPacketsPerSecond(), audioPacketsPerSecond()));
    row(overlayText("Codec"), present(videoCodec()));
    if (outgoing) {
        row(overlayText("Encoder"), present(videoEncoder()));
        row(overlayText("Encoding"),
            videoEncoder().isEmpty() ? QStringLiteral("--")
            : hardwareEncoder()      ? overlayText("GPU (hardware)")
                                     : overlayText("CPU (software)"));
        row(overlayText("Capture / FPS"), sourceResolution() + QStringLiteral(" / ") + fixed(sourceFps(), 1));
        row(overlayText("Encoded size / FPS"), videoResolution() + QStringLiteral(" / ") + fixed(videoFps(), 1));
        row(overlayText("Limitation"), videoSending() ? videoLimitation() : overlayText("No video frames sent"));
        row(overlayText("Encoded / sent - s⁻¹"), rates(framesEncodedPerSecond(), framesSentPerSecond()));
        row(overlayText("Encoding time"), overlayText("%1 ms/frame").arg(fixed(encodeMs(), 2)));
        row(overlayText("Target bitrate"), overlayText("%1 kbps").arg(fixed(targetKbps(), 0)));
    }
    return lines.join(QLatin1Char('\n'));
}

void StreamStats::restart() {
    if (m_active && m_call && m_source) {
        refresh();
        if (!m_timer.isActive())
            m_timer.start();
    } else {
        m_timer.stop();
        show({});
    }
}

void StreamStats::refresh() {
    if (!m_call || !m_source) {
        m_source = nullptr;
        m_timer.stop();
        show({});
        return;
    }
    show(m_source->screenStats(m_key));
}

void StreamStats::show(ScreenStreamStats stats) {
    if (stats == m_stats)
        return;
    if (stats.history != m_stats.history) {
        m_history.clear();
        m_history.reserve(static_cast<qsizetype>(stats.history.size()));
        for (const auto& sample : stats.history) m_history.append(point(sample));
    }
    m_stats = std::move(stats);
    emit changed();
}

QObject* StreamStats::call() const { return m_call; }

QString StreamStats::key() const { return m_key; }

bool StreamStats::active() const { return m_active; }

int StreamStats::historyLength() const { return static_cast<int>(driscord::media::ScreenStreamStats::kHistory); }

int StreamStats::measuredKbps() const { return m_stats.measured_kbps; }

double StreamStats::videoActualDelayMs() const { return m_stats.video.delays.actual_ms.value_or(-1.0); }

double StreamStats::videoTargetDelayMs() const { return m_stats.video.delays.target_ms.value_or(-1.0); }

double StreamStats::audioActualDelayMs() const { return m_stats.audio.delays.actual_ms.value_or(-1.0); }

double StreamStats::audioTargetDelayMs() const { return m_stats.audio.delays.target_ms.value_or(-1.0); }

double StreamStats::videoPacketsPerSecond() const { return m_stats.video.packets_per_second; }

double StreamStats::videoPacketsLostPerSecond() const { return m_stats.video.packets_lost_per_second; }

double StreamStats::videoFramesDecodedPerSecond() const {
    return m_stats.video.frames_decoded_per_second.value_or(-1.0);
}

double StreamStats::videoFramesReceivedPerSecond() const {
    return m_stats.video.frames_received_per_second.value_or(-1.0);
}

double StreamStats::videoBufferOutputFps() const { return m_stats.video.buffer_output_fps.value_or(-1.0); }

double StreamStats::decodeMs() const { return m_stats.video.decode_ms.value_or(-1.0); }

double StreamStats::videoFramesDroppedPerSecond() const { return m_stats.video.frames_dropped_per_second; }

double StreamStats::videoKeyFramesPerSecond() const { return m_stats.video.key_frames_per_second; }

double StreamStats::audioPacketsPerSecond() const { return m_stats.audio.packets_per_second; }

double StreamStats::audioPacketsLostPerSecond() const { return m_stats.audio.packets_lost_per_second; }

double StreamStats::audioConcealedSamplesPerSecond() const { return m_stats.audio.concealed_samples_per_second; }

QString StreamStats::videoDecoder() const {
    if (m_stats.video.decoder.empty())
        return {};
    const auto name = QString::fromStdString(m_stats.video.decoder);
    return m_stats.video.decoder_hardware ? tr("%1 (hardware)").arg(name) : tr("%1 (software)").arg(name);
}

QVariantList StreamStats::history() const { return m_history; }

bool StreamStats::outgoing() const { return m_stats.outgoing; }
QString StreamStats::videoCodec() const { return QString::fromStdString(m_stats.video.codec); }
QString StreamStats::videoEncoder() const { return QString::fromStdString(m_stats.video.encoder); }
bool StreamStats::hardwareEncoder() const { return m_stats.video.encoder_hardware; }
QString StreamStats::videoResolution() const {
    return m_stats.video.width && m_stats.video.height
               ? QStringLiteral("%1 × %2").arg(m_stats.video.width).arg(m_stats.video.height)
               : QStringLiteral("--");
}
double StreamStats::videoFps() const { return m_stats.video.fps; }
QString StreamStats::decodedResolution() const {
    return m_stats.video.decoded_width && m_stats.video.decoded_height
               ? QStringLiteral("%1 × %2").arg(m_stats.video.decoded_width).arg(m_stats.video.decoded_height)
               : QStringLiteral("--");
}
QString StreamStats::sourceResolution() const {
    return m_stats.video.source_width && m_stats.video.source_height
               ? QStringLiteral("%1 × %2").arg(m_stats.video.source_width).arg(m_stats.video.source_height)
               : QStringLiteral("--");
}
double StreamStats::sourceFps() const { return m_stats.video.source_fps; }
bool StreamStats::videoSending() const { return m_stats.video.transmitting; }
QString StreamStats::videoLimitation() const {
    using driscord::media::QualityLimitation;
    switch (m_stats.video.limitation) {
        case QualityLimitation::None:
            return tr("None");
        case QualityLimitation::Cpu:
            return tr("CPU");
        case QualityLimitation::Bandwidth:
            return tr("Bandwidth");
        case QualityLimitation::Other:
            return tr("Other");
    }
    return {};
}
double StreamStats::framesEncodedPerSecond() const { return m_stats.video.frames_encoded_per_second; }
double StreamStats::framesSentPerSecond() const { return m_stats.video.frames_sent_per_second; }
double StreamStats::encodeMs() const { return m_stats.video.encode_ms; }
double StreamStats::targetKbps() const { return m_stats.video.target_kbps; }
