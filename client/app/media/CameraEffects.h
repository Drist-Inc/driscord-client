#pragma once

#include "media/GuidedCameraFrame.h"
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVideoFrame>
#include <functional>
#include <memory>

class CameraEffects final : public QObject {
    Q_OBJECT
public:
    using GpuEffect = GuidedCameraFrame::Effect;
    using GpuCompositeFrame = GuidedCameraFrame;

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
#if defined(QT_TESTLIB_LIB)
    [[nodiscard]] int inferenceCount() const;
#endif

signals:
    void changed();

private:
    void prepare();

    struct State;
    std::shared_ptr<State> m_state;
    QString m_mode = QStringLiteral("off");
    QUrl m_image;
};
