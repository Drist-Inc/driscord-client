#include "livekit_heard.hpp"

#include "headless_audio.hpp"

#include <algorithm>
#include <future>
#include <memory>
#include <utility>
#include <variant>

namespace test_util {
    using namespace driscord::media;

    void Heard::video(const LiveKitTrack& track, const VideoFrameView& frame) {
        const auto size = std::visit([](const auto& view) { return std::pair{view.width, view.height}; }, frame);
        std::scoped_lock lock(mutex);
        dimensions[track.info.source()] = {size.first, size.second};
        ++frames[track.info.source()];
    }

    Heard::Counts Heard::counts() {
        std::scoped_lock lock(mutex);
        return tally_;
    }

    std::string Heard::sid(livekit::TrackSource source) {
        std::scoped_lock lock(mutex);
        const auto it = std::ranges::find(published, source, &livekit::TrackInfo::source);
        return it == published.end() ? std::string() : it->sid();
    }

    bool Heard::size(livekit::TrackSource source, int width, int height) {
        std::scoped_lock lock(mutex);
        return dimensions[source] == std::pair{width, height};
    }

    size_t Heard::frame_count(livekit::TrackSource source) {
        std::scoped_lock lock(mutex);
        return frames[source];
    }

    std::map<livekit::TrackSource, size_t> Heard::frame_counts() {
        std::scoped_lock lock(mutex);
        return frames;
    }

    bool Heard::stream_state(const std::string& sid, livekit::StreamState state) {
        std::scoped_lock lock(mutex);
        const auto it = stream_states.find(sid);
        return it != stream_states.end() && it->second == state;
    }

    bool Heard::removed(const std::string& sid) {
        std::scoped_lock lock(mutex);
        return std::ranges::find(removed_sids, sid) != removed_sids.end();
    }

    std::string Heard::errors() {
        std::scoped_lock lock(mutex);
        return error_log;
    }

    LiveKitClient::Callbacks Heard::callbacks() {
        LiveKitClient::Callbacks result;
        result.on_joined = [this](const livekit::JoinResponse& value) {
            std::scoped_lock lock(mutex);
            joins.push_back(value);
            ++tally_.joins;
        };
        result.on_resumed = [this] {
            std::scoped_lock lock(mutex);
            ++tally_.resumed;
        };
        result.on_participants = [this](const livekit::ParticipantUpdate& value) {
            std::scoped_lock lock(mutex);
            participant_updates.push_back(value);
        };
        result.on_closed = [this](std::optional<int>) {
            std::scoped_lock lock(mutex);
            ++tally_.closed;
        };
        result.on_leave = [this](const livekit::LeaveRequest&) {
            std::scoped_lock lock(mutex);
            ++tally_.leaves;
        };
        result.on_track_removed = [this](const LiveKitTrack& track) {
            std::scoped_lock lock(mutex);
            removed_sids.push_back(track.info.sid());
            ++tally_.removed;
        };
        result.on_stream_paused = [this](const LiveKitTrack& track, bool paused) {
            std::scoped_lock lock(mutex);
            stream_states[track.info.sid()] = paused ? livekit::PAUSED : livekit::ACTIVE;
            if (paused) {
                ++tally_.paused;
                ++tally_.paused_by_source[track.info.source()];
            } else {
                ++tally_.active;
            }
        };
        result.on_connection_state = [this](MediaConnectionState state) {
            std::scoped_lock lock(mutex);
            tally_.ice_disconnected += state == MediaConnectionState::Disconnected;
            tally_.ice_failed += state == MediaConnectionState::Failed;
        };
        result.on_published = [this](const livekit::TrackInfo& track) {
            std::scoped_lock lock(mutex);
            published.push_back(track);
            ++tally_.published;
        };
        result.on_error = [this](const std::string& message) {
            std::scoped_lock lock(mutex);
            error_log += message + '\n';
            ++tally_.errors;
        };
        result.on_preview_frame =
            [this](const std::string& identity, const std::string& participant_sid, const std::string& jpeg) {
                std::scoped_lock lock(mutex);
                previews.push_back({identity, jpeg, participant_sid});
                ++tally_.previews;
            };
        result.on_video = [this](const auto& track, auto frame) { video(track, frame); };
        result.on_audio = [this](const auto& track, auto frame) {
            audio.observe(std::to_string(track.info.source()), frame);
        };
        return result;
    }

    ObservedSocket::ObservedSocket()
        : socket_(std::make_unique<TestSignalingSocket>()) {}

    ObservedSocket::ObservedSocket(std::unique_ptr<SignalingSocket> socket)
        : socket_(std::move(socket)) {}

    std::expected<void, std::string>
    ObservedSocket::open(const std::string& url, const std::string& token, Handlers handlers) {
        const auto descriptions = descriptions_;
        uint64_t generation;
        {
            std::scoped_lock lock(descriptions->mutex);
            descriptions->held.clear();
            descriptions->draining = false;
            descriptions->deliver = handlers.on_binary;
            generation = ++descriptions->generation;
        }
        handlers.on_binary = [descriptions, generation, deliver = handlers.on_binary](std::string bytes) {
            const auto response = signaling::decode_signal(bytes);
            if (response && (response->has_offer() || response->has_answer())) {
                std::scoped_lock lock(descriptions->mutex);
                if (generation != descriptions->generation)
                    return;
                if (descriptions->hold || descriptions->draining) {
                    descriptions->held.push_back(std::move(bytes));
                    return;
                }
            }
            deliver(std::move(bytes));
        };
        if (url.find("reconnect=1") != std::string::npos) {
            ++resumes;
            if (fail_resumes)
                return std::unexpected("injected resume outage");
        } else {
            ++joins;
        }
        return socket_->open(url, token, std::move(handlers));
    }

    bool ObservedSocket::send(const std::string& bytes) { return socket_->send(bytes); }

    void ObservedSocket::close() {
        {
            std::scoped_lock lock(descriptions_->mutex);
            ++descriptions_->generation;
            descriptions_->held.clear();
            descriptions_->draining = false;
            descriptions_->deliver = {};
        }
        socket_->close();
    }

    void ObservedSocket::hold_descriptions(bool hold) {
        uint64_t generation = 0;
        {
            std::scoped_lock lock(descriptions_->mutex);
            descriptions_->hold = hold;
            if (hold || descriptions_->draining)
                return;
            descriptions_->draining = true;
            generation = descriptions_->generation;
        }
        while (true) {
            std::string next;
            std::function<void(std::string)> deliver;
            {
                std::scoped_lock lock(descriptions_->mutex);
                if (descriptions_->hold || descriptions_->generation != generation || descriptions_->held.empty() ||
                    !descriptions_->deliver) {
                    if (descriptions_->generation == generation)
                        descriptions_->draining = false;
                    return;
                }
                next = std::move(descriptions_->held.front());
                descriptions_->held.pop_front();
                deliver = descriptions_->deliver;
            }
            deliver(std::move(next));
        }
    }

    size_t ObservedSocket::held_descriptions() {
        std::scoped_lock lock(descriptions_->mutex);
        return descriptions_->held.size();
    }

    WebRtcRuntimeConfig livekit_runtime_config() {
        auto config = headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        config.video_encoder = "software";
        return config;
    }

    std::optional<LiveKitClient::Stats> try_stats(LiveKitClient& client, std::chrono::milliseconds timeout) {
        auto promise = std::make_shared<std::promise<LiveKitClient::Stats>>();
        auto future = promise->get_future();
        client.get_stats([promise](auto value) { promise->set_value(std::move(value)); });
        if (future.wait_for(timeout) != std::future_status::ready) {
            return std::nullopt;
        }
        return future.get();
    }

} // namespace test_util
