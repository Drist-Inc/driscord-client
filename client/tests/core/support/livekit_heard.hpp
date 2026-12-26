#pragma once

#include "decoded_probes.hpp"
#include "media/livekit_client.hpp"
#include "media/runtime.hpp"
#include "test_signaling_socket.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace test_util {

    class Heard {
    public:
        struct PreviewFrame {
            std::string identity;
            std::string jpeg;
            std::string participant_sid;
        };
        struct Counts {
            size_t joins = 0;
            size_t resumed = 0;
            size_t closed = 0;
            size_t leaves = 0;
            size_t published = 0;
            size_t removed = 0;
            size_t previews = 0;
            size_t ice_disconnected = 0;
            size_t ice_failed = 0;
            size_t errors = 0;
            size_t paused = 0;
            size_t active = 0;
            std::map<livekit::TrackSource, size_t> paused_by_source;
        };

        std::mutex mutex;
        std::vector<livekit::JoinResponse> joins;
        std::vector<livekit::ParticipantUpdate> participant_updates;
        std::vector<livekit::TrackInfo> published;
        std::vector<std::string> removed_sids;
        std::vector<PreviewFrame> previews;
        std::string error_log;
        std::map<std::string, livekit::StreamState> stream_states;
        std::map<livekit::TrackSource, std::pair<int, int>> dimensions;
        std::map<livekit::TrackSource, size_t> frames;
        DecodedToneProbe audio;

        void video(const driscord::media::LiveKitTrack& track, const driscord::media::VideoFrameView& frame);
        Counts counts();
        std::string sid(livekit::TrackSource source);
        bool size(livekit::TrackSource source, int width, int height);
        size_t frame_count(livekit::TrackSource source);
        std::map<livekit::TrackSource, size_t> frame_counts();
        bool stream_state(const std::string& sid, livekit::StreamState state);
        bool removed(const std::string& sid);
        std::string errors();
        driscord::media::LiveKitClient::Callbacks callbacks();

    private:
        Counts tally_;
    };

    class ObservedSocket final : public SignalingSocket {
    public:
        ObservedSocket();
        explicit ObservedSocket(std::unique_ptr<SignalingSocket> socket);
        std::expected<void, std::string>
        open(const std::string& url, const std::string& token, Handlers handlers) override;
        bool send(const std::string& bytes) override;
        void close() override;
        void hold_descriptions(bool hold);
        size_t held_descriptions();

        std::atomic<int> resumes{0};
        std::atomic<int> joins{0};
        std::atomic<bool> fail_resumes{false};

    private:
        struct Descriptions {
            std::mutex mutex;
            bool hold = false;
            bool draining = false;
            uint64_t generation = 0;
            std::deque<std::string> held;
            std::function<void(std::string)> deliver;
        };
        std::shared_ptr<Descriptions> descriptions_ = std::make_shared<Descriptions>();
        std::unique_ptr<SignalingSocket> socket_;
    };

    driscord::media::WebRtcRuntimeConfig livekit_runtime_config();

    std::optional<driscord::media::LiveKitClient::Stats> try_stats(driscord::media::LiveKitClient& client,
                                                                   std::chrono::milliseconds timeout);

} // namespace test_util
