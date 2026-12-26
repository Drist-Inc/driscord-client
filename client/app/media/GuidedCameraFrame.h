#pragma once

#include <QImage>
#include <QSize>
#include <QVideoFrame>
#include <cstdint>
#include <memory>
#include <vector>

// Lightweight GPU compositing payload for the QRhi guided-filter fragment shader
// (camera_guided_composite.frag): carries an upright RGBA8888/RGBX8888 foreground frame,
// two separate 256x144 IEEE-754 binary16 R16F planes (a and b, 73,728 bytes each = 147,456 bytes),
// and a <=320px RGBA8 blurred background (230 KB) or pre-fitted RGBA8 image background.
struct GuidedCameraFrame {
    enum class Effect
    {
        Off,
        Blur,
        Image,
    };

    Effect effect = Effect::Off;
    QVideoFrame foreground;
    QSize coeffsSize;
    std::shared_ptr<const std::vector<uint16_t>> coeffsAR16f;
    std::shared_ptr<const std::vector<uint16_t>> coeffsBR16f;
    QImage background;
    uint64_t backgroundSerial = 0;
};
