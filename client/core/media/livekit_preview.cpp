#include "media/livekit_client_internal.hpp"
#include "media/media_config.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace driscord::media {
    namespace {
        using utils::notify;

        constexpr std::string_view kPreviewRequestTopic = "driscord.preview.request.v2";
        constexpr std::string_view kPreviewImageTopic = "driscord.preview.image.v2";
        constexpr std::string_view kPreviewAckTopic = "driscord.preview.ack.v2";
        constexpr std::string_view kReliableLabel = "_reliable";
        constexpr std::string_view kLossyLabel = "_lossy";
        constexpr size_t kPreviewMaxInFlightFrames = 3;

        std::string preview_topic(std::string_view topic, const std::string& activity) {
            return activity.empty() ? std::string(topic) : std::string(topic) + ":" + activity;
        }

        std::optional<std::string> preview_activity(std::string_view topic, std::string_view base) {
            if (topic == base)
                return std::string{};
            if (topic.size() <= base.size() || !topic.starts_with(base) || topic[base.size()] != ':')
                return std::nullopt;
            const auto activity = topic.substr(base.size() + 1);
            return detail::valid_preview_activity(activity) ? std::optional<std::string>{activity} : std::nullopt;
        }
    } // namespace

    namespace detail {
        DataChannelObserver::DataChannelObserver(webrtc::scoped_refptr<webrtc::DataChannelInterface> channel,
                                                 std::function<void()> state_changed,
                                                 std::function<void(std::string)> message,
                                                 bool trace)
            : channel_(std::move(channel))
            , state_changed_(std::move(state_changed))
            , message_(std::move(message))
            , trace_(trace) {
            channel_->RegisterObserver(this);
        }

        DataChannelObserver::~DataChannelObserver() { channel_->UnregisterObserver(); }

        webrtc::DataChannelInterface& DataChannelObserver::channel() const { return *channel_; }

        void DataChannelObserver::OnStateChange() { state_changed_(); }

        void DataChannelObserver::OnMessage(const webrtc::DataBuffer& buffer) {
            if (buffer.binary && buffer.size() <= livekit_config::kDataPacketMaxBytes) {
                message_(std::string(reinterpret_cast<const char*>(buffer.data.data()), buffer.size()));
            } else if (trace_ && ++rejected_ == 1) {
                LOG_INFO() << "[preview] event=data_drop binary=" << buffer.binary << " bytes=" << buffer.size();
            }
        }

        PreviewTransport::PreviewTransport(LiveKitClient::Mode mode, Callbacks callbacks)
            : mode_(mode)
            , callbacks_(std::move(callbacks)) {}

        void PreviewTransport::set_mode(LiveKitClient::Mode mode) { mode_ = mode; }

        void PreviewTransport::create_local_channels(webrtc::PeerConnectionInterface& pc,
                                                     const ChannelObserverFactory& observe) {
            for (const auto label : {kReliableLabel, kLossyLabel}) {
                webrtc::DataChannelInit init;
                init.ordered = label == kReliableLabel;
                if (!init.ordered) {
                    init.maxRetransmits = 0;
                }
                auto result = pc.CreateDataChannelOrError(std::string(label), &init);
                if (!result.ok()) {
                    notify(callbacks_.on_error, std::string("LiveKit data channel creation failed"));
                    continue;
                }
                if (auto observer = observe(result.MoveValue(), true))
                    local_channels_.push_back(std::move(observer));
            }
        }

        void PreviewTransport::add_remote_channel(webrtc::scoped_refptr<webrtc::DataChannelInterface> channel,
                                                  const ChannelObserverFactory& observe) {
            if (auto observer = observe(std::move(channel), false))
                remote_channels_.push_back(std::move(observer));
        }

        void PreviewTransport::append_sync_data_channels(livekit::SyncState& sync) const {
            for (const auto& observer : local_channels_) {
                const auto& channel = observer->channel();
                if (channel.id() < 0)
                    continue;
                auto* info = sync.add_data_channels();
                info->set_id(channel.id());
                info->set_label(channel.label());
                info->set_target(livekit::PUBLISHER);
            }
        }

        void PreviewTransport::on_channel_open(const LiveKitTracks& tracks) {
            for (const auto& [key, source] : sources_) request_preview(key, true, true, tracks);
        }

        webrtc::DataChannelInterface* PreviewTransport::reliable_channel() const {
            const auto found = std::ranges::find_if(local_channels_, [](const auto& observer) {
                return observer->channel().label() == kReliableLabel &&
                       observer->channel().state() == webrtc::DataChannelInterface::kOpen;
            });
            return found == local_channels_.end() ? nullptr : &(*found)->channel();
        }

        bool PreviewTransport::send_data(std::string_view topic,
                                         std::string payload,
                                         const std::set<std::string>& destinations,
                                         bool joined,
                                         bool drop_if_pending) {
            if (!joined || destinations.empty())
                return false;
            auto* channel = reliable_channel();
            if (!channel || (drop_if_pending && channel->buffered_amount() != 0))
                return false;
            livekit::DataPacket packet;
            packet.set_kind(livekit::DataPacket::RELIABLE);
            auto* user = packet.mutable_user();
            user->set_topic(std::string(topic));
            user->set_payload(std::move(payload));
            for (const auto& identity : destinations) packet.add_destination_identities(identity);
            std::string bytes;
            if (packet.ByteSizeLong() > livekit_config::kDataPacketMaxBytes || !packet.SerializeToString(&bytes))
                return false;
            return channel->Send(webrtc::DataBuffer(webrtc::CopyOnWriteBuffer(bytes), true));
        }

        void PreviewTransport::set_preview(Key key, bool enabled, bool joined, const LiveKitTracks& tracks) {
            if (enabled) {
                if (sources_.try_emplace(key).second)
                    request_preview(key, true, joined, tracks);
            } else if (sources_.erase(key)) {
                request_preview(key, false, joined, tracks);
            }
        }

        void PreviewTransport::request_preview(const Key& key, bool enabled, bool joined, const LiveKitTracks& tracks) {
            const auto trace = [this, enabled](const char* result, bool sent = false) {
                if (mode_ != LiveKitClient::Mode::PreviewOnly)
                    return;
                ++counters_.requests;
                counters_.requests_sent += sent;
                if (counters_.requests <= 5 || !enabled)
                    LOG_INFO() << "[preview] event=request_transport attempt=" << counters_.requests
                               << " enabled=" << enabled << " result=" << result;
            };
            if (!joined || !tracks.active(key.identity)) {
                trace(!joined ? "not_joined" : "inactive");
                return;
            }
            if (enabled && key.activity.empty() && !tracks.streaming(key.identity)) {
                trace("not_streaming");
                return;
            }
            const bool sent = send_data(preview_topic(kPreviewRequestTopic, key.activity),
                                        std::string(1, enabled ? '\1' : '\0'),
                                        {key.identity},
                                        joined);
            trace(sent ? "sent" : "unsent", sent);
            if (!sent && enabled)
                notify(callbacks_.on_negotiate_needed);
        }

        bool PreviewTransport::admitted(const Key& key,
                                        std::string_view participant_sid,
                                        const LiveKitTracks& tracks) const {
            return is_preview_identity(key.identity)
                       ? preview_identity_targets(key.identity, participant_sid, key.activity)
                       : tracks.active(key.identity);
        }

        void PreviewTransport::receive_data(const std::string& bytes,
                                            bool joined,
                                            std::string_view participant_sid,
                                            const LiveKitTracks& tracks,
                                            bool can_send_screen,
                                            Clock::time_point now) {
            if (mode_ == LiveKitClient::Mode::PreviewOnly)
                ++counters_.packets;
            livekit::DataPacket packet;
            if (!packet.ParseFromString(bytes) || !packet.has_user() || packet.participant_identity().empty()) {
                if (mode_ == LiveKitClient::Mode::PreviewOnly && ++counters_.packet_rejections == 1)
                    LOG_INFO() << "[preview] event=data_rejected bytes=" << bytes.size();
                return;
            }
            const auto& identity = packet.participant_identity();
            const auto& user = packet.user();
            if (mode_ == LiveKitClient::Mode::PreviewOnly && counters_.packets <= 3)
                LOG_INFO() << "[preview] event=data_packet topic="
                           << (user.topic() == kPreviewRequestTopic ? "request"
                               : user.topic() == kPreviewAckTopic   ? "ack"
                               : user.topic() == kPreviewImageTopic ? "image"
                                                                    : "other")
                           << " bytes=" << bytes.size();
            if (const auto activity = preview_activity(user.topic(), kPreviewRequestTopic);
                activity && user.payload().size() == 1) {
                handle_requested({identity, *activity}, user, joined, participant_sid, tracks, can_send_screen, now);
            } else if (const auto activity = preview_activity(user.topic(), kPreviewAckTopic)) {
                handle_acknowledged({identity, *activity}, user);
            } else if (const auto activity = preview_activity(user.topic(), kPreviewImageTopic)) {
                handle_received({identity, *activity}, user, joined, tracks, now);
            }
        }

        void PreviewTransport::handle_requested(const Key& key,
                                                const livekit::UserPacket& packet,
                                                bool joined,
                                                std::string_view participant_sid,
                                                const LiveKitTracks& tracks,
                                                bool can_send_screen,
                                                Clock::time_point now) {
            if (packet.participant_sid().empty() || !admitted(key, participant_sid, tracks) ||
                (!is_preview_identity(key.identity) && !tracks.active(key.identity, packet.participant_sid())))
                return;
            bool request_snapshot = false;
            if (packet.payload().front() == '\0') {
                const auto viewer = viewers_.find(key);
                if (viewer != viewers_.end() && viewer->second.participant_sid == packet.participant_sid())
                    viewers_.erase(viewer);
            } else if (packet.payload().front() == '\1' &&
                       (key.activity.empty() ? can_send_screen : activity_sources_.contains(key.activity))) {
                auto& viewer = viewers_[key];
                if (viewer.participant_sid != packet.participant_sid() || viewer.lease <= now) {
                    viewer.participant_sid = packet.participant_sid();
                    viewer.pending_frames.clear();
                    if (key.activity.empty() && is_preview_identity(key.identity)) {
                        request_snapshot = joined;
                        viewer.snapshot = joined ? Snapshot::Requested : Snapshot::Retry;
                    }
                }
                viewer.lease = now + livekit_config::kPreviewLease;
            }
            update_demand(joined, participant_sid, tracks, now);
            if (request_snapshot && demand_)
                notify(callbacks_.on_preview_snapshot_requested);
        }

        void PreviewTransport::handle_acknowledged(const Key& key, const livekit::UserPacket& packet) {
            const auto viewer = viewers_.find(key);
            if (viewer == viewers_.end() || viewer->second.participant_sid != packet.participant_sid())
                return;
            const auto acknowledged = decode_preview_ack(packet.payload());
            auto& pending = viewer->second.pending_frames;
            if (acknowledged && std::ranges::find(pending, *acknowledged) != pending.end())
                std::erase_if(pending, [&](uint64_t frame_id) { return frame_id <= *acknowledged; });
        }

        void PreviewTransport::handle_received(const Key& key,
                                               const livekit::UserPacket& packet,
                                               bool joined,
                                               const LiveKitTracks& tracks,
                                               Clock::time_point now) {
            const auto& identity = key.identity;
            const auto source = sources_.find(key);
            const bool requested = source != sources_.end();
            const bool regular = !is_preview_identity(identity);
            const bool active = tracks.active(identity);
            const bool streaming = !key.activity.empty() || tracks.streaming(identity);
            const bool matching_sid = !key.activity.empty()
                                          ? tracks.active(identity, packet.participant_sid())
                                          : std::ranges::any_of(tracks.all(), [&](const auto& entry) {
                                                const auto& track = entry.second;
                                                return track.identity == identity &&
                                                       track.participant_sid == packet.participant_sid() &&
                                                       track.info.source() == livekit::SCREEN_SHARE;
                                            });
            if (mode_ == LiveKitClient::Mode::PreviewOnly)
                ++counters_.image_chunks;
            if (!requested || !regular || !active || !streaming || !matching_sid) {
                if (mode_ == LiveKitClient::Mode::PreviewOnly && ++counters_.image_rejections == 1)
                    LOG_INFO() << "[preview] event=image_rejected requested=" << requested << " regular=" << regular
                               << " active=" << active << " streaming=" << streaming
                               << " matching_sid=" << matching_sid;
                return;
            }
            auto& assembly = source->second;
            if (assembly.participant_sid != packet.participant_sid()) {
                assembly.participant_sid = packet.participant_sid();
                assembly.chunks.reset();
                assembly.acknowledged_frame_id = 0;
            }
            auto jpeg = assembly.chunks.receive(packet.payload(), now);
            const auto finished = assembly.chunks.finished_frame_id();
            if (finished > assembly.acknowledged_frame_id && send_data(preview_topic(kPreviewAckTopic, key.activity),
                                                                       encode_preview_ack(finished),
                                                                       {identity},
                                                                       joined))
                assembly.acknowledged_frame_id = finished;
            if (jpeg && joined) {
                if (mode_ == LiveKitClient::Mode::PreviewOnly) {
                    ++counters_.frames;
                    counters_.jpeg_bytes += jpeg->size();
                    if (counters_.frames == 1)
                        LOG_INFO() << "[preview] event=image_assembled bytes=" << jpeg->size();
                }
                if (key.activity.empty())
                    notify(callbacks_.on_preview_frame, identity, packet.participant_sid(), *jpeg);
                else
                    notify(callbacks_.on_activity_preview_frame,
                           identity,
                           packet.participant_sid(),
                           key.activity,
                           *jpeg);
            }
        }

        void PreviewTransport::update_demand(bool joined,
                                             std::string_view participant_sid,
                                             const LiveKitTracks& tracks,
                                             Clock::time_point now) {
            std::erase_if(viewers_, [&](const auto& entry) {
                return entry.second.lease <= now || !admitted(entry.first, participant_sid, tracks) ||
                       (!is_preview_identity(entry.first.identity) &&
                        !tracks.active(entry.first.identity, entry.second.participant_sid));
            });
            const bool enabled =
                joined && std::ranges::any_of(viewers_, [](const auto& entry) { return entry.first.activity.empty(); });
            if (enabled != demand_) {
                demand_ = enabled;
                if (!enabled)
                    for (auto& [key, viewer] : viewers_)
                        if (viewer.snapshot == Snapshot::Requested)
                            viewer.snapshot = Snapshot::Retry;
                notify(callbacks_.on_preview_demand, enabled);
            }
            std::set<std::string> activities_enabled;
            if (joined)
                for (const auto& [key, viewer] : viewers_)
                    if (activity_sources_.contains(key.activity))
                        activities_enabled.insert(key.activity);
            const auto previous = std::exchange(activity_demand_, activities_enabled);
            for (const auto& activity : previous)
                if (!activities_enabled.contains(activity))
                    notify(callbacks_.on_activity_preview_demand, activity, false);
            for (const auto& activity : activities_enabled)
                if (!previous.contains(activity))
                    notify(callbacks_.on_activity_preview_demand, activity, true);
        }

        void PreviewTransport::tick(bool joined,
                                    std::string_view participant_sid,
                                    const LiveKitTracks& tracks,
                                    Clock::time_point now) {
            update_demand(joined, participant_sid, tracks, now);
            // A busy reliable channel must not consume the viewer's one snapshot.
            // Ask for a fresh frame once it drains rather than keeping old pixels.
            if (demand_ && std::ranges::any_of(viewers_, [](const auto& entry) {
                    return entry.second.snapshot == Snapshot::Retry;
                })) {
                if (const auto* channel = reliable_channel(); channel && channel->buffered_amount() == 0) {
                    for (auto& [key, viewer] : viewers_)
                        if (viewer.snapshot == Snapshot::Retry)
                            viewer.snapshot = Snapshot::Requested;
                    notify(callbacks_.on_preview_snapshot_requested);
                }
            }
            if (mode_ == LiveKitClient::Mode::PreviewOnly && ++counters_.ticks <= 5)
                log_summary();
            if (joined)
                for (const auto& [key, source] : sources_) {
                    request_preview(key, true, true, tracks);
                    if (const auto finished = source.chunks.finished_frame_id())
                        send_data(preview_topic(kPreviewAckTopic, key.activity),
                                  encode_preview_ack(finished),
                                  {key.identity},
                                  true);
                }
        }

        void PreviewTransport::set_activity_sources(std::set<std::string> activities,
                                                    bool joined,
                                                    std::string_view participant_sid,
                                                    const LiveKitTracks& tracks,
                                                    Clock::time_point now) {
            if (std::ranges::any_of(activities,
                                    [](const auto& activity) { return !valid_preview_activity(activity); }) ||
                activities == activity_sources_)
                return;
            activity_sources_ = std::move(activities);
            std::erase_if(viewers_, [this](const auto& entry) {
                return !entry.first.activity.empty() && !activity_sources_.contains(entry.first.activity);
            });
            update_demand(joined, participant_sid, tracks, now);
        }

        void PreviewTransport::submit_preview(std::string jpeg,
                                              bool joined,
                                              std::string_view participant_sid,
                                              const LiveKitTracks& tracks,
                                              Clock::time_point now) {
            submit_source({}, std::move(jpeg), joined, participant_sid, tracks, now);
        }

        void PreviewTransport::submit_preview_snapshot(std::string jpeg,
                                                       bool joined,
                                                       std::string_view participant_sid,
                                                       const LiveKitTracks& tracks,
                                                       Clock::time_point now) {
            submit_source({}, std::move(jpeg), joined, participant_sid, tracks, now, true);
        }

        void PreviewTransport::submit_activity_preview(const std::string& activity,
                                                       std::string jpeg,
                                                       bool joined,
                                                       std::string_view participant_sid,
                                                       const LiveKitTracks& tracks,
                                                       Clock::time_point now) {
            if (!activity.empty() && activity_sources_.contains(activity))
                submit_source(activity, std::move(jpeg), joined, participant_sid, tracks, now);
        }

        void PreviewTransport::stop_screen_share(bool joined,
                                                 std::string_view participant_sid,
                                                 const LiveKitTracks& tracks,
                                                 Clock::time_point now) {
            std::erase_if(viewers_, [](const auto& entry) { return entry.first.activity.empty(); });
            update_demand(joined, participant_sid, tracks, now);
        }

        void PreviewTransport::participant_disconnected(std::string_view identity, std::string_view participant_sid) {
            std::erase_if(viewers_, [&](const auto& entry) {
                return entry.first.identity == identity && entry.second.participant_sid == participant_sid;
            });
        }

        void PreviewTransport::close() {
            if (mode_ == LiveKitClient::Mode::PreviewOnly)
                log_summary();
            local_channels_.clear();
            remote_channels_.clear();
            viewers_.clear();
            sources_.clear();
            if (std::exchange(demand_, false))
                notify(callbacks_.on_preview_demand, false);
            for (const auto& activity : std::exchange(activity_demand_, {}))
                notify(callbacks_.on_activity_preview_demand, activity, false);
        }

        void PreviewTransport::submit_source(const std::string& activity,
                                             std::string jpeg,
                                             bool joined,
                                             std::string_view participant_sid,
                                             const LiveKitTracks& tracks,
                                             Clock::time_point now,
                                             bool snapshot_only) {
            update_demand(joined, participant_sid, tracks, now);
            if (activity.empty() ? !demand_
                                 : !activity_demand_.contains(activity) || !activity_sources_.contains(activity))
                return;
            std::set<std::string> recipients;
            for (const auto& [key, viewer] : viewers_)
                if (key.activity == activity && viewer.pending_frames.size() < kPreviewMaxInFlightFrames &&
                    (!snapshot_only || viewer.snapshot != Snapshot::None))
                    recipients.insert(key.identity);
            if (recipients.empty())
                return;
            const auto chunks = preview_chunks(jpeg, ++frame_id_);
            if (chunks.empty())
                return;
            for (size_t index = 0; index < chunks.size(); ++index)
                if (!send_data(preview_topic(kPreviewImageTopic, activity),
                               chunks[index],
                               recipients,
                               joined,
                               index == 0)) {
                    if (snapshot_only)
                        for (const auto& identity : recipients)
                            viewers_.at({identity, activity}).snapshot = Snapshot::Retry;
                    return;
                }
            for (const auto& identity : recipients) {
                auto& viewer = viewers_.at({identity, activity});
                viewer.pending_frames.push_back(frame_id_);
                viewer.snapshot = Snapshot::None;
            }
        }

        void PreviewTransport::log_summary() const {
            LOG_INFO() << "[preview] event=transport_summary requests=" << counters_.requests
                       << " sent=" << counters_.requests_sent << " packets=" << counters_.packets
                       << " packet_rejections=" << counters_.packet_rejections
                       << " image_chunks=" << counters_.image_chunks
                       << " image_rejections=" << counters_.image_rejections << " frames=" << counters_.frames
                       << " jpeg_bytes=" << counters_.jpeg_bytes << " sources=" << sources_.size()
                       << " local_channels=" << local_channels_.size()
                       << " remote_channels=" << remote_channels_.size();
        }
    } // namespace detail

    void LiveKitClient::Impl::create_data_channels() {
        auto pc = peers[livekit::PUBLISHER].core->current_pc();
        preview_transport.create_local_channels(*pc, [this](auto channel, bool local) {
            return observe_data_channel(std::move(channel), local);
        });
    }

    std::unique_ptr<detail::DataChannelObserver>
    LiveKitClient::Impl::observe_data_channel(webrtc::scoped_refptr<webrtc::DataChannelInterface> channel, bool local) {
        if (!channel || (channel->label() != kReliableLabel && channel->label() != kLossyLabel))
            return nullptr;
        const auto observed = channel;
        const bool reliable = channel->label() == kReliableLabel;
        if (mode == Mode::PreviewOnly)
            LOG_INFO() << "[preview] event=data_channel local=" << local << " reliable=" << reliable
                       << " state=" << static_cast<int>(channel->state())
                       << " buffered_bytes=" << channel->buffered_amount();
        return std::make_unique<detail::DataChannelObserver>(
            std::move(channel),
            guard([this, observed, local, reliable] {
                if (mode == Mode::PreviewOnly)
                    LOG_INFO() << "[preview] event=data_channel local=" << local << " reliable=" << reliable
                               << " state=" << static_cast<int>(observed->state())
                               << " buffered_bytes=" << observed->buffered_amount();
                if (state == State::Joined)
                    preview_transport.on_channel_open(tracks);
            }),
            guard([this](const std::string& bytes) {
                if (state == State::Joined || state == State::Suspended || state == State::Resuming)
                    preview_transport.receive_data(bytes,
                                                   state == State::Joined,
                                                   participant_sid,
                                                   tracks,
                                                   can_send_screen_preview(),
                                                   Clock::now());
            }),
            mode == Mode::PreviewOnly);
    }

    bool LiveKitClient::Impl::can_send_screen_preview() const { return publications.has_published_screen(); }

    void LiveKitClient::Impl::preview(std::string identity, bool enabled) {
        preview_transport.set_preview({std::move(identity), {}}, enabled, state == State::Joined, tracks);
    }

    void LiveKitClient::Impl::activity_preview(std::string identity, std::string activity, bool enabled) {
        if (detail::valid_preview_activity(activity))
            preview_transport.set_preview({std::move(identity), std::move(activity)},
                                          enabled,
                                          state == State::Joined,
                                          tracks);
    }

    void LiveKitClient::Impl::preview_tick() {
        preview_transport.tick(state == State::Joined, participant_sid, tracks, Clock::now());
        after(livekit_config::kPreviewRenewInterval, [this] { preview_tick(); });
    }

    void LiveKitClient::Impl::submit_preview(std::string jpeg) {
        preview_transport.submit_preview(std::move(jpeg),
                                         state == State::Joined,
                                         participant_sid,
                                         tracks,
                                         Clock::now());
    }

    void LiveKitClient::Impl::submit_preview_snapshot(std::string jpeg) {
        preview_transport.submit_preview_snapshot(std::move(jpeg),
                                                  state == State::Joined,
                                                  participant_sid,
                                                  tracks,
                                                  Clock::now());
    }

    void LiveKitClient::Impl::set_activity_preview_sources(std::set<std::string> activities) {
        preview_transport.set_activity_sources(std::move(activities),
                                               state == State::Joined,
                                               participant_sid,
                                               tracks,
                                               Clock::now());
    }

    void LiveKitClient::Impl::submit_activity_preview(std::string activity, std::string jpeg) {
        preview_transport.submit_activity_preview(activity,
                                                  std::move(jpeg),
                                                  state == State::Joined,
                                                  participant_sid,
                                                  tracks,
                                                  Clock::now());
    }
} // namespace driscord::media
