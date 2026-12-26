#pragma once

#include <emscripten/val.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace handlers {
    class RestApi;
}

namespace driscord::account {
    class TokenSession;
}

namespace driscord::web {

    class Voice;

    class Chat {
    public:
        Chat(handlers::RestApi& api, account::TokenSession& session, Voice& voice);
        ~Chat();
        Chat(const Chat&) = delete;
        Chat& operator=(const Chat&) = delete;

        void start();
        void stop();
        void selectServer(std::string id);
        void selectChannel(std::string id);
        void older();
        emscripten::val pickSpace(emscripten::val request) const;
        void send(std::string text, bool with_files);
        void action(std::string name, std::string id, std::string value);
        [[nodiscard]] emscripten::val
        reactionPeople(const std::string& id, const std::string& emoji, bool load_missing);
        void mediaRange(std::string id, double start, double end, std::function<void(std::optional<std::string>)> done);
        void attach(std::string key, std::string name, double size);
        bool uploadGif(std::string key, std::string name, double size);
        void leave_call();

    private:
        class Impl;
        handlers::RestApi& api_;
        account::TokenSession& session_;
        Voice& voice_;
        std::unique_ptr<Impl> impl_;
    };

} // namespace driscord::web
