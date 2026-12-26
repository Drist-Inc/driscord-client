#include "voice.hpp"
#include "bridge.hpp"
#include "media/media_config.hpp"
#include <algorithm>
#include <charconv>
#include <emscripten/bind.h>
#include <emscripten/emscripten.h>
#include <functional>
#include <map>
#include <utility>

namespace driscord::web {
    namespace {
        using Clock = call::Reconnect::Clock;
        using emscripten::val;
        unsigned next_handle = 0;
        std::map<unsigned, std::function<void(unsigned, val)>> receivers;

        void voice_event(unsigned handle, unsigned generation, val update) {
            const auto found = receivers.find(handle);
            if (found != receivers.end())
                found->second(generation, std::move(update));
        }

        std::optional<std::int64_t> id(const std::string& value) {
            if (value.empty() || value.front() < '1' || value.front() > '9')
                return std::nullopt;

            std::int64_t result = 0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
            if (error != std::errc{} || end != value.data() + value.size() || result <= 0)
                return std::nullopt;
            return result;
        }

        val command(const char* name) {
            auto result = val::object();
            result.set("name", name);
            return result;
        }

        std::string string_field(const val& object, const char* name) {
            const auto value = object[name];
            return value.typeOf().as<std::string>() == "string" ? value.as<std::string>() : std::string{};
        }
    } // namespace

    Voice::Voice(handlers::RestApi& api, account::TokenSession& session)
        : api_(api)
        , session_(session)
        , handle_(++next_handle) {
        receivers.emplace(handle_, [this](unsigned generation, val update) { receive(generation, update); });
    }

    Voice::~Voice() {
        alive_.reset();
        leave();
        receivers.erase(handle_);
    }

    void Voice::join(std::string server, std::string channel, std::string space, int room) {
        const auto server_id = id(server);
        const auto channel_id = id(channel);
        if (!server_id || !channel_id || !session_.signed_in()) {
            emit("error", val("Sign in and select a voice channel first."));
            return;
        }
        std::optional<handlers::SpaceRoomToken> target;
        if (!space.empty() || room != 0) {
            const auto space_id = id(space);
            if (!space_id || room <= 0)
                return;
            target = handlers::SpaceRoomToken{handlers::ServerId{*server_id}, handlers::ChannelId{*space_id}, room};
        }
        if (!private_call_ && target == space_room_ && reconnect_ &&
            !std::holds_alternative<call::Ended>(reconnect_->phase()) && server_.value == *server_id &&
            channel_.value == *channel_id)
            return;

        leave();
        private_call_.reset();
        space_room_ = target;
        server_ = handlers::ServerId{*server_id};
        channel_ = handlers::ChannelId{*channel_id};
        begin();
    }

    void Voice::join_private(const handlers::PrivateCall& call) {
        leave();
        space_room_.reset();
        private_call_ = handlers::ConversationCallToken{call.conversation_id, call.id};
        begin();
    }

    void Voice::leave_private() {
        if (private_call_)
            leave();
    }

    void Voice::begin() {
        last_error_.clear();
        reconnect_ = std::make_unique<call::Reconnect>(
            call::CallDelays{
                .resume_timeout = 2 * client_config::kRequestTimeout + client_config::kNetworkSettle,
            },
            call::CallJitter{},
            call::Reconnect::Ports{
                .token = [this](std::uint64_t request, api::Freshness freshness) { token(request, freshness); },
                .connect = [this](const handlers::LiveKitToken& access) { connect(access); },
                .resume =
                    [this] {
                        if (transport_ == Transport::Connected)
                            reconnect_->connected();
                        else if (transport_ == Transport::Off)
                            reconnect_->rejoin_requested(Clock::now());
                    },
                .disconnect = [this] { disconnect(); },
                .wake = [this](auto timer, auto serial, auto at) { wake(timer, serial, at); },
                .end = [this](call::EndReason reason) { ended(reason); },
                .changed = [this](const call::Phase& phase) { changed(phase); },
            });
        reconnect_->join(Clock::now());
    }

    void Voice::leave() {
        ++call_;
        if (reconnect_)
            reconnect_->leave();
    }

    void Voice::token(std::uint64_t request, api::Freshness freshness) {
        disconnect();
        const auto current = call_;
        auto ready = [this, alive = std::weak_ptr(alive_), current, request](bool ok) {
            if (alive.expired() || current != call_)
                return;
            if (!ok) {
                reconnect_->token(request, std::nullopt, Clock::now());
                return;
            }
            auto received = [this, alive, current, request](auto result) {
                if (alive.expired() || current != call_)
                    return;
                reconnect_->token(request, result ? std::optional(std::move(*result)) : std::nullopt, Clock::now());
            };
            if (private_call_)
                api_.conversation_call_token(*private_call_, std::move(received));
            else if (space_room_)
                api_.space_room_token(*space_room_, std::move(received));
            else
                api_.livekit_token({server_, channel_}, std::move(received));
        };
        switch (freshness) {
            case api::Freshness::Fresh:
                session_.fresh(std::move(ready), api::WallClock::now());
                return;
            case api::Freshness::Renewed:
                session_.refresh(std::move(ready));
                return;
        }
    }

    void Voice::connect(const handlers::LiveKitToken& access) {
        ++generation_;
        transport_ = Transport::Joining;
        auto request = command("join");
        auto token = val::object();
        token.set("url", access.url);
        token.set("token", access.token);
        request.set("access", token);
        auto options = val::object();
        options.set("autoSubscribe", false);
        options.set("adaptiveStream", false);
        // The adapter retains the requested mode even while the old room is gone.
        // The publication itself is always absent at this point, even when unmuted.
        const auto snapshot = val::global("driscordMedia").call<val>("snapshot");
        const auto mode = string_field(snapshot, "voiceMode");
        options.set("voiceMode", mode);
        options.set("microphone", mode == "active");
        options.set("microphoneSampleRate", media::kSampleRateHz);
        auto local_preview = val::object();
        local_preview.set("width", media::kLocalPreviewMaxWidth);
        local_preview.set("height", media::kLocalPreviewMaxHeight);
        options.set("localScreenPreviewLimits", local_preview);
        auto preview = val::object();
        preview.set("width", media::kRemotePreviewMaxWidth);
        preview.set("height", media::kRemotePreviewMaxHeight);
        preview.set("fps", media::kRemotePreviewMaxFps);
        preview.set(
            "leaseMs",
            static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(media::livekit_config::kPreviewLease).count()));
        options.set("screenPreviewLimits", preview);
        options.set("handshakeTimeoutMs", client_config::kRequestTimeoutMs);
        request.set("options", options);
        send(request);
    }

    void Voice::disconnect() {
        ++generation_;
        transport_ = Transport::Off;
        send(command("leave"));
    }

    void Voice::send(val request) {
        const auto media = val::global("window")["driscordMedia"];
        if (media.isUndefined() || media.isNull())
            return;
        request.set("generation", generation_);
        auto report = val::module_property("voiceEvent").call<val>("bind", val::undefined(), handle_);
        media.call<void>("command", handle_, request, report);
    }

    void Voice::receive(unsigned generation, val update) {
        if (generation != generation_ || !reconnect_ || std::holds_alternative<call::Ended>(reconnect_->phase()))
            return;

        const auto error = string_field(update, "error");
        if (!error.empty() && error != last_error_) {
            last_error_ = error;
            emit("error", val(error));
        }
        const auto connection = string_field(update, "connection");
        const auto failed = update["failed"];
        if (failed.typeOf().as<std::string>() == "boolean" && failed.as<bool>()) {
            transport_ = Transport::Off;
            const auto status = update["status"];
            reconnect_->disconnected(status.typeOf().as<std::string>() == "number" ? std::optional(status.as<int>())
                                                                                   : std::nullopt,
                                     Clock::now());
            return;
        }
        if (connection == "connected") {
            transport_ = Transport::Connected;
            reconnect_->retry_now(Clock::now());
            reconnect_->connected();
        } else if (connection == "reconnecting" || connection == "signalReconnecting") {
            if (transport_ != Transport::Reconnecting) {
                transport_ = Transport::Reconnecting;
                reconnect_->resume_requested(Clock::now());
            }
        } else if (connection == "disconnected" && transport_ != Transport::Off) {
            const auto before = std::exchange(transport_, Transport::Off);
            const auto cause = string_field(update, "disconnectCause");
            if (cause == "sessionReplaced")
                reconnect_->session_replaced();
            else if (cause == "afk" && !private_call_)
                reconnect_->afk();
            else if (cause == "removed" || cause == "roomDeleted") {
                const auto reason = update["disconnectReason"];
                reconnect_->server_disconnect(reason.typeOf().as<std::string>() == "number" ? reason.as<int>() : 0);
            } else if (before == Transport::Joining)
                reconnect_->disconnected(std::nullopt, Clock::now());
            else
                reconnect_->rejoin_requested(Clock::now());
        }
    }

    void Voice::changed(const call::Phase& phase) {
        auto state = val::object();
        const char* name = "off";
        if (std::holds_alternative<call::Connecting>(phase))
            name = "joining";
        else if (std::holds_alternative<call::Connected>(phase))
            name = "connected";
        else if (std::holds_alternative<call::Reconnecting>(phase))
            name = "reconnecting";
        state.set("state", name);
        state.set("channel",
                  private_call_ ? "call:" + std::to_string(private_call_->call_id.value)
                                : std::to_string(channel_.value));
        emit("voice", state);
        if (room_changed)
            room_changed(private_call_ || std::holds_alternative<call::Ended>(phase) ? 0 : call_,
                         server_,
                         channel_,
                         std::holds_alternative<call::Connected>(phase));
    }

    void Voice::ended(call::EndReason reason) {
        switch (reason) {
            case call::EndReason::Left:
                return;
            case call::EndReason::SessionReplaced:
                emit("error", val("This account joined a call on another device."));
                return;
            case call::EndReason::Disconnected:
                emit("error", val("The server ended this call."));
                return;
            case call::EndReason::Afk:
                emit("error",
                     val::global("driscordText")(val("Вы перешли в АФК и были отключены от голосового канала.")));
                return;
            case call::EndReason::NoLongerAllowed:
                emit("error", val("You no longer have access to this voice channel."));
                return;
            case call::EndReason::TokenUnavailable:
                emit("error", val("Unable to obtain access to this voice channel."));
                return;
        }
    }

    void Voice::wake(call::Reconnect::Timer timer, std::uint64_t serial, Clock::time_point at) {
        const auto current = call_;
        auto callback = new std::function<void()>([this, alive = std::weak_ptr(alive_), current, timer, serial] {
            if (!alive.expired() && current == call_ && reconnect_)
                reconnect_->timer(timer, serial, Clock::now());
        });
        const auto delay = std::max(std::chrono::milliseconds{0},
                                    std::chrono::duration_cast<std::chrono::milliseconds>(at - Clock::now()));
        emscripten_async_call(
            [](void* data) {
                std::unique_ptr<std::function<void()>> callback(static_cast<std::function<void()>*>(data));
                (*callback)();
            },
            callback,
            static_cast<int>(delay.count()));
    }

    EMSCRIPTEN_BINDINGS(driscord_web_voice) { emscripten::function("voiceEvent", &voice_event); }
} // namespace driscord::web
