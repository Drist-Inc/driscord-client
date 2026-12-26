#include <dseg/compositor.hpp>
#include <dseg/segmenter.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <emscripten/emscripten.h>
#include <memory>
#include <new>
#include <span>
#include <vector>

namespace {
    using dseg::Compositor;
    using dseg::RgbaView;
    using dseg::Segmenter;

    constexpr size_t kMaxAllocBytes = 32u * 1024u * 1024u;
    constexpr int kMaskW = Segmenter::kMaskWidth;
    constexpr int kMaskH = Segmenter::kMaskHeight;
    constexpr size_t kMaskPixels = Segmenter::kMaskPixels;
    constexpr int kMaxBlurDim = 320;

    struct Processor {
        std::unique_ptr<Segmenter> segmenter;
        Compositor compositor;
        std::array<uint8_t, kMaskPixels * 4> input_rgba{};
        std::array<uint8_t, kMaskPixels * 4> mask_alpha_rgba{};
        std::array<float, kMaskPixels> last_refined_mask{};
        std::vector<uint8_t> blur_in_rgba;
        bool has_mask = false;
    };
} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE int driscord_cam_mask_width() { return kMaskW; }

EMSCRIPTEN_KEEPALIVE int driscord_cam_mask_height() { return kMaskH; }

EMSCRIPTEN_KEEPALIVE void* driscord_cam_alloc(uint32_t bytes) {
    if (bytes == 0 || bytes > kMaxAllocBytes)
        return nullptr;
    return std::malloc(bytes);
}

EMSCRIPTEN_KEEPALIVE void driscord_cam_free(void* ptr) { std::free(ptr); }

EMSCRIPTEN_KEEPALIVE Processor* driscord_cam_create(const uint8_t* model_ptr, uint32_t model_bytes) {
    if (!model_ptr || model_bytes == 0 || model_bytes > kMaxAllocBytes)
        return nullptr;
    const auto bytes = std::as_bytes(std::span<const uint8_t>(model_ptr, model_bytes));
    auto seg = Segmenter::create(bytes);
    if (!seg)
        return nullptr;
    auto* processor = new (std::nothrow) Processor();
    if (!processor)
        return nullptr;
    processor->segmenter = std::move(*seg);
    return processor;
}

EMSCRIPTEN_KEEPALIVE void driscord_cam_destroy(Processor* processor) { delete processor; }

EMSCRIPTEN_KEEPALIVE void driscord_cam_reset(Processor* processor) {
    if (!processor)
        return;
    processor->compositor.reset();
    processor->has_mask = false;
}

EMSCRIPTEN_KEEPALIVE uint8_t* driscord_cam_input_ptr(Processor* processor) {
    return processor ? processor->input_rgba.data() : nullptr;
}

EMSCRIPTEN_KEEPALIVE uint8_t* driscord_cam_mask_alpha_ptr(Processor* processor) {
    return processor ? processor->mask_alpha_rgba.data() : nullptr;
}

EMSCRIPTEN_KEEPALIVE int driscord_cam_process_mask(Processor* processor, int is_replace) {
    if (!processor || !processor->segmenter)
        return 0;
    auto raw = processor->segmenter->process(processor->input_rgba, kMaskW, kMaskH, kMaskW * 4);
    if (!raw)
        return 0;
    const RgbaView guide{processor->input_rgba, kMaskW, kMaskH, kMaskW * 4};
    auto refined = processor->compositor.refine_mask(guide, *raw, is_replace != 0);
    if (!refined)
        return 0;
    std::copy(refined->begin(), refined->end(), processor->last_refined_mask.begin());
    processor->has_mask = true;
    uint8_t* dst = processor->mask_alpha_rgba.data();
    for (size_t i = 0; i < kMaskPixels; ++i) {
        const float a = std::clamp(processor->last_refined_mask[i], 0.0F, 1.0F);
        dst[i * 4 + 0] = 0;
        dst[i * 4 + 1] = 0;
        dst[i * 4 + 2] = 0;
        dst[i * 4 + 3] = static_cast<uint8_t>(a * 255.0F + 0.5F);
    }
    return 1;
}

EMSCRIPTEN_KEEPALIVE uint8_t* driscord_cam_blur_in_ptr(Processor* processor, int width, int height) {
    if (!processor || width <= 0 || height <= 0 || width > kMaxBlurDim || height > kMaxBlurDim)
        return nullptr;
    const size_t needed = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    if (processor->blur_in_rgba.size() < needed)
        processor->blur_in_rgba.resize(needed);
    return processor->blur_in_rgba.data();
}

EMSCRIPTEN_KEEPALIVE const uint8_t* driscord_cam_blur_bg(Processor* processor, int width, int height) {
    if (!processor || !processor->has_mask || width <= 0 || height <= 0 || width > kMaxBlurDim || height > kMaxBlurDim)
        return nullptr;
    const size_t needed = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    if (processor->blur_in_rgba.size() < needed)
        return nullptr;
    const RgbaView small{std::span<const uint8_t>(processor->blur_in_rgba.data(), needed), width, height, width * 4};
    auto blurred = processor->compositor.blur_background_rgba(small, processor->last_refined_mask);
    if (!blurred)
        return nullptr;
    return blurred->data();
}

} // extern "C"
