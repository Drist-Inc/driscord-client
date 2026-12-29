#include "media/audio/playback/notification_mixer.hpp"
#include "media/livekit_client_internal.hpp"
#include "media/media_config.hpp"
#include "media/proxy_allocator.hpp"

#include "media/video/camera/capture.hpp"
#include "media/video/camera/video_source.hpp"
#include "media/video/codecs/factory.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/screen/capture.hpp"
#include "media/video/screen/playout.hpp"
#include "media/video/screen/video_source.hpp"
#include "utils/log.hpp"

#include "api/candidate.h"
#include "p2p/base/port_allocator.h"

#include <rfl/json.hpp>

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>

namespace driscord::media {
    namespace {
        using detail::PeerConnectionCore;
        using utils::notify;

        bool loopback_endpoint(std::string_view url) {
            const auto scheme = url.find("://");
            if (scheme == std::string_view::npos)
                return false;
            auto authority = url.substr(scheme + 3);
            authority = authority.substr(0, authority.find_first_of("/?#"));
            const auto host_end = authority.starts_with('[') ? authority.find(']') + 1 : authority.find(':');
            const auto host = authority.substr(0, host_end);
            return host == "127.0.0.1" || host == "localhost" || host == "[::1]";
        }

        struct IceCandidate {
            std::string candidate;
            std::optional<std::string> sdpMid;
            std::optional<int> sdpMLineIndex;
        };

        constexpr unsigned kCandidateTraceLimit = 16;

        const char* mode_label(LiveKitClient::Mode mode) {
            switch (mode) {
                case LiveKitClient::Mode::Call:
                    return "call";
                case LiveKitClient::Mode::PreviewOnly:
                    return "preview";
            }
            LOG_ERROR() << "LiveKit: unknown mode " << static_cast<int>(mode);
            return "unknown";
        }

        void log_candidate(LiveKitClient::Mode mode,
                           livekit::SignalTarget target,
                           bool local,
                           unsigned index,
                           std::string_view text,
                           const char* result) {
            if (mode != LiveKitClient::Mode::PreviewOnly)
                return;
            const auto parsed = webrtc::Candidate::ParseCandidateString(text);
            const auto* candidate = parsed.ok() ? &parsed.value() : nullptr;
            const char* protocol = "other";
            const char* type = "other";
            const char* tcp_type = "other";
            const char* family = "other";
            if (candidate) {
                if (candidate->protocol() == "tcp")
                    protocol = "tcp";
                else if (candidate->protocol() == "udp")
                    protocol = "udp";
                if (candidate->is_local())
                    type = "host";
                else if (candidate->is_stun())
                    type = "srflx";
                else if (candidate->is_prflx())
                    type = "prflx";
                else if (candidate->is_relay())
                    type = "relay";
                if (candidate->tcptype() == "active")
                    tcp_type = "active";
                else if (candidate->tcptype() == "passive")
                    tcp_type = "passive";
                else if (candidate->tcptype() == "so")
                    tcp_type = "simultaneous";
                else if (candidate->tcptype().empty())
                    tcp_type = "none";
                if (candidate->address().family() == AF_INET)
                    family = "ipv4";
                else if (candidate->address().family() == AF_INET6)
                    family = "ipv6";
            }
            LOG_INFO() << "[preview] event=ice_candidate mode=" << mode_label(mode)
                       << " target=" << static_cast<int>(target) << " local=" << local << " index=" << index
                       << " protocol=" << protocol << " type=" << type << " tcp_type=" << tcp_type
                       << " family=" << family
                       << " address_loopback=" << (candidate && candidate->address().IsLoopbackIP())
                       << " parsed=" << parsed.ok() << " result=" << result;
        }

        void log_description_candidates(LiveKitClient::Mode mode,
                                        livekit::SignalTarget target,
                                        unsigned& count,
                                        std::string_view sdp) {
            while (!sdp.empty() && count < kCandidateTraceLimit) {
                const auto end = sdp.find('\n');
                auto line = sdp.substr(0, end);
                sdp = end == std::string_view::npos ? std::string_view{} : sdp.substr(end + 1);
                if (line.ends_with('\r'))
                    line.remove_suffix(1);
                if (line.starts_with("a=candidate:"))
                    log_candidate(mode, target, false, ++count, line.substr(2), "description");
            }
        }

        webrtc::PeerConnectionInterface::RTCConfiguration
        ice_configuration(const google::protobuf::RepeatedPtrField<livekit::ICEServer>& servers,
                          const livekit::ClientConfiguration& client,
                          const std::optional<CallProxy>& proxy) {
            webrtc::PeerConnectionInterface::RTCConfiguration config;
            for (const auto& server : servers) {
                webrtc::PeerConnectionInterface::IceServer entry;
                for (const auto& url : server.urls()) {
                    if (proxy &&
                        !(url.starts_with("turns:") || (url.starts_with("turn:") && url.ends_with("?transport=tcp"))))
                        continue;
                    entry.urls.push_back(url);
                }
                if (entry.urls.empty())
                    continue;
                entry.username = server.username();
                entry.password = server.credential();
                config.servers.push_back(std::move(entry));
            }
            if (client.force_relay() == livekit::ClientConfigSetting::ENABLED) {
                config.type = webrtc::PeerConnectionInterface::kRelay;
            }
            return config;
        }

        void drop_previews(google::protobuf::RepeatedPtrField<livekit::ParticipantInfo>& participants) {
            for (int index = participants.size(); index-- > 0;)
                if (detail::is_preview_identity(participants.Get(index).identity()))
                    participants.DeleteSubrange(index, 1);
        }

        LiveKitPort::FrameSize frame_size(const VideoFrameView& frame) {
            return std::visit(
                [](const auto& view) {
                    if constexpr (std::is_same_v<std::decay_t<decltype(view)>, BgraVideoFrameView>)
                        return LiveKitPort::FrameSize{view.width, view.height, view.width, view.height, {}};
                    else
                        return LiveKitPort::FrameSize{view.encoded_width > 0 ? view.encoded_width : view.width,
                                                      view.encoded_height > 0 ? view.encoded_height : view.height,
                                                      view.width,
                                                      view.height,
                                                      {}};
                },
                frame);
        }
    } // namespace

    LiveKitClient::Impl::Impl(std::shared_ptr<WebRtcRuntime::Impl> runtime_value,
                              std::shared_ptr<SignalingSocket> socket,
                              Callbacks callbacks_value,
                              Mode mode_value,
                              std::optional<CallProxy> proxy_value)
        : runtime(std::move(runtime_value))
        , playback_session(runtime->playback->new_session())
        , callbacks(std::move(callbacks_value))
        , mode(mode_value)
        , proxy(std::move(proxy_value))
        , inbox(std::make_shared<utils::WorkerInbox>(worker))
        , signal(socket,
                 {.on_response = guard([this](std::uint64_t attempt, const livekit::SignalResponse& response) {
                      if (attempt == signal_attempt)
                          receive(response);
                  }),
                  .on_closed = guard([this](std::uint64_t attempt, const signaling::SignalClient::Closed& value) {
                      if (attempt == signal_attempt)
                          closed(value);
                  }),
                  .on_token_refreshed = guard([this](std::uint64_t attempt, std::string token) {
                      if (attempt == signal_attempt)
                          notify(callbacks.on_token_refreshed, std::move(token));
                  })})
        , publications({
              .on_error = [this](std::string message) { error(std::move(message)); },
              .on_published = callbacks.on_published,
              .on_publish_failed = callbacks.on_publish_failed,
              .on_screen_share_stopped =
                  [this] {
                      preview_transport.stop_screen_share(state == State::Joined,
                                                          participant_sid,
                                                          tracks,
                                                          Clock::now());
                  },
          })
        , preview_transport(mode,
                            {
                                .on_preview_demand = callbacks.on_preview_demand,
                                .on_preview_snapshot_requested = callbacks.on_preview_snapshot_requested,
                                .on_preview_frame = callbacks.on_preview_frame,
                                .on_activity_preview_demand = callbacks.on_activity_preview_demand,
                                .on_activity_preview_frame = callbacks.on_activity_preview_frame,
                                .on_negotiate_needed =
                                    [this] {
                                        if (!publications.negotiation_started())
                                            negotiate();
                                    },
                                .on_error = [this](std::string message) { error(std::move(message)); },
                            }) {
        if (!runtime->microphone_source || !socket) {
            throw std::invalid_argument("LiveKit requires track audio routing and a signaling socket");
        }
    }

    LiveKitClient::Impl::~Impl() {
        assert(!worker.on_worker_thread());
        inbox->close();
        const bool closed_on_worker = worker.run_and_wait([this] { close(); });
        worker.stop();
        if (!closed_on_worker) {
            close();
        }
    }

    void LiveKitClient::Impl::error(std::string message) {
        LOG_WARNING() << "LiveKit: " << message;
        notify(callbacks.on_error, message);
    }

    void LiveKitClient::Impl::connect(std::string url_value, std::string token_value) {
        if (state != State::Idle) {
            LOG_ERROR() << "LiveKit connect on a client in state " << static_cast<int>(state);
            return;
        }
        enabled_publish_codecs.clear();
        loopback = loopback_endpoint(url_value);
        LOG_INFO() << "Media session event=connect_begin instance=" << this << " mode=" << mode_label(mode);
        state = State::Joining;
        if (mode == Mode::Call && playback == Playback::Active)
            runtime->playback->select(playback_session);
        signal.join(std::move(url_value), std::move(token_value), ++signal_attempt);
    }

    void LiveKitClient::Impl::disconnect() {
        signal.disconnect();
        close();
    }

    void LiveKitClient::Impl::set_auxiliary_mode() {
        if (state == State::Idle) {
            mode = Mode::PreviewOnly;
            auxiliary_video = true;
            preview_transport.set_mode(mode);
        }
    }

    void LiveKitClient::Impl::resume() {
        if (state == State::Closed)
            return;
        if (participant_sid.empty() || !peers[livekit::PUBLISHER].core) {
            request_rejoin("LiveKit resume requires an existing room");
            return;
        }
        latest_stats.reset();
        state = State::Resuming;
        ready_wait = 0;
        transport_connected = false;
        reset_subscriber_negotiation();
        for (auto& peer : peers) {
            peer.described = false;
            peer.candidates.clear();
        }
        resume_wait = 0;
        signal.resume(participant_sid, ++signal_attempt, std::exchange(resume_reason, livekit::RR_UNKNOWN));
    }

    void LiveKitClient::Impl::close() {
        if (state == State::Closed) {
            return;
        }
        const auto started = utils::MetricsClock::now();
        LOG_INFO() << "Media session event=close_begin instance=" << this << " call_id=" << participant_sid
                   << " publications=" << publications.count() << " remote_tracks=" << remotes.size();
        const bool opened = peers[livekit::PUBLISHER].core && peers[livekit::SUBSCRIBER].core;
        state = State::Closed;
        runtime->playback->release(playback_session);
        latest_stats.reset();
        ready_wait = 0;
        transport_connected = false;
        ++subscriber_generation;
        reset_subscriber_negotiation();
        voice_server_region.clear();
        enabled_publish_codecs.clear();
        publications.update_capture_diagnostics(false);
        if (mode == Mode::Call && opened) {
            runtime->session_closed();
        }
        for (auto& [receiver, remote] : remotes) {
            if (remote.video)
                remote.video->close();
            if (remote.audio)
                remote.audio->close();
        }
        remotes.clear();
        screen_fallbacks.clear();
        audio_receivers_by_key.clear();
        preview_transport.close();
        for (auto& peer : peers) {
            if (peer.core) {
                peer.core->close();
                peer.core.reset();
            }
        }
        publications.clear();
        publications.set_call_id({});
        LOG_INFO() << "Media session event=close_complete instance=" << this << " call_id=" << participant_sid
                   << " attempt=" << callbacks.attempt << " playback_session=" << playback_session
                   << " first_decoded_ms=" << first_decoded_ms.load()
                   << " first_selected_ms=" << first_selected_ms.load()
                   << " last_selected_ms=" << last_selected_ms.load() << " duration_ms="
                   << std::chrono::duration<double, std::milli>(utils::MetricsClock::now() - started).count();
    }

    bool LiveKitClient::Impl::open_peer(livekit::SignalTarget target,
                                        const webrtc::PeerConnectionInterface::RTCConfiguration& config) {
        const auto generation = target == livekit::SUBSCRIBER ? ++subscriber_generation : 0;
        auto core = std::make_shared<PeerConnectionCore>(
            target == livekit::PUBLISHER ? "LiveKit publisher" : "LiveKit subscriber",
            PeerConnectionCore::Callbacks{
                .on_local_description = guard([this, target, generation](std::string sdp, std::uint32_t id) {
                    local_description(target, std::move(sdp), id, generation);
                }),
                .on_candidate = guard([this, target](std::string candidate, std::string mid) {
                    send_candidate(target, std::move(candidate), std::move(mid));
                }),
                .on_state = guard([this, target](MediaConnectionState value) {
                    const auto pc = peers[target].core ? peers[target].core->current_pc() : nullptr;
                    LOG_INFO() << "[preview] event=peer_state mode=" << mode_label(mode)
                               << " target=" << static_cast<int>(target) << " state=" << static_cast<int>(value)
                               << " ice=" << (pc ? static_cast<int>(pc->ice_connection_state()) : -1)
                               << " gathering=" << (pc ? static_cast<int>(pc->ice_gathering_state()) : -1);
                    if (value == MediaConnectionState::Connected) {
                        update_readiness();
                    } else {
                        transport_connected = false;
                        notify(callbacks.on_connection_state, value);
                    }
                    if (value == MediaConnectionState::Failed && state == State::Joined) {
                        resume_reason =
                            target == livekit::PUBLISHER ? livekit::RR_PUBLISHER_FAILED : livekit::RR_SUBSCRIBER_FAILED;
                        lost(std::nullopt);
                    }
                }),
                .on_ice_state = guard([this, target](webrtc::PeerConnectionInterface::IceConnectionState value) {
                    const auto pc = peers[target].core ? peers[target].core->current_pc() : nullptr;
                    LOG_INFO() << "[preview] event=ice_state mode=" << mode_label(mode)
                               << " target=" << static_cast<int>(target) << " ice=" << static_cast<int>(value)
                               << " state=" << (pc ? static_cast<int>(pc->peer_connection_state()) : -1)
                               << " gathering=" << (pc ? static_cast<int>(pc->ice_gathering_state()) : -1);
                    if (value == webrtc::PeerConnectionInterface::kIceConnectionConnected ||
                        value == webrtc::PeerConnectionInterface::kIceConnectionCompleted) {
                        update_readiness();
                    }
                }),
                .on_error = guard([this](std::string message) { error(std::move(message)); }),
                .on_track =
                    [this, target, generation, inbox = inbox](
                        webrtc::scoped_refptr<webrtc::RtpTransceiverInterface> transceiver) {
                        if (target != livekit::SUBSCRIBER)
                            return;
                        auto receiver = transceiver->receiver();
                        if (auto audio = detail::as_audio_track(receiver->track()))
                            audio->set_enabled(false);
                        inbox->post([this, generation, receiver = std::move(receiver)]() mutable {
                            if (state != State::Closed && generation == subscriber_generation)
                                on_track(std::move(receiver));
                        });
                    },
                .on_description_applied = guard(
                    [this, target, generation](std::uint32_t id) { description_applied(target, id, generation); }),
                .on_description_failed = guard([this, target, generation](std::uint32_t id, std::string message) {
                    description_failed(target, id, generation, std::move(message));
                }),
                .on_remove_track = guard([this](webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver) {
                    remove_receiver(std::move(receiver));
                }),
                .on_data_channel = guard([this](webrtc::scoped_refptr<webrtc::DataChannelInterface> channel) {
                    preview_transport.add_remote_channel(std::move(channel), [this](auto dc, bool local) {
                        return observe_data_channel(std::move(dc), local);
                    });
                }),
            });
        runtime->ensure_peer_connection_factory();
        const bool opened = runtime->signaling_thread->BlockingCall([&] {
            webrtc::PeerConnectionFactoryInterface::Options options;
            if (loopback)
                options.network_ignore_mask &= ~webrtc::ADAPTER_TYPE_LOOPBACK;
            runtime->factory->SetOptions(options);
            return core->open(
                *runtime->factory,
                runtime->signaling_thread.get(),
                config,
                target == livekit::PUBLISHER ? std::optional<int>(stream_defaults::kStartPublisherBitrateBps)
                                             : std::nullopt,
                proxy ? detail::make_proxy_allocator(runtime->env, *runtime->network_thread->socketserver(), *proxy)
                      : nullptr);
        });
        if (!opened) {
            return false;
        }
        peers[target].core = std::move(core);
        if (target == livekit::PUBLISHER) {
            publications.reset_publisher_budget();
        } else {
            subscriber_negotiation.reset_all();
        }
        return true;
    }

    bool LiveKitClient::Impl::server_supports_publish_codec(std::string_view mime) const {
        std::string lower(mime);
        std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return std::tolower(c); });
        return enabled_publish_codecs.contains(lower);
    }

    void LiveKitClient::Impl::joined(const livekit::JoinResponse& response) {
        if (state != State::Joining) {
            return;
        }
        enabled_publish_codecs.clear();
        for (const auto& codec : response.enabled_publish_codecs()) {
            std::string mime = codec.mime();
            std::ranges::transform(mime, mime.begin(), [](unsigned char c) { return std::tolower(c); });
            if (!mime.empty())
                enabled_publish_codecs.insert(std::move(mime));
        }
        participant_sid = response.participant().sid();
        publications.set_call_id(participant_sid);
        LOG_INFO() << "Media session event=joined instance=" << this << " call_id=" << participant_sid
                   << " room_id=" << response.room().sid() << " hardware_owner=" << runtime->hardware_video.get();
        auto config = ice_configuration(response.ice_servers(), response.client_configuration(), proxy);
        // Binding sockets for all interface pairs can stall reception on the shared
        // network thread. Only reuse direct UDP when both current transports use it.
        if (!proxy && (playback == Playback::Standby || playback == Playback::StandbyIPv4) &&
            config.type != webrtc::PeerConnectionInterface::kRelay) {
            // Even with adapter enumeration disabled, WebRTC binds one socket per address family.
            if (playback == Playback::StandbyIPv4)
                config.max_ipv6_networks = 0;
            config.tcp_candidate_policy = webrtc::PeerConnectionInterface::kTcpCandidatePolicyDisabled;
            config.set_port_allocator_flags(config.port_allocator_flags() |
                                            webrtc::PORTALLOCATOR_DISABLE_ADAPTER_ENUMERATION);
        }
        if (!open_peer(livekit::PUBLISHER, config) || !open_peer(livekit::SUBSCRIBER, config)) {
            close();
            signal.disconnect();
            error("LiveKit PeerConnection creation failed");
            notify(callbacks.on_closed, std::nullopt);
            return;
        }
        state = State::Joined;
        schedule_maintenance();
        voice_server_region = response.server_info().region();
        tracks.update(response.participant(), participant_sid);
        update_participants(response.other_participants(), nullptr);
        if (mode == Mode::Call)
            runtime->session_opened();
        create_data_channels();
        auto shown = response;
        drop_previews(*shown.mutable_other_participants());
        notify(callbacks.on_joined, shown);
        send_voice();
        send_publications();
        if (response.fast_publish() || !response.subscriber_primary()) {
            negotiate();
        }
        await_ready();
        preview_tick();
    }

    void LiveKitClient::Impl::receive(const livekit::SignalResponse& response) {
        using Response = livekit::SignalResponse;
        switch (response.message_case()) {
            case Response::kJoin:
                return joined(response.join());
            case Response::kOffer:
                return apply_subscriber_offer(response.offer());
            case Response::kAnswer:
                return apply_publisher_answer(response.answer());
            case Response::kTrickle:
                return trickle(response.trickle());
            case Response::kUpdate:
                return participants_updated(response.update());
            case Response::kTrackPublished:
                return published(response.track_published());
            case Response::kSubscribedQualityUpdate:
                return dynacast(response.subscribed_quality_update());
            case Response::kReconnect:
                return resumed(response.reconnect());
            case Response::kLeave:
                return left(response.leave());
            case Response::kConnectionQuality:
                return notify(callbacks.on_quality, response.connection_quality());
            case Response::kStreamStateUpdate:
                return stream_states(response.stream_state_update());
            case Response::kMute:
                return muted_by_server(response.mute());
            case Response::kTrackUnpublished:
                return unpublished(response.track_unpublished());
            case Response::kSubscriptionResponse:
                return subscription_answered(response.subscription_response());
            case Response::kRequestResponse:
                return request_answered(response.request_response());
            case Response::kRefreshToken:
                notify(callbacks.on_token_refreshed, response.refresh_token());
                return;
            case Response::kSpeakersChanged:
            case Response::kRoomUpdate:
            case Response::kSubscriptionPermissionUpdate:
            case Response::kPong:
            case Response::kPongResp:
            case Response::kTrackSubscribed:
            case Response::kRoomMoved:
            case Response::kMediaSectionsRequirement:
            case Response::kSubscribedAudioCodecUpdate:
            case Response::kPublishDataTrackResponse:
            case Response::kUnpublishDataTrackResponse:
            case Response::kDataTrackSubscriberHandles:
            case Response::kStoreDataBlobResponse:
            case Response::kGetDataBlobResponse:
            case Response::MESSAGE_NOT_SET:
                return;
        }
        LOG_ERROR() << "LiveKit: unknown signal response " << static_cast<int>(response.message_case());
    }

    void LiveKitClient::Impl::request_rejoin(std::string reason) {
        if (state == State::Closed)
            return;
        error(std::move(reason));
        state = State::Suspended;
        latest_stats.reset();
        ready_wait = 0;
        transport_connected = false;
        reset_subscriber_negotiation();
        preview_transport.update_demand(false, participant_sid, tracks, Clock::now());
        livekit::LeaveRequest leave;
        leave.set_reason(livekit::STATE_MISMATCH);
        leave.set_action(livekit::LeaveRequest::RECONNECT);
        notify(callbacks.on_leave, leave);
    }

    void LiveKitClient::Impl::closed(const signaling::SignalClient::Closed& value) {
        using Reason = signaling::SignalClient::Closed::Reason;
        if (value.reason == Reason::Local || value.reason == Reason::ServerLeave)
            return;
        if (value.reason == Reason::Transport || value.reason == Reason::Timeout)
            resume_reason = livekit::RR_SIGNAL_DISCONNECTED;
        lost(value.http_status);
    }

    void LiveKitClient::Impl::lost(std::optional<int> http_status) {
        if (state == State::Closed)
            return;
        state = State::Suspended;
        latest_stats.reset();
        transport_connected = false;
        reset_subscriber_negotiation();
        preview_transport.update_demand(false, participant_sid, tracks, Clock::now());
        ready_wait = 0;
        resume_wait = 0;
        notify(callbacks.on_closed, http_status);
    }

    void LiveKitClient::Impl::left(const livekit::LeaveRequest& value) {
        if (state == State::Closed)
            return;
        if (state == State::Joined && value.reason() == livekit::MIGRATION &&
            value.action() == livekit::LeaveRequest::RECONNECT) {
            // Non-destructive live migration: keep media joined while
            // Session establishes a standby client on the target node.
            notify(callbacks.on_leave, value);
            return;
        }
        state = State::Suspended;
        latest_stats.reset();
        ready_wait = 0;
        transport_connected = false;
        reset_subscriber_negotiation();
        preview_transport.update_demand(false, participant_sid, tracks, Clock::now());
        notify(callbacks.on_leave, value);
    }

    void LiveKitClient::Impl::reset_subscriber_negotiation() { subscriber_negotiation.reset_in_flight(); }

    void LiveKitClient::Impl::apply_subscriber_offer(const livekit::SessionDescription& offer) {
        if (state != State::Joined || !peers[livekit::SUBSCRIBER].core) {
            return;
        }
        transport_connected = false;
        subscriber_negotiation.enqueue(offer);
        start_next_subscriber_offer();
    }

    void LiveKitClient::Impl::start_next_subscriber_offer() {
        if (state != State::Joined || !peers[livekit::SUBSCRIBER].core) {
            return;
        }
        const auto* active = subscriber_negotiation.begin_next();
        if (!active) {
            return;
        }
        log_description_candidates(mode,
                                   livekit::SUBSCRIBER,
                                   peers[livekit::SUBSCRIBER].remote_candidates,
                                   active->offer.sdp());
        peers[livekit::SUBSCRIBER].core->apply_offer(active->offer.sdp(), active->serial);
    }

    void LiveKitClient::Impl::apply_publisher_answer(const livekit::SessionDescription& answer) {
        if (state != State::Joined || !peers[livekit::PUBLISHER].core) {
            return;
        }
        const auto local_serial = publications.accept_answer(answer.id(), answer.sdp());
        if (!local_serial) {
            return;
        }
        log_description_candidates(mode, livekit::PUBLISHER, peers[livekit::PUBLISHER].remote_candidates, answer.sdp());
        peers[livekit::PUBLISHER].core->apply_answer(answer.sdp(), *local_serial);
    }

    void LiveKitClient::Impl::local_description(livekit::SignalTarget target,
                                                std::string sdp,
                                                std::uint32_t id,
                                                std::uint64_t generation) {
        if (state != State::Joined) {
            return;
        }
        if (target == livekit::SUBSCRIBER) {
            if (generation != subscriber_generation || !subscriber_negotiation.expects(id)) {
                return;
            }
        } else if (!publications.expects_local_description(id)) {
            return;
        }
        livekit::SignalRequest request;
        const std::uint32_t wire_id = target == livekit::PUBLISHER ? id : subscriber_negotiation.active_wire_id();
        if (mode == Mode::PreviewOnly)
            LOG_INFO() << "[preview] event=local_description target=" << static_cast<int>(target)
                       << " serial=" << wire_id << " bytes=" << sdp.size();
        auto* description = target == livekit::PUBLISHER ? request.mutable_offer() : request.mutable_answer();
        description->set_type(target == livekit::PUBLISHER ? "offer" : "answer");
        description->set_sdp(std::move(sdp));
        description->set_id(wire_id);
        if (target == livekit::SUBSCRIBER) {
            subscriber_negotiation.complete_active(id, *description);
        } else {
            publications.mark_offer_sent(id);
        }
        signal.send(std::move(request));
        update_readiness();
        if (target == livekit::SUBSCRIBER) {
            // Only re-subscribe after answering the offer that removed the old receiver.
            bool retry = false;
            const auto now = Clock::now();
            for (auto& [sid, fallback] : screen_fallbacks) {
                if (fallback.answered(now, remote_generation))
                    retry = true;
            }
            if (retry)
                reconcile_subscriptions();
            start_next_subscriber_offer();
        }
    }

    void
    LiveKitClient::Impl::description_applied(livekit::SignalTarget target, std::uint32_t id, std::uint64_t generation) {
        if (state != State::Joined) {
            return;
        }
        if (target == livekit::SUBSCRIBER) {
            if (generation != subscriber_generation || !subscriber_negotiation.expects(id)) {
                return;
            }
            auto& peer = peers[target];
            peer.described = true;
            if (mode == Mode::PreviewOnly)
                LOG_INFO() << "[preview] event=description_applied target=" << static_cast<int>(target);
            for (const auto& candidate : std::exchange(peer.candidates, {})) {
                trickle(candidate);
            }
            if (peer.core->current_pc()->signaling_state() !=
                webrtc::PeerConnectionInterface::SignalingState::kHaveRemoteOffer) {
                subscriber_negotiation.drop_active(id);
                start_next_subscriber_offer();
                return;
            }
            prefer_receive_codecs();
            peer.core->negotiate(id);
            return;
        }
        const auto answer = publications.accept_applied_answer(id);
        if (answer == detail::PublisherNegotiation::AnswerResult::Ignored) {
            return;
        }
        auto& peer = peers[target];
        peer.described = true;
        if (mode == Mode::PreviewOnly)
            LOG_INFO() << "[preview] event=description_applied target=" << static_cast<int>(target);
        for (const auto& candidate : std::exchange(peer.candidates, {})) {
            trickle(candidate);
        }
        const auto finished = publications.finish_answer(*runtime, peer.core->current_pc().get());
        if (answer == detail::PublisherNegotiation::AnswerResult::NegotiateAgain || finished.negotiate) {
            negotiate();
        }
        if (finished.send_more) {
            send_publications();
        }
        update_readiness();
    }

    void LiveKitClient::Impl::description_failed(livekit::SignalTarget target,
                                                 std::uint32_t id,
                                                 std::uint64_t generation,
                                                 std::string message) {
        if (state != State::Joined) {
            return;
        }
        if (target == livekit::SUBSCRIBER) {
            if (generation != subscriber_generation || !subscriber_negotiation.expects(id)) {
                return;
            }
        } else if (!publications.expects_local_description(id)) {
            return;
        }
        request_rejoin(std::move(message));
    }

    bool LiveKitClient::Impl::transport_ready() const {
        if (state != State::Joined)
            return false;
        if (!publications.ready_for_transport())
            return false;
        if (publications.has_live() && !peer_connected(livekit::PUBLISHER))
            return false;
        if (!subscriber_negotiation.idle())
            return false;
        return peer_connected(livekit::SUBSCRIBER);
    }

    void LiveKitClient::Impl::update_readiness() {
        finish_ready();
        finish_resume();
        if (transport_ready()) {
            if (!transport_connected) {
                transport_connected = true;
                notify(callbacks.on_connection_state, MediaConnectionState::Connected);
            }
        } else {
            transport_connected = false;
        }
    }

    void LiveKitClient::Impl::prefer_receive_codecs() {
        runtime->ensure_peer_connection_factory();
        const detail::ReceiveCodecPolicy policy{
            .preferred_receive_codec = runtime->preferred_receive_codec,
            .prefer_h264_for_av1 =
                !runtime->preferred_receive_codec && detail::prefers_h264_receive(*runtime->hardware_video),
            .can_hybrid_tile = runtime->hardware_video->supports_hybrid_tile(),
            .avoid_hybrid_tile = avoid_hybrid_tile,
        };
        const auto capabilities = runtime->factory->GetRtpReceiverCapabilities(webrtc::MediaType::VIDEO).codecs;
        for (const auto& transceiver : peers[livekit::SUBSCRIBER].core->current_pc()->GetTransceivers()) {
            if (transceiver->media_type() != webrtc::MediaType::VIDEO)
                continue;
            const auto receiver = transceiver->receiver();
            const auto* track = tracks.resolve(receiver->stream_ids(), receiver->track()->id());
            const auto fallback = track ? screen_fallbacks.find(track->info.sid()) : screen_fallbacks.end();
            auto codecs =
                detail::select_receive_video_codecs(capabilities,
                                                    track,
                                                    fallback != screen_fallbacks.end() ? &fallback->second : nullptr,
                                                    policy);
            if (const auto failure = transceiver->SetCodecPreferences(codecs); !failure.ok())
                error(detail::rtc_error_message("LiveKit receive codec preference", failure));
        }
    }

    void LiveKitClient::Impl::trickle(const livekit::TrickleRequest& request) {
        const auto target = request.target();
        if ((target != livekit::PUBLISHER && target != livekit::SUBSCRIBER) || !peers[target].core) {
            return;
        }
        if (request.final() && request.candidateinit().empty()) {
            return;
        }
        auto& peer = peers[target];
        if (!peer.described) {
            if (peer.candidates.size() < livekit_config::kMaxPendingCandidates) {
                peer.candidates.push_back(request);
            } else {
                error("LiveKit ICE candidate queue exceeded");
            }
            return;
        }
        const auto candidate = rfl::json::read<IceCandidate>(request.candidateinit());
        if (request.final() && candidate && candidate->candidate.empty()) {
            return;
        }
        if (!candidate || (!candidate->sdpMid && !candidate->sdpMLineIndex)) {
            if (++peer.remote_candidates <= kCandidateTraceLimit)
                log_candidate(mode, target, false, peer.remote_candidates, {}, "invalid_json");
            error("Invalid LiveKit ICE candidate");
            return;
        }
        if (!candidate->candidate.empty()) {
            if (++peer.remote_candidates <= kCandidateTraceLimit)
                log_candidate(mode, target, false, peer.remote_candidates, candidate->candidate, "queued");
            peer.core->add_remote_candidate(candidate->candidate,
                                            candidate->sdpMid.value_or(""),
                                            candidate->sdpMLineIndex.value_or(-1));
        }
    }

    void LiveKitClient::Impl::send_candidate(livekit::SignalTarget target, std::string candidate, std::string mid) {
        if (state != State::Joined) {
            return;
        }
        auto& peer = peers[target];
        if (++peer.local_candidates <= kCandidateTraceLimit)
            log_candidate(mode, target, true, peer.local_candidates, candidate, "queued");
        livekit::SignalRequest request;
        request.mutable_trickle()->set_target(target);
        request.mutable_trickle()->set_candidateinit(
            rfl::json::write(IceCandidate{std::move(candidate), std::move(mid), std::nullopt}));
        signal.send(std::move(request));
    }

    void LiveKitClient::Impl::negotiate() {
        if (state != State::Joined || !peers[livekit::PUBLISHER].core) {
            return;
        }
        transport_connected = false;
        const auto next = publications.begin_offer();
        if (!next) {
            return;
        }
        const auto serial = *next;
        peers[livekit::PUBLISHER].core->negotiate(serial);
        after(livekit_config::kNegotiationTimeout, [this, serial] {
            if (state == State::Joined && publications.offer_pending(serial))
                request_rejoin("LiveKit publisher answer timed out");
        });
    }

    void LiveKitClient::Impl::participants_updated(const livekit::ParticipantUpdate& update) {
        livekit::ParticipantUpdate accepted;
        update_participants(update.participants(), accepted.mutable_participants());
        if (!accepted.participants().empty())
            notify(callbacks.on_participants, accepted);
    }

    void LiveKitClient::Impl::update_participants(
        const google::protobuf::RepeatedPtrField<livekit::ParticipantInfo>& participants,
        google::protobuf::RepeatedPtrField<livekit::ParticipantInfo>* accepted) {
        for (const auto& participant : participants) {
            if (detail::is_preview_identity(participant.identity())) {
                if (participant.state() == livekit::ParticipantInfo::DISCONNECTED)
                    preview_transport.participant_disconnected(participant.identity(), participant.sid());
                continue;
            }
            if (tracks.update(participant, participant_sid) && accepted)
                *accepted->Add() = participant;
        }
        std::erase_if(settings, [this](const auto& entry) { return !tracks.find(entry.first); });
        std::erase_if(screen_fallbacks, [this](const auto& entry) { return !tracks.find(entry.first); });
        reconcile_subscriptions();
        preview_transport.update_demand(state == State::Joined, participant_sid, tracks, Clock::now());
    }

    void LiveKitClient::Impl::retry_screen_with_h264(std::string sid) {
        const auto* track = tracks.find(sid);
        if (state != State::Joined || runtime->preferred_receive_codec || !subscriptions.contains(sid) ||
            !detail::screen_advertises_codec(track, "video/H264") ||
            !detail::screen_advertises_codec(track, "video/HYBRIDTILE1") ||
            !screen_fallbacks.try_emplace(sid, Clock::now()).second)
            return;

        LOG_INFO() << "LiveKit receive event=screen_decode_overload sid=" << sid << " fallback=H264";
        // LiveKit coalesces subscription requests. Keep the watch and screen audio
        // intact while the server removes just this video sender.
        reconcile_subscriptions();
    }

    void LiveKitClient::Impl::set_avoid_hybrid_tile(bool avoid) {
        const bool enabled = avoid && !avoid_hybrid_tile;
        avoid_hybrid_tile = avoid;
        if (enabled)
            apply_avoid_hybrid_tile();
    }

    void LiveKitClient::Impl::apply_avoid_hybrid_tile(const Stats* current_stats) {
        if (state != State::Joined || runtime->preferred_receive_codec)
            return;
        const Stats* active_stats = current_stats ? current_stats : (latest_stats ? &*latest_stats : nullptr);
        std::vector<std::string> switch_sids;
        const auto now = Clock::now();
        for (const auto& [sid, track] : tracks.all()) {
            if (!subscriptions.contains(sid) || screen_fallbacks.contains(sid))
                continue;
            if (!detail::screen_advertises_codec(&track, "video/HYBRIDTILE1") ||
                !detail::screen_advertises_codec(&track, "video/H264"))
                continue;
            const bool already_h264 =
                active_stats && std::ranges::any_of(active_stats->received, [&](const auto& entry) {
                    if (entry.second.info.sid() != sid)
                        return false;
                    const auto stream =
                        std::ranges::find(active_stats->subscriber.inbound, entry.first, &InboundRtpStream::mid);
                    return stream != active_stats->subscriber.inbound.end() &&
                           detail::same_mime_type(stream->codec, "video/H264");
                });
            if (already_h264)
                continue;
            const bool has_receiver =
                std::ranges::any_of(remotes, [&](const auto& entry) { return entry.second.screen_sid == sid; });
            if (has_receiver)
                switch_sids.push_back(sid);
            else
                screen_fallbacks.try_emplace(sid, detail::ScreenCodecSwitch::inherited_h264(now, remote_generation));
        }
        for (auto& sid : switch_sids) retry_screen_with_h264(std::move(sid));
    }

    bool LiveKitClient::Impl::has_pending_screen_switch() const {
        return std::ranges::any_of(screen_fallbacks, [&](const auto& entry) {
            const auto& [sid, fallback] = entry;
            if (fallback.settled())
                return false;
            const auto setting = settings.find(sid);
            const bool visible = setting == settings.end() || !setting->second.disabled();
            return visible && tracks.find(sid) != nullptr;
        });
    }

    void LiveKitClient::Impl::reconcile_subscriptions() {
        if (state != State::Joined) {
            return;
        }
        // Unwatching clears H.264 entries so rewatching starts a fresh timed attempt;
        // rolled-back HybridTile entries stay so a broken H.264 publication does not loop.
        for (auto it = screen_fallbacks.begin(); it != screen_fallbacks.end();) {
            const auto* track = tracks.find(it->first);
            if (!track || (!subscribed(*track) && it->second.use_h264()))
                it = screen_fallbacks.erase(it);
            else
                ++it;
        }
        std::set<std::string> desired;
        const auto now = Clock::now();
        for (const auto& [sid, track] : tracks.all()) {
            if (const auto it = screen_fallbacks.find(sid); it != screen_fallbacks.end() && it->second.removing())
                continue;
            if (subscribed(track)) {
                if (avoid_hybrid_tile && !runtime->preferred_receive_codec && !subscriptions.contains(sid) &&
                    !screen_fallbacks.contains(sid) && detail::screen_advertises_codec(&track, "video/HYBRIDTILE1") &&
                    detail::screen_advertises_codec(&track, "video/H264")) {
                    screen_fallbacks.try_emplace(sid,
                                                 detail::ScreenCodecSwitch::inherited_h264(now, remote_generation));
                }
                desired.insert(sid);
            }
        }
        for (const bool subscribe : {false, true}) {
            livekit::SignalRequest request;
            auto* subscription = request.mutable_subscription();
            subscription->set_subscribe(subscribe);
            const auto& from = subscribe ? desired : subscriptions;
            const auto& other = subscribe ? subscriptions : desired;
            for (const auto& sid : from) {
                if (!other.contains(sid)) {
                    subscription->add_track_sids(sid);
                }
            }
            if (!subscription->track_sids().empty()) {
                signal.send(request);
            }
            if (subscribe) {
                for (const auto& sid : subscription->track_sids()) {
                    if (const auto setting = settings.find(sid); setting != settings.end())
                        apply_settings(setting->second);
                }
            }
        }
        subscriptions = std::move(desired);
        for (auto& [receiver, remote] : remotes) attach(remote);
        send_watching();
    }

    void LiveKitClient::Impl::watch(std::string identity, bool enabled) {
        tracks.watch(std::move(identity), enabled);
        reconcile_subscriptions();
    }

    void LiveKitClient::Impl::watch_video(std::string identity, bool enabled) {
        tracks.watch_video(std::move(identity), enabled);
        reconcile_subscriptions();
    }

    void LiveKitClient::Impl::set_camera_disabled(std::string identity, bool disabled) {
        tracks.set_camera_disabled(std::move(identity), disabled);
        reconcile_subscriptions();
    }

    void LiveKitClient::Impl::send_watching() {
        if (state != State::Joined || mode == Mode::PreviewOnly)
            return;
        std::set<std::string> identities;
        for (const auto& [sid, track] : tracks.all()) {
            if (track.info.source() == livekit::SCREEN_SHARE && tracks.watched(track))
                identities.insert(track.identity);
        }
        const auto watching = rfl::json::write(std::vector<std::string>(identities.begin(), identities.end()));
        if (watching == announced_watching)
            return;
        announced_watching = watching;
        livekit::SignalRequest request;
        (*request.mutable_update_metadata()->mutable_attributes())["watching"] = watching;
        signal.send(std::move(request));
    }

    void LiveKitClient::Impl::apply_settings(livekit::UpdateTrackSettings value) {
        if (mode == Mode::PreviewOnly)
            return;
        for (const auto& sid : value.track_sids()) {
            if (!tracks.find(sid)) {
                continue;
            }
            auto setting = value;
            setting.clear_track_sids();
            setting.add_track_sids(sid);
            const auto previous = settings.find(sid);
            if (previous == settings.end() || previous->second.disabled() != setting.disabled() ||
                previous->second.width() != setting.width() || previous->second.height() != setting.height() ||
                previous->second.fps() != setting.fps() || previous->second.quality() != setting.quality() ||
                previous->second.priority() != setting.priority()) {
                LOG_INFO() << "LiveKit receive settings sid=" << sid << " disabled=" << setting.disabled()
                           << " size=" << setting.width() << "x" << setting.height() << " fps=" << setting.fps()
                           << " quality=" << static_cast<int>(setting.quality()) << " priority=" << setting.priority();
            }
            settings[sid] = setting;
            if (state != State::Joined) {
                unsent_settings.insert(sid);
                continue;
            }
            unsent_settings.erase(sid);
            livekit::SignalRequest request;
            *request.mutable_track_setting() = std::move(setting);
            signal.send(std::move(request));
        }
    }

    void LiveKitClient::Impl::stream_states(const livekit::StreamStateUpdate& update) {
        for (const auto& stream : update.stream_states()) {
            const auto* track = tracks.find(stream.track_sid());
            if (track && track->participant_sid == stream.participant_sid()) {
                notify(callbacks.on_stream_paused, *track, stream.state() == livekit::PAUSED);
            }
        }
    }

    void LiveKitClient::Impl::subscription_answered(const livekit::SubscriptionResponse& response) {
        if (response.err() == livekit::SE_UNKNOWN)
            return;
        if (response.err() == livekit::SE_CODEC_UNSUPPORTED) {
            const auto fallback = screen_fallbacks.find(response.track_sid());
            const bool has_receiver = std::ranges::any_of(remotes, [&](const auto& entry) {
                return entry.second.screen_sid == response.track_sid();
            });
            if (fallback != screen_fallbacks.end() && fallback->second.reject_h264(Clock::now(), has_receiver)) {
                if (!fallback->second.removing()) {
                    subscriptions.erase(response.track_sid());
                    if (fallback->second.settled() && transport_ready())
                        notify(callbacks.on_connection_state, MediaConnectionState::Connected);
                }
                reconcile_subscriptions();
                return;
            }
        }
        if (const auto* track = tracks.find(response.track_sid()))
            notify(callbacks.on_subscription_failed, *track);
    }

    bool LiveKitClient::Impl::subscribed(const LiveKitTrack& track) const {
        return mode == Mode::PreviewOnly ? auxiliary_video && track.info.source() == livekit::CAMERA
                                         : tracks.wanted(track);
    }

    void LiveKitClient::Impl::on_track(webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver) {
        auto& remote = remotes[receiver.get()];
        remote.receiver = std::move(receiver);
        attach(remote);
    }

    void LiveKitClient::Impl::attach(Remote& remote) {
        const auto* track = tracks.resolve(remote.receiver->stream_ids(), remote.receiver->track()->id());
        if (!track || !subscribed(*track)) {
            detach(remote);
            if (track)
                remote.receiver->track()->set_enabled(false);
            return;
        }
        if (remote.track && remote.track->info.sid() == track->info.sid()) {
            remote.track = *track;
            detail::apply_audio_receive_delay(*remote.receiver, track, publications.channel_media());
            apply_sound(remote);
            return;
        }
        detach(remote);
        for (auto& [receiver, other] : remotes) {
            if (&other != &remote && other.track && other.track->info.sid() == track->info.sid())
                detach(other);
        }
        remote.track = *track;
        remote.screen_sid = track->info.source() == livekit::SCREEN_SHARE ? track->info.sid() : std::string{};
        remote.generation = ++remote_generation;
        detail::apply_audio_receive_delay(*remote.receiver, track, publications.channel_media());
        if (auto video = detail::as_video_track(remote.receiver->track())) {
            video->set_enabled(true);
            remote.frame = std::make_shared<ObservedFrame>();
            if (track->info.source() == livekit::SCREEN_SHARE && callbacks.on_video)
                remote.playout = std::make_shared<detail::ScreenPlayout>();
            if (callbacks.on_video)
                remote.video = std::make_unique<detail::RemoteVideoSink>(
                    std::move(video),
                    [callback = callbacks.on_video, track = *track, observed = remote.frame](VideoFrameView frame) {
                        const auto size = frame_size(frame);
                        observed->encoded_width = size.encoded_width;
                        observed->encoded_height = size.encoded_height;
                        observed->width = size.width;
                        observed->height = size.height;
                        observed->at = Clock::now().time_since_epoch().count();
                        callback(track, std::move(frame));
                    },
                    remote.playout);
        } else if (auto audio = detail::as_audio_track(remote.receiver->track())) {
            auto tap = [this, track = *track](DecodedAudioFrameView frame) {
                const bool selected = detail::identify_playback_source(playback_session);
                if (selected || !first_decoded_ms.load(std::memory_order_relaxed)) {
                    const auto now =
                        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
                    if (!first_decoded_ms.load(std::memory_order_relaxed))
                        first_decoded_ms.store(now, std::memory_order_relaxed);
                    if (selected) {
                        if (!first_selected_ms.load(std::memory_order_relaxed))
                            first_selected_ms.store(now, std::memory_order_relaxed);
                        last_selected_ms.store(now, std::memory_order_relaxed);
                    }
                }
                if (callbacks.on_audio)
                    callbacks.on_audio(track, frame);
            };
            remote.audio = std::make_shared<detail::RemoteAudioSink>(std::move(audio),
                                                                     std::move(tap),
                                                                     runtime->signaling_thread.get());
            const auto kind = track->info.source() == livekit::MICROPHONE ? Kind::Voice : Kind::Screen;
            audio_receivers_by_key[{track->identity, kind}].insert(remote.receiver.get());
            apply_sound(remote);
        }
    }

    void LiveKitClient::Impl::detach(Remote& remote) {
        if (!remote.track) {
            return;
        }
        auto track = *std::exchange(remote.track, std::nullopt);
        if (remote.audio) {
            const auto kind = track.info.source() == livekit::MICROPHONE ? Kind::Voice : Kind::Screen;
            if (const auto bucket = audio_receivers_by_key.find({track.identity, kind});
                bucket != audio_receivers_by_key.end()) {
                bucket->second.erase(remote.receiver.get());
                if (bucket->second.empty())
                    audio_receivers_by_key.erase(bucket);
            }
        }
        detail::apply_audio_receive_delay(*remote.receiver, &track, {});
        if (remote.video) {
            remote.video->close();
            remote.video.reset();
        }
        if (remote.playout) {
            if (remote.playout->delay().count())
                detail::apply_screen_playout_delay(*remote.receiver, {});
            remote.playout.reset();
        }
        if (remote.audio) {
            remote.audio->close();
            remote.audio.reset();
        }
        remote.frame.reset();
        remote.receiver->track()->set_enabled(false);
        notify(callbacks.on_track_removed, track);
    }

    void LiveKitClient::Impl::remove_receiver(webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver) {
        const auto it = remotes.find(receiver.get());
        if (it == remotes.end()) {
            return;
        }
        if (const auto fallback = screen_fallbacks.find(it->second.screen_sid); fallback != screen_fallbacks.end())
            fallback->second.receiver_removed();
        detach(it->second);
        remotes.erase(it);
    }

    std::map<std::string, LiveKitClient::Impl::Sound>* LiveKitClient::Impl::sounds(Kind kind) {
        switch (kind) {
            case Kind::Voice:
                return &voices;
            case Kind::Screen:
                return &streams;
            case Kind::Unknown:
            case Kind::Camera:
                return nullptr;
        }
        LOG_ERROR() << "LiveKit: unknown sound kind " << static_cast<int>(kind);
        return nullptr;
    }

    void LiveKitClient::Impl::set_sound(std::string identity, Kind kind, double volume, bool muted) {
        auto* sound = sounds(kind);
        if (!sound) {
            return;
        }
        const auto [it, inserted] = sound->try_emplace(identity, Sound{volume, muted});
        if (!inserted && it->second.volume == volume && it->second.muted == muted) {
            return;
        }
        it->second = {volume, muted};
        const auto bucket = audio_receivers_by_key.find({identity, kind});
        if (bucket == audio_receivers_by_key.end()) {
            return;
        }
        for (const auto* receiver : bucket->second) {
            if (const auto remote = remotes.find(receiver); remote != remotes.end()) {
                apply_sound(remote->second);
            }
        }
    }

    void LiveKitClient::Impl::set_playback(Playback value) {
        if (playback == value || state == State::Closed) {
            return;
        }
        playback = value;
        if (mode != Mode::Call || state == State::Idle)
            return;
        if (playback != Playback::Active) {
            runtime->playback->release(playback_session);
            return;
        }
        // AudioRtpReceiver forwards signaling-thread gain and mute changes to the network thread.
        if (runtime->signaling_thread)
            runtime->signaling_thread->BlockingCall([] {});
        if (runtime->network_thread)
            runtime->network_thread->BlockingCall([] {});
        runtime->playback->select(playback_session);
    }

    void LiveKitClient::Impl::apply_sound(Remote& remote) {
        if (!remote.audio || !remote.track) {
            return;
        }
        const auto& sounds = remote.track->info.source() == livekit::MICROPHONE ? voices : streams;
        const auto found = sounds.find(remote.track->identity);
        const auto sound = found != sounds.end() ? found->second : Sound{};
        const auto* track = tracks.find(remote.track->info.sid());
        remote.audio->set_playback(sound.volume,
                                   !sound.muted && publications.voice_mode() != handlers::VoiceMode::Deafened &&
                                       track && !track->info.muted());
    }

    void LiveKitClient::Impl::resumed(const livekit::ReconnectResponse& response) {
        if (state != State::Resuming || !peers[livekit::PUBLISHER].core) {
            return;
        }
        const auto config = ice_configuration(response.ice_servers(), response.client_configuration(), proxy);
        for (const auto& peer : peers) {
            auto pc = peer.core->current_pc();
            auto updated = pc->GetConfiguration();
            updated.servers = config.servers;
            updated.type = config.type;
            if (const auto failure = pc->SetConfiguration(updated); !failure.ok()) {
                request_rejoin(detail::rtc_error_message("LiveKit resumed ICE configuration", failure));
                return;
            }
        }
        state = State::Joined;
        schedule_maintenance();
        if (const auto& region = response.server_info().region(); !region.empty())
            voice_server_region = region;
        publications.reissue_unacknowledged(*runtime);
        for (auto& [sid, fallback] : screen_fallbacks) fallback.resumed(Clock::now());
        signal.send(sync_state());
        peers[livekit::PUBLISHER].core->current_pc()->RestartIce();
        announced_watching.clear();
        publications.resume_negotiation();
        negotiate();
        send_publications();
        reconcile_subscriptions();
        for (auto& request : publications.sync_microphone_mute(*runtime, state == State::Joined))
            signal.send(std::move(request));
        send_voice();
        for (const auto& sid : std::exchange(unsent_settings, {})) {
            if (const auto setting = settings.find(sid); setting != settings.end())
                apply_settings(setting->second);
        }
        const auto serial = ++resume_serial;
        resume_wait = serial;
        finish_resume();
        if (resume_wait == serial)
            after(client_config::kResumeTimeout, [this, serial] {
                if (resume_wait == serial && state == State::Joined) {
                    resume_reason = livekit::RR_UNKNOWN;
                    lost(std::nullopt);
                }
            });
    }

    bool LiveKitClient::Impl::peer_connected(livekit::SignalTarget target) const {
        const auto& peer = peers[target];
        const auto pc = peer.core ? peer.core->current_pc() : nullptr;
        // The old transport can still be connected while the restart SDP is pending.
        return peer.described && pc && pc->signaling_state() == webrtc::PeerConnectionInterface::kStable &&
               (pc->ice_connection_state() == webrtc::PeerConnectionInterface::kIceConnectionConnected ||
                pc->ice_connection_state() == webrtc::PeerConnectionInterface::kIceConnectionCompleted) &&
               pc->peer_connection_state() == webrtc::PeerConnectionInterface::PeerConnectionState::kConnected;
    }

    void LiveKitClient::Impl::await_ready() {
        if (mode != Mode::Call)
            return;
        const auto serial = ++ready_serial;
        ready_wait = serial;
        after(livekit_config::kNegotiationTimeout, [this, serial] {
            if (ready_wait == serial && state == State::Joined)
                request_rejoin("LiveKit subscriber connection timed out");
        });
        finish_ready();
    }

    void LiveKitClient::Impl::finish_ready() {
        if (!ready_wait || state != State::Joined || !peer_connected(livekit::SUBSCRIBER))
            return;
        ready_wait = 0;
        notify(callbacks.on_ready);
    }

    void LiveKitClient::Impl::finish_resume() {
        if (!resume_wait || state != State::Joined)
            return;
        const bool publishing = publications.has_transceiver();
        if (!peer_connected(livekit::SUBSCRIBER) || (publishing && !peer_connected(livekit::PUBLISHER)))
            return;
        resume_wait = 0;
        notify(callbacks.on_resumed);
    }

    livekit::SignalRequest LiveKitClient::Impl::sync_state() const {
        livekit::SignalRequest request;
        auto* sync = request.mutable_sync_state();
        *sync->mutable_answer() = subscriber_negotiation.last_answer();
        *sync->mutable_offer() = subscriber_negotiation.last_offer();
        sync->mutable_subscription()->set_subscribe(true);
        for (const auto& [sid, track] : tracks.all()) {
            if (subscribed(track)) {
                sync->mutable_subscription()->add_track_sids(sid);
            }
        }
        publications.append_sync_tracks(*sync);
        preview_transport.append_sync_data_channels(*sync);
        for (const auto& [sid, setting] : settings) {
            if (setting.disabled()) {
                sync->add_track_sids_disabled(sid);
            }
        }
        return request;
    }

    void
    LiveKitClient::Impl::update_screen_playout(const Remote& remote, std::string_view mid, SessionStats& subscriber) {
        if (!remote.playout || state != State::Joined)
            return;

        const auto stream = std::ranges::find(subscriber.inbound, mid, &InboundRtpStream::mid);
        const auto before = remote.playout->delay();
        const auto delay = remote.playout->update(stream == subscriber.inbound.end() ? nullptr : &*stream,
                                                  subscriber.candidate_pair.current_round_trip_time_seconds,
                                                  utils::MetricsClock::now());
        if (delay != before)
            detail::apply_screen_playout_delay(*remote.receiver, delay);
        if (stream != subscriber.inbound.end()) {
            if (auto* video = std::get_if<InboundVideo>(&stream->media))
                video->screen_playout_minimum = delay;
            if (remote.track && remote.playout->decode_overloaded() &&
                detail::same_mime_type(stream->codec, "video/HYBRIDTILE1")) {
                if (const auto* fresh = tracks.find(remote.track->info.sid()))
                    retry_screen_with_h264(fresh->info.sid());
            }
        }
    }

    void LiveKitClient::Impl::schedule_maintenance() {
        if (mode != Mode::Call)
            return;
        after(client_config::kStatsInterval, [this, attempt = signal_attempt] {
            if (state != State::Joined || attempt != signal_attempt)
                return;
            stats([this, attempt](Stats value) {
                if (state != State::Joined || attempt != signal_attempt)
                    return;
                maintain(std::move(value));
                schedule_maintenance();
            });
        });
    }

    void LiveKitClient::Impl::maintain(Stats value) {
        if (!logged_playback && first_selected_ms.load()) {
            logged_playback = true;
            LOG_INFO() << "Media session event=playback_selected instance=" << this << " call_id=" << participant_sid
                       << " attempt=" << callbacks.attempt << " playback_session=" << playback_session
                       << " first_decoded_ms=" << first_decoded_ms.load()
                       << " first_selected_ms=" << first_selected_ms.load();
        }
        for (const auto& [receiver, remote] : remotes) {
            if (!remote.playout || !remote.track)
                continue;
            const auto track = std::ranges::find_if(value.received, [&](const auto& entry) {
                return entry.second.info.sid() == remote.track->info.sid();
            });
            if (track != value.received.end())
                update_screen_playout(remote, track->first, value.subscriber);
        }
        bool retry = false;
        bool settled_any = false;
        bool newly_avoiding_hybrid = false;
        const auto subscriber_pc =
            peers[livekit::SUBSCRIBER].core ? peers[livekit::SUBSCRIBER].core->current_pc() : nullptr;
        for (auto& [sid, fallback] : screen_fallbacks) {
            if (fallback.settled())
                continue;
            const auto setting = settings.find(sid);
            const bool visible =
                subscriptions.contains(sid) && (setting == settings.end() || !setting->second.disabled());
            const bool has_receiver =
                std::ranges::any_of(remotes, [&](const auto& entry) { return entry.second.screen_sid == sid; });
            bool confirmed_h264 = false;
            if (subscriber_pc) {
                for (const auto& transceiver : subscriber_pc->GetTransceivers()) {
                    const auto mid = transceiver->mid();
                    if (!mid)
                        continue;
                    const auto found = remotes.find(transceiver->receiver().get());
                    if (found == remotes.end())
                        continue;
                    const auto& remote = found->second;
                    if (!remote.track || remote.track->info.sid() != sid || remote.screen_sid != sid ||
                        !fallback.is_replacement_receiver(remote.generation))
                        continue;
                    const auto stream = std::ranges::find(value.subscriber.inbound, *mid, &InboundRtpStream::mid);
                    if (stream == value.subscriber.inbound.end() ||
                        !detail::same_mime_type(stream->codec, "video/H264"))
                        continue;
                    const auto* video = stream->video();
                    const auto frame_at = remote.frame ? remote.frame->at.load() : 0;
                    if (video && video->frames_decoded > 0 && frame_at > 0 &&
                        fallback.frame_after_start(Clock::time_point(Clock::duration(frame_at)))) {
                        confirmed_h264 = true;
                        break;
                    }
                }
            }
            if (fallback.update(Clock::now(), visible, confirmed_h264, has_receiver)) {
                LOG_INFO() << "LiveKit receive event=screen_fallback_timeout sid=" << sid;
                if (!fallback.removing()) {
                    subscriptions.erase(sid);
                    if (fallback.settled())
                        settled_any = true;
                }
                retry = true;
            } else if (fallback.settled()) {
                settled_any = true;
                if (fallback.use_h264() && !std::exchange(avoid_hybrid_tile, true))
                    newly_avoiding_hybrid = true;
            }
        }
        if (retry)
            reconcile_subscriptions();
        if (newly_avoiding_hybrid) {
            apply_avoid_hybrid_tile(&value);
            notify(callbacks.on_hybrid_tile_fallback);
        }
        if (settled_any && transport_ready())
            notify(callbacks.on_connection_state, MediaConnectionState::Connected);
        publications.update_voice_protection(value, publisher_pc());
        publications.retry_hardware(value, *runtime);
        log_stats(value);
        latest_stats = std::move(value);
    }

    void LiveKitClient::Impl::stats(std::function<void(Stats)> callback) {
        if (!callback) {
            return;
        }
        if (state != State::Joined) {
            callback({});
            return;
        }
        struct Pending {
            Stats value;
            unsigned remaining = 2;
        };
        auto pending = std::make_shared<Pending>();
        const auto attempt = signal_attempt;
        for (const auto target : {livekit::PUBLISHER, livekit::SUBSCRIBER}) {
            auto done = [this, inbox = inbox, pending, callback, target, attempt](SessionStats value) {
                inbox->post([this, pending, callback, target, attempt, value = std::move(value)]() mutable {
                    if (state == State::Joined && attempt == signal_attempt) {
                        if (target == livekit::PUBLISHER) {
                            publications.collect_stats(value, pending->value);
                        }
                        if (target == livekit::SUBSCRIBER && peers[target].core) {
                            for (const auto& transceiver : peers[target].core->current_pc()->GetTransceivers()) {
                                const auto mid = transceiver->mid();
                                if (!mid)
                                    continue;
                                const auto found = remotes.find(transceiver->receiver().get());
                                if (found != remotes.end() && found->second.track) {
                                    const auto& remote = found->second;
                                    pending->value.received[*mid] = *remote.track;
                                    if (remote.playout) {
                                        const auto stream =
                                            std::ranges::find(value.inbound, *mid, &InboundRtpStream::mid);
                                        if (stream != value.inbound.end())
                                            if (auto* video = std::get_if<InboundVideo>(&stream->media))
                                                video->screen_playout_minimum = remote.playout->delay();
                                    }
                                    if (remote.frame && remote.frame->at)
                                        pending->value.frames[*mid] = {
                                            .encoded_width = remote.frame->encoded_width,
                                            .encoded_height = remote.frame->encoded_height,
                                            .width = remote.frame->width,
                                            .height = remote.frame->height,
                                            .at = Clock::time_point(Clock::duration(remote.frame->at.load())),
                                        };
                                }
                            }
                        }
                        (target == livekit::PUBLISHER ? pending->value.publisher : pending->value.subscriber) =
                            std::move(value);
                    }
                    if (--pending->remaining == 0) {
                        if (state == State::Joined && attempt == signal_attempt) {
                            pending->value.collected_at = utils::MetricsClock::now();
                            pending->value.voice_server_region = voice_server_region;
                            auto route = signal.connected_route();
                            pending->value.connection_server_name = std::move(route.label);
                            pending->value.connection_region = std::move(route.region);
                            pending->value.connection_server_index = route.region_index;
                            callback(std::move(pending->value));
                        } else {
                            callback({});
                        }
                    }
                });
            };
            if (!peers[target].core || !peers[target].core->get_stats(done)) {
                done({});
            }
        }
    }

    void LiveKitClient::Impl::log_stats(const Stats& value) {
        const auto now = utils::MetricsClock::now();
        const bool media = publications.has_published() || std::ranges::any_of(remotes, [](const auto& item) {
                               return item.second.track && item.second.track->info.type() == livekit::VIDEO;
                           });
        if (!media || !stats_log.due(now))
            return;
        publications.log();
        stats_log.write(value, participant_sid, publications.sids_by_mid());
    }

    LiveKitClient::LiveKitClient(WebRtcRuntime& runtime,
                                 std::shared_ptr<SignalingSocket> socket,
                                 Callbacks callbacks,
                                 Mode mode,
                                 std::optional<CallProxy> proxy)
        : impl_(
              std::make_unique<Impl>(runtime.impl_, std::move(socket), std::move(callbacks), mode, std::move(proxy))) {}
    LiveKitClient::~LiveKitClient() = default;

    void LiveKitClient::connect(std::string url, std::string token) {
        impl_->post(&Impl::connect, std::move(url), std::move(token));
    }
    void LiveKitClient::disconnect() { impl_->post(&Impl::disconnect); }
    void LiveKitClient::set_auxiliary_mode() { impl_->post(&Impl::set_auxiliary_mode); }
    LiveKitClient::Playback LiveKitClient::standby_playback() const {
        using Route = detail::PeerConnectionCore::DirectUdp;
        if (impl_->proxy)
            return Playback::StandbyFullIce;
        auto mode = Playback::StandbyFullIce;
        impl_->worker.run_and_wait([&] {
            bool ipv4_only = true;
            for (const auto& peer : impl_->peers) {
                const auto route = peer.core ? peer.core->direct_udp() : Route::None;
                if (route == Route::None)
                    return;
                if (route == Route::IPv6)
                    ipv4_only = false;
            }
            mode = ipv4_only ? Playback::StandbyIPv4 : Playback::Standby;
        });
        return mode;
    }
    bool LiveKitClient::ready_for_handoff(const std::set<livekit::TrackSource>& required) const {
        // The controller worker queues this check behind all publication changes, including renegotiation.
        bool ready = false;
        return impl_->worker.run_and_wait([&] {
            ready = impl_->transport_ready() && !impl_->has_pending_screen_switch() &&
                    impl_->publications.has_required_live(required);
        }) && ready;
    }
    void LiveKitClient::set_playback(Playback playback) {
        impl_->worker.run_and_wait([&] { impl_->set_playback(playback); });
    }
    void LiveKitClient::resume() { impl_->post(&Impl::resume); }
    void LiveKitClient::publish_microphone() { impl_->post(&Impl::publish_audio, livekit::MICROPHONE); }
    void LiveKitClient::publish_screen_audio() { impl_->post(&Impl::publish_audio, livekit::SCREEN_SHARE_AUDIO); }
    void LiveKitClient::publish_screen(const ScreenCapture& capture, VideoCodec codec) {
        auto source = webrtc::scoped_refptr<detail::DesktopVideoSource>(capture.shared_source());
        const int max_fps = source->max_fps();
        impl_->post(&Impl::publish_video,
                    livekit::SCREEN_SHARE,
                    Impl::VideoSourcePtr(std::move(source)),
                    codec,
                    max_fps,
                    PublicationProfile::Standard);
    }
    void LiveKitClient::publish_camera(const CameraCapture& capture, PublicationProfile profile) {
        impl_->post(&Impl::publish_video,
                    livekit::CAMERA,
                    Impl::VideoSourcePtr(webrtc::scoped_refptr<detail::CameraVideoSource>(capture.video_source())),
                    VideoCodec::Av1,
                    capture.max_fps(),
                    profile);
    }
    void LiveKitClient::unpublish(livekit::TrackSource source) { impl_->post(&Impl::unpublish, source); }
    void LiveKitClient::set_voice_mode(handlers::VoiceMode mode) { impl_->post(&Impl::set_voice_mode, mode); }
    void LiveKitClient::set_audio_processing(AudioProcessingSettings settings) {
        impl_->post(&Impl::set_audio_processing, settings);
    }
    void LiveKitClient::set_video_bitrate_mode(VideoBitrateMode mode) {
        impl_->post(&Impl::set_video_bitrate_mode, mode);
    }
    void LiveKitClient::set_avoid_hybrid_tile(bool avoid) { impl_->post(&Impl::set_avoid_hybrid_tile, avoid); }
    void LiveKitClient::set_channel_media(handlers::ChannelMedia media) {
        impl_->post(&Impl::set_channel_media, std::move(media));
    }
    void LiveKitClient::watch(std::string identity, bool enabled) {
        impl_->post(&Impl::watch, std::move(identity), enabled);
    }
    void LiveKitClient::watch_video(std::string identity, bool enabled) {
        impl_->post(&Impl::watch_video, std::move(identity), enabled);
    }
    void LiveKitClient::set_camera_disabled(std::string identity, bool disabled) {
        impl_->post(&Impl::set_camera_disabled, std::move(identity), disabled);
    }
    void LiveKitClient::preview(std::string identity, bool enabled) {
        impl_->post(&Impl::preview, std::move(identity), enabled);
    }
    void LiveKitClient::submit_preview(std::string jpeg) { impl_->post(&Impl::submit_preview, std::move(jpeg)); }
    void LiveKitClient::submit_preview_snapshot(std::string jpeg) {
        if (jpeg.empty() || jpeg.size() > kRemotePreviewJpegMaxBytes)
            return;
        impl_->post(&Impl::submit_preview_snapshot, std::move(jpeg));
    }
    void LiveKitClient::activity_preview(std::string identity, std::string activity, bool enabled) {
        impl_->post(&Impl::activity_preview, std::move(identity), std::move(activity), enabled);
    }
    void LiveKitClient::set_activity_preview_sources(std::set<std::string> activities) {
        impl_->post(&Impl::set_activity_preview_sources, std::move(activities));
    }
    void LiveKitClient::submit_activity_preview(std::string activity, std::string jpeg) {
        if (jpeg.empty() || jpeg.size() > kRemotePreviewJpegMaxBytes)
            return;
        impl_->post(&Impl::submit_activity_preview, std::move(activity), std::move(jpeg));
    }
    void LiveKitClient::update_track_settings(livekit::UpdateTrackSettings settings) {
        impl_->post(&Impl::apply_settings, std::move(settings));
    }
    void LiveKitClient::set_sound(std::string identity, Kind kind, float volume, bool muted) {
        if (!std::isfinite(volume)) {
            return;
        }
        impl_->post(&Impl::set_sound,
                    std::move(identity),
                    kind,
                    std::clamp(double(volume), 0.0, kMaxTrackVolume),
                    muted);
    }
    void LiveKitClient::take_stats(std::function<void(Stats)> callback) {
        impl_->worker.schedule([impl = impl_.get(), callback = std::move(callback)] {
            if (!callback)
                return;
            if (impl->state != Impl::State::Joined) {
                impl->latest_stats.reset();
                callback({});
                return;
            }
            if (impl->latest_stats)
                callback(std::move(*std::exchange(impl->latest_stats, std::nullopt)));
            else
                impl->stats(callback);
        });
    }

    void LiveKitClient::get_stats(std::function<void(Stats)> callback) {
        impl_->worker.schedule([impl = impl_.get(), callback = std::move(callback)] {
            if (callback)
                impl->stats(std::move(callback));
        });
    }
} // namespace driscord::media
