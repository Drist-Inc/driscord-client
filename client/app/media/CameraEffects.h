#pragma once

#include <QImage>
#include <QObject>
#include <QSize>
#include <QString>
#include <QUrl>
#include <QVideoFrame>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class CameraEffects final : public QObject {
    Q_OBJECT
public:
    enum class GpuEffect
    {
        Off,
        Blur,
        Image,
    };

    // Lightweight GPU compositing payload for QRhi fragment shader (camera_guided_composite.frag):
    // carries the uncomposited foreground frame, 256x144 IEEE-754 RG16F guided filter coefficients
    // (a, b) = 147,456 bytes, and a <=320px blurred background (230 KB) or pre-fitted image.
    struct GpuCompositeFrame {
        GpuEffect effect = GpuEffect::Off;
        QVideoFrame foreground;
        QSize coeffsSize;
        std::shared_ptr<const std::vector<uint16_t>> coeffsRg16f;
        QImage background;
    };

    using Deliver = std::function<void(const QVideoFrame&)>;
    using FrameJob = std::function<void(QVideoFrame, const Deliver&)>;
    using DeliverGpu = std::function<void(const GpuCompositeFrame&)>;
    using GpuPreviewJob = std::function<void(QVideoFrame, const DeliverGpu&)>;

    explicit CameraEffects(QObject* parent = nullptr);
    ~CameraEffects() override;

    [[nodiscard]] QString mode() const;
    void setMode(const QString& mode);
    [[nodiscard]] QUrl image() const;
    void setImage(const QUrl& image);
    [[nodiscard]] bool loading() const;
    [[nodiscard]] QString error() const;
    [[nodiscard]] FrameJob frameJob() const;
    [[nodiscard]] GpuPreviewJob gpuPreviewJob() const;
    void resetTemporalState();

signals:
    void changed();

private:
    void prepare();

    struct State;
    std::shared_ptr<State> m_state;
    QString m_mode = QStringLiteral("off");
    QUrl m_image;
};
