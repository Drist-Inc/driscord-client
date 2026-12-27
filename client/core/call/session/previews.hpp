#pragma once

#include "api/gen/schemas.hpp"
#include "call/media_callbacks.hpp"
#include "call/session/roster.hpp"
#include "media/livekit_client.hpp"
#include "media/video/camera/capture.hpp"
#include "media/video/screen/sharing.hpp"
#include "utils/delayed_worker.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace driscord::call {
    class PreviewVideo;

    class SessionPreviews final {
    public:
        struct Callbacks {
            FrameCb on_frame;
            PreviewDecoder decode_preview;
            PreviewEncoder encode_snapshot;
            std::function<void(std::string)> send_snapshot;
            std::function<void(std::string, bool)> on_activity_preview_demand;
        };

        struct OwnerChange {
            bool changed = false;
            std::string removed_remote;
            std::string added_remote;
        };

        SessionPreviews(utils::DelayedWorker& worker,
                        media::WebRtcRuntime& runtime,
                        media::LiveKitPort::Factory factory,
                        std::shared_ptr<utils::WorkerInbox> inbox,
                        Callbacks callbacks);
        ~SessionPreviews();
        SessionPreviews(const SessionPreviews&) = delete;
        SessionPreviews& operator=(const SessionPreviews&) = delete;

        void stop_codec();

        void begin_session(media::ScreenSharing& sharing);
        void commit_migration(bool next_preview_demand, const std::set<std::string>& next_activity_demand);
        void joined(const std::string& own_identity,
                    const std::string& own_sid,
                    const handlers::LiveKitToken& access,
                    const ParticipantRoster& roster,
                    media::ScreenSharing& sharing,
                    bool has_client);
        void resumed(const std::string& own_sid,
                     const handlers::LiveKitToken& access,
                     const ParticipantRoster& roster,
                     media::ScreenSharing& sharing,
                     bool has_client);
        void suspend(media::ScreenSharing& sharing);
        void on_primary_lost(media::ScreenSharing& sharing);
        void disconnect(media::ScreenSharing& sharing);

        void reset_capture();
        void update_capture(media::ScreenSharing& sharing);
        void
        refresh_local(const std::string& own_sid, const handlers::LiveKitToken& access, media::ScreenSharing& sharing);
        void sync_viewers(const ParticipantRoster& roster, const handlers::LiveKitToken& access, bool has_client);

        [[nodiscard]] OwnerChange set_stream_preview(uint64_t owner,
                                                     const std::string& key,
                                                     bool has_connection,
                                                     const ParticipantRoster& roster,
                                                     media::ScreenSharing& sharing);
        [[nodiscard]] std::set<std::string> unpreview_if(const std::function<bool(const std::string&)>& stop);
        void set_preview_demand(bool enabled,
                                const std::string& own_sid,
                                const handlers::LiveKitToken& access,
                                media::ScreenSharing& sharing);
        void set_activity_preview_demand(const std::string& activity,
                                         bool enabled,
                                         const std::string& own_sid,
                                         const handlers::LiveKitToken& access,
                                         bool sharing_active);
        [[nodiscard]] bool set_activity_preview_sources(std::set<std::string> activities,
                                                        const std::string& own_sid,
                                                        const handlers::LiveKitToken& access,
                                                        bool sharing_active);
        void decode_preview(const std::string& identity,
                            const std::string& participant_sid,
                            const std::string& jpeg,
                            const ParticipantRoster& roster);
        void submit_activity_video(const std::string& activity, const media::BgraVideoFrameView& frame);
        void submit_activity_preview(std::string activity, std::string jpeg);

        void prepare_preview(const media::BgraVideoFrameView& frame);
        void request_snapshot();

        [[nodiscard]] const std::set<std::string>& activity_sources() const noexcept;
        [[nodiscard]] std::set<std::string> desired_remote_previews() const;
        [[nodiscard]] bool previewing(const std::string& identity) const;

    private:
        struct Publisher {
            Publisher(uint64_t publisher_id, bool activity);
            uint64_t id = 0;
            media::CameraCapture capture;
            std::unique_ptr<media::LiveKitPort> client;
        };

        struct Viewer {
            std::string sid;
            std::unique_ptr<PreviewVideo> client;
        };

        struct Decode {
            uint64_t id = 0;
            std::string sid;
            std::string track_sid;
        };

        struct Capture {
            std::atomic<bool> busy{false};
            std::atomic<bool> snapshot_requested{false};
        };

        void update_publishers(const std::string& own_sid, const handlers::LiveKitToken& access, bool sharing_active);
        void clear_activity_demand();
        void submit_frame(const std::string& activity, const media::BgraVideoFrameView& frame);

        utils::DelayedWorker& worker_;
        media::WebRtcRuntime& runtime_;
        const media::LiveKitPort::Factory factory_;
        const std::shared_ptr<utils::WorkerInbox> inbox_;
        const Callbacks callbacks_;
        utils::DelayedWorker codec_worker_;

        uint64_t generation_ = 0;
        bool in_room_ = false;
        bool primary_active_ = false;
        std::string own_identity_;
        std::map<std::string, std::unique_ptr<Publisher>> publishers_;
        uint64_t next_publisher_ = 0;
        std::map<std::string, Viewer> viewers_;
        std::map<uint64_t, std::string> owners_;
        std::map<std::string, std::shared_ptr<std::atomic<bool>>> lifetimes_;
        std::map<std::string, Decode> decoding_;
        uint64_t next_decode_ = 0;
        bool remote_demand_ = false;
        std::set<std::string> activity_sources_;
        std::set<std::string> remote_activity_demand_;
        std::shared_ptr<Capture> capture_;
    };
} // namespace driscord::call
