#include "call/session/previews.hpp"

#include "call/detached_preview.hpp"
#include "media/livekit_tracks.hpp"
#include "media/media_config.hpp"
#include "media/video/screen/capture_preview.hpp"

#include <algorithm>
#include <utility>

namespace driscord::call {
    namespace {
        using Client = media::LiveKitPort;
        using utils::notify;

        std::string screen_track_sid(const ParticipantRoster& roster, const std::string& sid) {
            if (const auto* info = roster.participant(sid)) {
                for (const auto& track : info->tracks())
                    if (track.source() == livekit::SCREEN_SHARE)
                        return track.sid();
            }
            return {};
        }
    } // namespace

    SessionPreviews::Publisher::Publisher(uint64_t publisher_id, bool activity)
        : id(publisher_id)
        , capture(
              {
                  .ready = [] { return true; },
              },
              activity ? media::kActivityVideoMaxPixels
                       : media::kRemotePreviewMaxWidth * media::kRemotePreviewMaxHeight,
              activity ? media::kActivityVideoMaxFps : media::kRemotePreviewMaxFps) {}

    SessionPreviews::SessionPreviews(utils::DelayedWorker& worker,
                                     media::WebRtcRuntime& runtime,
                                     media::LiveKitPort::Factory factory,
                                     std::shared_ptr<utils::WorkerInbox> inbox,
                                     Callbacks callbacks)
        : worker_(worker)
        , runtime_(runtime)
        , factory_(std::move(factory))
        , inbox_(std::move(inbox))
        , callbacks_(std::move(callbacks)) {}

    SessionPreviews::~SessionPreviews() {
        stop_codec();
        publishers_.clear();
        viewers_.clear();
    }

    void SessionPreviews::stop_codec() { codec_worker_.stop(); }

    void SessionPreviews::begin_session(media::ScreenSharing& sharing) {
        ++generation_;
        in_room_ = false;
        primary_active_ = false;
        remote_demand_ = false;
        std::atomic_store(&capture_, {});
        sharing.set_remote_preview_enabled(false);
        decoding_.clear();
        publishers_.clear();
        viewers_.clear();
        for (const auto& [identity, alive] : lifetimes_) *alive = false;
        lifetimes_.clear();
        for (const auto& [owner, identity] : owners_)
            lifetimes_.try_emplace(identity, std::make_shared<std::atomic<bool>>(true));
        clear_activity_demand();
    }

    void SessionPreviews::commit_migration(bool next_preview_demand,
                                           const std::set<std::string>& next_activity_demand) {
        const auto generation = ++generation_;
        reset_capture();
        publishers_.clear();
        viewers_.clear();
        for (auto& [identity, alive] : lifetimes_) {
            *alive = false;
            alive = std::make_shared<std::atomic<bool>>(true);
        }
        decoding_.clear();
        std::set<std::string> filtered;
        for (const auto& activity : next_activity_demand) {
            if (activity_sources_.contains(activity))
                filtered.insert(activity);
        }
        std::vector<std::string> removed;
        for (const auto& activity : remote_activity_demand_) {
            if (!filtered.contains(activity))
                removed.push_back(activity);
        }
        remote_demand_ = next_preview_demand;
        remote_activity_demand_ = std::move(filtered);
        for (const auto& activity : removed) {
            if (generation_ != generation)
                return;
            if (!remote_activity_demand_.contains(activity))
                notify(callbacks_.on_activity_preview_demand, activity, false);
        }
    }

    void SessionPreviews::joined(const std::string& own_identity,
                                 const std::string& own_sid,
                                 const handlers::LiveKitToken& access,
                                 const ParticipantRoster& roster,
                                 media::ScreenSharing& sharing,
                                 bool has_client) {
        in_room_ = true;
        primary_active_ = has_client;
        own_identity_ = own_identity;
        update_capture(sharing);
        update_publishers(own_sid, access, sharing.active());
        sync_viewers(roster, access, has_client);
        const auto generation = generation_;
        const std::vector<std::string> demanded(remote_activity_demand_.begin(), remote_activity_demand_.end());
        for (const auto& activity : demanded) {
            if (generation_ != generation || !in_room_ || !primary_active_)
                return;
            if (remote_activity_demand_.contains(activity))
                notify(callbacks_.on_activity_preview_demand, activity, true);
        }
    }

    void SessionPreviews::resumed(const std::string& own_sid,
                                  const handlers::LiveKitToken& access,
                                  const ParticipantRoster& roster,
                                  media::ScreenSharing& sharing,
                                  bool has_client) {
        in_room_ = true;
        primary_active_ = has_client;
        update_capture(sharing);
        update_publishers(own_sid, access, sharing.active());
        sync_viewers(roster, access, has_client);
        const auto generation = generation_;
        const std::vector<std::string> demanded(remote_activity_demand_.begin(), remote_activity_demand_.end());
        for (const auto& activity : demanded) {
            if (generation_ != generation || !in_room_ || !primary_active_)
                return;
            if (remote_activity_demand_.contains(activity))
                notify(callbacks_.on_activity_preview_demand, activity, true);
        }
    }

    void SessionPreviews::suspend(media::ScreenSharing& sharing) {
        ++generation_;
        in_room_ = false;
        primary_active_ = false;
        update_capture(sharing);
        publishers_.clear();
        viewers_.clear();
        decoding_.clear();
        clear_activity_demand();
    }

    void SessionPreviews::on_primary_lost(media::ScreenSharing& sharing) {
        ++generation_;
        primary_active_ = false;
        publishers_.clear();
        viewers_.clear();
        decoding_.clear();
        for (auto& [identity, alive] : lifetimes_) {
            *alive = false;
            alive = std::make_shared<std::atomic<bool>>(true);
        }
        std::atomic_store(&capture_, {});
        update_capture(sharing);
    }

    void SessionPreviews::disconnect(media::ScreenSharing& sharing) {
        ++generation_;
        in_room_ = false;
        primary_active_ = false;
        publishers_.clear();
        viewers_.clear();
        owners_.clear();
        for (const auto& [identity, alive] : lifetimes_) *alive = false;
        lifetimes_.clear();
        decoding_.clear();
        remote_demand_ = false;
        own_identity_.clear();
        update_capture(sharing);
        clear_activity_demand();
    }

    void SessionPreviews::reset_capture() { std::atomic_store(&capture_, {}); }

    void SessionPreviews::refresh_local(const std::string& own_sid,
                                        const handlers::LiveKitToken& access,
                                        media::ScreenSharing& sharing) {
        update_capture(sharing);
        update_publishers(own_sid, access, sharing.active());
    }

    SessionPreviews::OwnerChange SessionPreviews::set_stream_preview(uint64_t owner,
                                                                     const std::string& key,
                                                                     bool has_connection,
                                                                     const ParticipantRoster& roster,
                                                                     media::ScreenSharing& sharing) {
        const auto requested = roster.identity_of(key);
        const auto identity = has_connection && in_room_ && requested &&
                                      (*requested == own_identity_ ? sharing.active() : roster.streaming(*requested))
                                  ? *requested
                                  : std::string{};
        OwnerChange result;
        const auto old = owners_.find(owner);
        if (old != owners_.end()) {
            if (old->second == identity)
                return result;
            result.changed = true;
            const auto previous = old->second;
            owners_.erase(old);
            if (!previewing(previous)) {
                if (const auto alive = lifetimes_.find(previous); alive != lifetimes_.end()) {
                    *alive->second = false;
                    lifetimes_.erase(alive);
                }
                decoding_.erase(previous);
                if (previous != own_identity_)
                    result.removed_remote = previous;
            }
        }
        if (identity.empty()) {
            update_capture(sharing);
            return result;
        }
        result.changed = true;
        const bool existing = previewing(identity);
        owners_.emplace(owner, identity);
        lifetimes_.try_emplace(identity, std::make_shared<std::atomic<bool>>(true));
        if (!existing && identity != own_identity_)
            result.added_remote = identity;
        update_capture(sharing);
        return result;
    }

    std::set<std::string> SessionPreviews::unpreview_if(const std::function<bool(const std::string&)>& stop) {
        std::set<std::string> removed;
        std::erase_if(owners_, [&](const auto& entry) {
            if (!stop(entry.second))
                return false;
            removed.insert(entry.second);
            return true;
        });
        for (const auto& identity : removed) {
            if (const auto alive = lifetimes_.find(identity); alive != lifetimes_.end()) {
                *alive->second = false;
                lifetimes_.erase(alive);
            }
            decoding_.erase(identity);
        }
        return removed;
    }

    void SessionPreviews::set_preview_demand(bool enabled,
                                             const std::string& own_sid,
                                             const handlers::LiveKitToken& access,
                                             media::ScreenSharing& sharing) {
        remote_demand_ = enabled;
        update_capture(sharing);
        update_publishers(own_sid, access, sharing.active());
    }

    void SessionPreviews::set_activity_preview_demand(const std::string& activity,
                                                      bool enabled,
                                                      const std::string& own_sid,
                                                      const handlers::LiveKitToken& access,
                                                      bool sharing_active) {
        if (!activity_sources_.contains(activity) || enabled == remote_activity_demand_.contains(activity))
            return;
        if (enabled)
            remote_activity_demand_.insert(activity);
        else
            remote_activity_demand_.erase(activity);
        update_publishers(own_sid, access, sharing_active);
        notify(callbacks_.on_activity_preview_demand, activity, enabled && in_room_ && primary_active_);
    }

    bool SessionPreviews::set_activity_preview_sources(std::set<std::string> activities,
                                                       const std::string& own_sid,
                                                       const handlers::LiveKitToken& access,
                                                       bool sharing_active) {
        if (std::ranges::any_of(
                activities,
                [](const auto& activity) { return !media::detail::valid_preview_activity(activity); }) ||
            activities == activity_sources_)
            return false;
        std::vector<std::string> removed;
        for (const auto& activity : activity_sources_) {
            if (!activities.contains(activity) && remote_activity_demand_.erase(activity) != 0)
                removed.push_back(activity);
        }
        activity_sources_ = std::move(activities);
        update_publishers(own_sid, access, sharing_active);
        const auto generation = generation_;
        for (const auto& activity : removed) {
            if (generation_ != generation)
                return true;
            if (!remote_activity_demand_.contains(activity))
                notify(callbacks_.on_activity_preview_demand, activity, false);
        }
        return true;
    }

    void SessionPreviews::sync_viewers(const ParticipantRoster& roster,
                                       const handlers::LiveKitToken& access,
                                       bool has_client) {
        for (auto it = decoding_.begin(); it != decoding_.end();) {
            const auto sid = roster.sid_of(it->first);
            if (!in_room_ || !previewing(it->first) || !sid || *sid != it->second.sid ||
                screen_track_sid(roster, *sid) != it->second.track_sid) {
                it = decoding_.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = viewers_.begin(); it != viewers_.end();) {
            const auto sid = roster.sid_of(it->first);
            if (!in_room_ || !previewing(it->first) || !sid || *sid != it->second.sid) {
                it = viewers_.erase(it);
            } else {
                ++it;
            }
        }
        if (!has_client || !in_room_ || access.token.empty())
            return;
        for (const auto& [identity, alive] : lifetimes_) {
            if (identity == own_identity_ || !*alive || viewers_.contains(identity) || !roster.streaming(identity))
                continue;
            const auto sid = roster.sid_of(identity);
            if (!sid)
                continue;
            const auto generation = generation_;
            auto viewer = std::make_unique<PreviewVideo>(runtime_, factory_, worker_);
            auto video_access = access;
            video_access.url += "/channel-preview/" + identity + "/" + *sid;
            if (!viewer->connect(std::move(video_access),
                                 identity,
                                 {.on_frame =
                                      [this, generation, identity, source_sid = *sid](media::VideoFrameView frame) {
                                          const auto active = viewers_.find(identity);
                                          if (generation_ == generation && in_room_ && previewing(identity) &&
                                              active != viewers_.end() && active->second.sid == source_sid)
                                              notify(callbacks_.on_frame,
                                                     media::Kind::Screen,
                                                     "preview:" + participant_key_from_identity(identity),
                                                     frame);
                                      },
                                  .on_closed = {}}))
                continue;
            viewers_.emplace(identity, Viewer{*sid, std::move(viewer)});
        }
    }

    void SessionPreviews::decode_preview(const std::string& identity,
                                         const std::string& participant_sid,
                                         const std::string& jpeg,
                                         const ParticipantRoster& roster) {
        const auto lifetime = lifetimes_.find(identity);
        const auto current_sid = roster.sid_of(identity);
        if (!callbacks_.decode_preview || !in_room_ || !primary_active_ || !previewing(identity) ||
            lifetime == lifetimes_.end() || !current_sid ||
            (!participant_sid.empty() && *current_sid != participant_sid))
            return;
        const auto source_sid = *current_sid;
        const auto source_track_sid = screen_track_sid(roster, source_sid);
        auto [slot, inserted] = decoding_.try_emplace(identity);
        if (!inserted && slot->second.sid == source_sid && slot->second.track_sid == source_track_sid)
            return;
        const auto decode_id = ++next_decode_;
        slot->second = Decode{.id = decode_id, .sid = source_sid, .track_sid = source_track_sid};
        const auto generation = generation_;
        if (!codec_worker_.schedule([this, decode_id, generation, identity, jpeg, alive = lifetime->second] {
                const auto decoded =
                    *alive ? callbacks_.decode_preview(jpeg) : std::optional<media::BgraVideoFrameView>{};
                inbox_->post([this, decode_id, generation, identity, alive, decoded = std::move(decoded)] {
                    const auto active = decoding_.find(identity);
                    const bool current_decode = active != decoding_.end() && active->second.id == decode_id;
                    const auto entry = lifetimes_.find(identity);
                    const bool valid = current_decode && generation_ == generation && entry != lifetimes_.end() &&
                                       entry->second == alive && *alive && previewing(identity) && in_room_;
                    if (current_decode)
                        decoding_.erase(active);
                    if (!valid || !decoded || !media::detail::preview_frame_valid(*decoded))
                        return;
                    notify(callbacks_.on_frame,
                           media::Kind::Screen,
                           "preview:" + participant_key_from_identity(identity),
                           *decoded);
                });
            })) {
            if (const auto active = decoding_.find(identity);
                active != decoding_.end() && active->second.id == decode_id)
                decoding_.erase(active);
        }
    }

    void SessionPreviews::submit_activity_video(const std::string& activity, const media::BgraVideoFrameView& frame) {
        if (in_room_ && primary_active_ && remote_activity_demand_.contains(activity) &&
            activity_sources_.contains(activity))
            submit_frame(activity, frame);
    }

    void SessionPreviews::submit_activity_preview(std::string activity, std::string jpeg) {
        if (!callbacks_.decode_preview || !in_room_ || !primary_active_ ||
            !remote_activity_demand_.contains(activity) || activity.empty() || !activity_sources_.contains(activity) ||
            jpeg.empty() || jpeg.size() > media::kRemotePreviewJpegMaxBytes)
            return;
        const auto publisher = publishers_.find(activity);
        if (publisher == publishers_.end())
            return;
        const auto publisher_id = publisher->second->id;
        const auto generation = generation_;
        codec_worker_.schedule(
            [this, generation, publisher_id, activity = std::move(activity), jpeg = std::move(jpeg)] {
                auto frame = callbacks_.decode_preview(jpeg);
                if (frame)
                    inbox_->post([this, generation, publisher_id, activity, frame = std::move(*frame)] {
                        if (generation_ != generation || !in_room_ || !remote_activity_demand_.contains(activity) ||
                            !activity_sources_.contains(activity))
                            return;
                        if (const auto current = publishers_.find(activity);
                            current != publishers_.end() && current->second->id == publisher_id)
                            submit_frame(activity, frame);
                    });
            });
    }

    void SessionPreviews::request_snapshot() {
        if (const auto capture = std::atomic_load(&capture_); capture && remote_demand_ && callbacks_.encode_snapshot)
            capture->snapshot_requested = true;
    }

    void SessionPreviews::prepare_preview(const media::BgraVideoFrameView& frame) {
        const auto capture = std::atomic_load(&capture_);
        if (!capture || !frame.keep_alive || capture->busy.exchange(true))
            return;
        if (!codec_worker_.schedule([this, capture, frame] {
                if (std::atomic_load(&capture_) != capture)
                    return;
                auto thumbnail = media::detail::stream_thumbnail(frame);
                std::string snapshot;
                if (thumbnail && capture->snapshot_requested.exchange(false))
                    snapshot = callbacks_.encode_snapshot(*thumbnail);
                inbox_->post(
                    [this, capture, thumbnail = std::move(thumbnail), snapshot = std::move(snapshot)]() mutable {
                        capture->busy = false;
                        if (!thumbnail || !in_room_ || std::atomic_load(&capture_) != capture)
                            return;
                        if (previewing(own_identity_))
                            notify(callbacks_.on_frame,
                                   media::Kind::Screen,
                                   "preview:" + participant_key_from_identity(own_identity_),
                                   *thumbnail);
                        if (primary_active_ && remote_demand_) {
                            if (!snapshot.empty())
                                notify(callbacks_.send_snapshot, std::move(snapshot));
                            submit_frame("", *thumbnail);
                        }
                    });
            }))
            capture->busy = false;
    }

    const std::set<std::string>& SessionPreviews::activity_sources() const noexcept { return activity_sources_; }

    std::set<std::string> SessionPreviews::desired_remote_previews() const {
        std::set<std::string> desired;
        for (const auto& [owner, identity] : owners_)
            if (identity != own_identity_)
                desired.insert(identity);
        return desired;
    }

    bool SessionPreviews::previewing(const std::string& identity) const {
        return std::ranges::any_of(owners_, [&](const auto& entry) { return entry.second == identity; });
    }

    void SessionPreviews::update_capture(media::ScreenSharing& sharing) {
        const bool enabled =
            in_room_ && sharing.active() && ((primary_active_ && remote_demand_) || previewing(own_identity_));
        if (enabled != static_cast<bool>(std::atomic_load(&capture_)))
            std::atomic_store(&capture_, enabled ? std::make_shared<Capture>() : nullptr);
        sharing.set_remote_preview_enabled(enabled);
    }

    void SessionPreviews::update_publishers(const std::string& own_sid,
                                            const handlers::LiveKitToken& access,
                                            bool sharing_active) {
        const bool available = in_room_ && primary_active_ && !own_sid.empty() && !access.token.empty();
        const bool screen = available && remote_demand_ && sharing_active;
        const bool activity = available && !remote_activity_demand_.empty();
        for (auto it = publishers_.begin(); it != publishers_.end();) {
            if (it->first.empty() ? !screen : !activity || !remote_activity_demand_.contains(it->first)) {
                it = publishers_.erase(it);
            } else {
                ++it;
            }
        }
        const auto start = [this, &access](const std::string& name) {
            if (publishers_.contains(name))
                return;
            const auto publisher_id = ++next_publisher_;
            auto publisher = std::make_unique<Publisher>(publisher_id, !name.empty());
            (void) publisher->capture.request_start();
            const auto generation = generation_;
            Client::Callbacks media_callbacks;
            media_callbacks.on_joined = [this, inbox = inbox_, generation, name, publisher_id](
                                            const livekit::JoinResponse&) {
                inbox->post([this, generation, name, publisher_id] {
                    if (generation_ != generation)
                        return;
                    if (const auto found = publishers_.find(name);
                        found != publishers_.end() && found->second->id == publisher_id)
                        found->second->client->publish_camera(found->second->capture,
                                                              name.empty() ? media::PublicationProfile::ScreenPreview
                                                                           : media::PublicationProfile::Standard);
                });
            };
            publisher->client = factory_(runtime_, std::move(media_callbacks));
            if (!publisher->client)
                return;
            publisher->client->set_auxiliary_mode();
            const auto suffix = name.empty() ? "/preview-source/screen" : "/preview-source/activity/" + name;
            publisher->client->connect(access.url + suffix, access.token);
            publishers_.emplace(name, std::move(publisher));
        };
        if (screen)
            start("");
        if (activity)
            for (const auto& source : remote_activity_demand_) start(source);
    }

    void SessionPreviews::clear_activity_demand() {
        const auto generation = generation_;
        auto pending = std::move(remote_activity_demand_);
        remote_activity_demand_.clear();
        for (const auto& activity : pending) {
            if (generation_ != generation)
                return;
            if (!remote_activity_demand_.contains(activity))
                notify(callbacks_.on_activity_preview_demand, activity, false);
        }
    }

    void SessionPreviews::submit_frame(const std::string& activity, const media::BgraVideoFrameView& frame) {
        const auto found = publishers_.find(activity);
        if (found == publishers_.end() || !frame.data || !frame.keep_alive || frame.width <= 0 || frame.height <= 0 ||
            frame.stride < frame.width * 4)
            return;
        found->second->capture.offer_frame([frame](media::CameraCapture& capture) {
            media::CameraFrameView camera_frame;
            camera_frame.format = media::CameraPixelFormat::Bgra;
            camera_frame.width = frame.width;
            camera_frame.height = frame.height;
            camera_frame.planes[0] = frame.data;
            camera_frame.strides[0] = frame.stride;
            camera_frame.plane_sizes[0] = static_cast<size_t>(frame.stride) * static_cast<size_t>(frame.height);
            (void) capture.submit_frame(camera_frame);
        });
    }
} // namespace driscord::call
