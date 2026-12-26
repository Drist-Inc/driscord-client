#pragma once

#include "api/spaces/render/walls.hpp"
#include <emscripten/val.h>

namespace driscord::web {
    // Owns the WASM pixel buffers and the JS objects handed to the DOM.
    class SpaceRender {
    public:
        SpaceRender();
        ~SpaceRender();
        void clear();
        unsigned prepare(const spaces::Scene&,
                         spaces::Facing,
                         int mode,
                         std::span<const spaces::Cell>,
                         std::function<void()> changed);
        void projection(emscripten::val) const;
        emscripten::val pick(emscripten::val request) const;
        void tile(emscripten::val, spaces::Cell) const;
        void object(emscripten::val, const spaces::DrawObject&) const;
        emscripten::val wall(int id) const;

    private:
        struct Frame;
        std::unique_ptr<Frame> frame_;
        std::map<std::string, spaces::render::Pixels, std::less<>> images_;
        std::shared_ptr<int> request_;
        unsigned revision_ = 0;
        emscripten::val decode(std::weak_ptr<int>, std::vector<std::string>, std::function<void()>);
    };
} // namespace driscord::web
