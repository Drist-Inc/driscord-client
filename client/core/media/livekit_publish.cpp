#include "media/livekit_client_internal.hpp"
#include "media/media_config.hpp"

#include "media/audio/microphone/echo_reference.hpp"
#include "media/audio/microphone/processor.hpp"
#include "media/video/codecs/factory.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/screen/video_source.hpp"
#include "utils/log.hpp"

#include "absl/strings/match.h"
#include "api/rtp_parameters.h"
#include "api/transport/bitrate_settings.h"
#include "api/video_codecs/video_encoder_factory.h"
#include "api/video_track_source_proxy_factory.h"

#include <algorithm>
#include <array>
#include <map>
#include <utility>

namespace driscord::media {
    namespace {
        using utils::notify;

        void release_encoders(webrtc::RtpSenderInterface& sender) {
            sender.SetEncoderSelector(webrtc::scoped_refptr<webrtc::VideoEncoderFactory::EncoderSelectorInterface>{});
        }

        void offer_av1_frame_dimensions(webrtc::RtpTransceiverInterface& transceiver) {
            // WebRTC enables the dependency descriptor automatically for SVC, but not for L1T1.
            auto extensions = transceiver.GetHeaderExtensionsToNegotiate();
            for (auto& extension : extensions) {
                if (extension.uri != webrtc::RtpExtension::kDependencyDescriptorUri ||
                    extension.direction != webrtc::RtpTransceiverDirection::kStopped)
                    continue;
                extension.direction = webrtc::RtpTransceiverDirection::kSendRecv;
                const auto result = transceiver.SetHeaderExtensionsToNegotiate(extensions);
                if (!result.ok())
                    LOG_WARNING() << "LiveKit: cannot offer AV1 dependency descriptor: " << result.message();
                return;
            }
        }

        int active_bitrate(const std::vector<webrtc::RtpEncodingParameters>& encodings) {
            int total = 0;
            for (const auto& encoding : encodings) {
                if (encoding.active)
                    total += encoding.max_bitrate_bps.value_or(0);
            }
            return total;
        }
    } // namespace

    LiveKitClient::Impl::Publications::Publications(Callbacks callbacks)
        : callbacks_(std::move(callbacks)) {}

    void LiveKitClient::Impl::Publications::set_call_id(std::string call_id) { call_id_ = std::move(call_id); }

    bool LiveKitClient::Impl::Publications::Publication::live() const {
        return state != PublicationState::Cancelled && state != PublicationState::Removing;
    }

    bool LiveKitClient::Impl::Publications::publishing(livekit::TrackSource source) const {
        return std::ranges::any_of(entries_, [&](const auto& entry) {
            return entry.second.source == source && entry.second.live();
        });
    }

    std::string LiveKitClient::Impl::Publications::next_publication_cid() {
        return "driscord-" + std::to_string(++next_cid_);
    }

    bool LiveKitClient::Impl::Publications::publish_audio(livekit::TrackSource source, WebRtcRuntime::Impl& runtime) {
        if (publishing(source))
            return false;
        Publication publication;
        publication.source = source;
        publication.cid = next_publication_cid();
        if (!create_track(publication, runtime)) {
            notify(callbacks_.on_publish_failed, publication.source);
            return false;
        }
        const auto cid = publication.cid;
        LOG_INFO() << "Media publication event=start call_id=" << call_id_ << " cid=" << cid
                   << " source=" << static_cast<int>(publication.source) << " max_fps=" << publication.max_fps;
        entries_.emplace(cid, std::move(publication));
        update_capture_diagnostics(true);
        return true;
    }

    LiveKitClient::Impl::Publications::VideoPublishResult
    LiveKitClient::Impl::Publications::publish_video(livekit::TrackSource source,
                                                     VideoSourcePtr video_source,
                                                     VideoCodec codec,
                                                     int max_fps,
                                                     PublicationProfile profile,
                                                     WebRtcRuntime::Impl& runtime,
                                                     webrtc::PeerConnectionInterface* pc) {
        VideoPublishResult result;
        if (!video_source) {
            notify(callbacks_.on_error, std::string("Invalid LiveKit publication source"));
            return result;
        }
        if (publishing(source)) {
            if (source != livekit::SCREEN_SHARE)
                return result;
            for (auto& [cid, publication] : entries_) {
                if (publication.source != source || !publication.live() || publication.video_source != video_source)
                    continue;
                publication.max_fps = max_fps;
            }
            apply_video_bitrates();
            update_publisher_bitrate(pc);
            for (auto& [cid, publication] : entries_) {
                if (publication.source == source && publication.live() && publication.primary_cid.empty() &&
                    publication.video_source == video_source) {
                    result.refresh_dimensions.emplace_back(cid, ++publication.dimensions_request);
                }
            }
            return result;
        }
        Publication publication;
        publication.source = source;
        publication.cid = next_publication_cid();
        publication.max_fps = max_fps;
        publication.profile = profile;
        publication.codec = codec;
        publication.video_source = std::move(video_source);
        if (!create_track(publication, runtime)) {
            notify(callbacks_.on_publish_failed, publication.source);
            return result;
        }
        const auto cid = publication.cid;
        LOG_INFO() << "Media publication event=start call_id=" << call_id_ << " cid=" << cid
                   << " source=" << static_cast<int>(publication.source) << " max_fps=" << publication.max_fps;
        const bool frameless = !resolve_dimensions(publication);
        entries_.emplace(cid, std::move(publication));
        update_capture_diagnostics(true);
        result.added = true;
        if (frameless)
            result.await_frame_cid = cid;
        return result;
    }

    bool LiveKitClient::Impl::Publications::create_track(Publication& publication, WebRtcRuntime::Impl& runtime) {
        runtime.ensure_peer_connection_factory();
        if (publication.video_source) {
            if (!create_video_track(publication, runtime))
                return false;
        } else {
            auto* const audio_source = publication.source == livekit::MICROPHONE ? runtime.microphone_source.get()
                                                                                 : runtime.system_source.get();
            publication.track = runtime.factory->CreateAudioTrack(publication.cid, audio_source);
            if (!publication.track) {
                notify(callbacks_.on_error, std::string("LiveKit track creation failed"));
                return false;
            }
        }
        publication.track->set_enabled(publication.source != livekit::MICROPHONE || !microphone_muted());
        return true;
    }

    bool LiveKitClient::Impl::Publications::create_video_track(Publication& publication, WebRtcRuntime::Impl& runtime) {
        auto track =
            runtime.factory->CreateVideoTrack(webrtc::CreateVideoTrackSourceProxy(runtime.signaling_thread.get(),
                                                                                  runtime.network_thread.get(),
                                                                                  publication.video_source.get()),
                                              publication.cid);
        if (!track) {
            notify(callbacks_.on_error, std::string("LiveKit video track creation failed"));
            return false;
        }
        track->set_content_hint(publication.source == livekit::SCREEN_SHARE
                                    ? webrtc::VideoTrackInterface::ContentHint::kFluid
                                    : webrtc::VideoTrackInterface::ContentHint::kNone);
        publication.track = std::move(track);
        return true;
    }

    bool LiveKitClient::Impl::Publications::resolve_dimensions(Publication& publication) {
        if (!publication.video_source || (publication.width && publication.height))
            return true;
        webrtc::VideoTrackSourceInterface::Stats dimensions;
        if (!publication.video_source->GetStats(&dimensions) || dimensions.input_width < 2 ||
            dimensions.input_height < 2)
            return false;
        publication.width = dimensions.input_width;
        publication.height = dimensions.input_height;
        return true;
    }

    LiveKitClient::Impl::Publications::FrameCheck
    LiveKitClient::Impl::Publications::check_frame_dimensions(const std::string& cid) {
        const auto it = entries_.find(cid);
        if (it == entries_.end() || it->second.state != PublicationState::Queued)
            return FrameCheck::Done;
        return resolve_dimensions(it->second) ? FrameCheck::Ready : FrameCheck::Retry;
    }

    bool LiveKitClient::Impl::Publications::refresh_screen_dimensions(const std::string& cid,
                                                                      uint64_t request,
                                                                      webrtc::PeerConnectionInterface* pc) {
        const auto found = entries_.find(cid);
        if (found == entries_.end() || !found->second.live() || found->second.dimensions_request != request)
            return false;
        const auto& source = found->second.video_source;
        webrtc::VideoTrackSourceInterface::Stats dimensions;
        if (!source->GetStats(&dimensions) || dimensions.input_width < 2 || dimensions.input_height < 2)
            return true;
        bool changed = false;
        for (auto& [other_cid, publication] : entries_) {
            if (publication.source != livekit::SCREEN_SHARE || !publication.live() ||
                publication.video_source != source)
                continue;
            if (publication.width != dimensions.input_width || publication.height != dimensions.input_height) {
                publication.width = dimensions.input_width;
                publication.height = dimensions.input_height;
                changed = true;
            }
        }
        if (changed) {
            apply_video_bitrates();
            update_publisher_bitrate(pc);
        }
        return false;
    }

    void LiveKitClient::Impl::Publications::reissue_unacknowledged(WebRtcRuntime::Impl& runtime) {
        std::erase_if(entries_, [](const auto& entry) {
            const auto& publication = entry.second;
            return publication.state == PublicationState::Cancelled && !publication.transceiver &&
                   publication.ack_pending;
        });
        std::vector<std::string> stale;
        for (const auto& [cid, publication] : entries_) {
            if (publication.state == PublicationState::Requested && publication.info.sid().empty())
                stale.push_back(cid);
        }
        for (const auto& cid : stale) {
            auto node = entries_.extract(cid);
            auto& publication = node.mapped();
            publication.cid = next_publication_cid();
            publication.state = PublicationState::Queued;
            publication.ack_pending = false;
            if (!create_track(publication, runtime)) {
                if (publication.primary_cid.empty())
                    notify(callbacks_.on_publish_failed, publication.source);
                continue;
            }
            node.key() = publication.cid;
            entries_.insert(std::move(node));
        }
    }

    LiveKitClient::Impl::Publications::PendingRequests
    LiveKitClient::Impl::Publications::take_pending_requests(WebRtcRuntime::Impl& runtime, ScreenCodecSupport server) {
        PendingRequests requests;
        for (auto& [cid, publication] : entries_) {
            if (publication.state != PublicationState::Queued || !resolve_dimensions(publication))
                continue;
            if (publication.source == livekit::SCREEN_SHARE && publication.primary_cid.empty()) {
                auto supported = server;
                supported.h264 = server.h264 && runtime.hardware_video->supports_h264();
                supported.hybrid_tile = server.hybrid_tile && !publication.fallback_attempted &&
                                        runtime.hardware_video->supports_hybrid_tile();
                const auto selected = supported.select(publication.codec);
                if (!selected) {
                    // Fail outside the loop: failure removes the entry and may invoke callbacks.
                    publication.fallback_codec.reset();
                    requests.unsupported_screen_cid = cid;
                    continue;
                }
                publication.fallback_codec = supported.fallback_for(*selected);
                if (publication.codec != *selected) {
                    LOG_INFO() << "LiveKit: " << detail::publication_codec(publication.source, publication.codec)
                               << " unavailable, falling back to "
                               << detail::publication_codec(publication.source, *selected);
                    publication.codec = *selected;
                    update_capture_diagnostics(true);
                }
            }
            livekit::SignalRequest request;
            if (!publication.primary_cid.empty()) {
                const auto primary = entries_.find(publication.primary_cid);
                if (primary == entries_.end() || primary->second.state != PublicationState::Published)
                    continue;
                *request.mutable_add_track() = detail::publication_backup_request(primary->second.info.sid(),
                                                                                  cid,
                                                                                  publication.width,
                                                                                  publication.height);
            } else {
                *request.mutable_add_track() =
                    detail::publication_request(publication.source,
                                                cid,
                                                publication.width,
                                                publication.height,
                                                publication.codec,
                                                publication.fallback_codec == VideoCodec::H264,
                                                publication.profile);
            }
            request.mutable_add_track()->set_muted(publication.source == livekit::MICROPHONE && microphone_muted());
            publication.state = PublicationState::Requested;
            publication.ack_pending = true;
            requests.ready.push_back(PendingRequest{.cid = cid, .request = std::move(request)});
        }
        return requests;
    }

    bool LiveKitClient::Impl::Publications::is_awaiting_ack(const std::string& cid) const {
        const auto it = entries_.find(cid);
        return it != entries_.end() && it->second.state == PublicationState::Requested && it->second.info.sid().empty();
    }

    bool LiveKitClient::Impl::Publications::is_requested(const std::string& cid) const {
        const auto it = entries_.find(cid);
        return it != entries_.end() && it->second.state == PublicationState::Requested;
    }

    namespace {
        void release_screen_demand_if_unused(const void* owner,
                                             const auto& entries,
                                             const webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface>& source) {
            if (!source)
                return;
            const bool has_primary = std::ranges::any_of(entries, [&source](const auto& entry) {
                const auto& pub = entry.second;
                return pub.source == livekit::SCREEN_SHARE && pub.primary_cid.empty() && pub.video_source == source;
            });
            if (!has_primary) {
                auto* desktop = static_cast<detail::DesktopVideoSource*>(source.get());
                desktop->clear_diagnostic_dynacast(owner);
                desktop->clear_prefer_bgra(owner);
            }
        }
    } // namespace

    void LiveKitClient::Impl::Publications::expire_cancelled_unacked(const std::string& cid) {
        const auto it = entries_.find(cid);
        if (it != entries_.end() && it->second.state == PublicationState::Cancelled && !it->second.transceiver &&
            it->second.ack_pending) {
            const auto screen_source = it->second.source == livekit::SCREEN_SHARE ? it->second.video_source : nullptr;
            entries_.erase(it);
            release_screen_demand_if_unused(this, entries_, screen_source);
        }
    }

    void LiveKitClient::Impl::Publications::request_backup(Publication& publication, WebRtcRuntime::Impl& runtime) {
        if (publication.source != livekit::SCREEN_SHARE ||
            (publication.codec != VideoCodec::Av1 && publication.codec != VideoCodec::HybridTile) ||
            !publication.primary_cid.empty() || publication.state != PublicationState::Published ||
            publication.fallback_codec != VideoCodec::H264)
            return;
        if (std::ranges::any_of(entries_,
                                [&](const auto& entry) { return entry.second.primary_cid == publication.cid; }))
            return;
        Publication backup;
        backup.source = publication.source;
        backup.cid = next_publication_cid();
        backup.primary_cid = publication.cid;
        backup.width = publication.width;
        backup.height = publication.height;
        backup.max_fps = publication.max_fps;
        backup.codec = VideoCodec::H264;
        backup.video_source = publication.video_source;
        backup.subscribed_quality = publication.subscribed_quality;
        if (!create_track(backup, runtime))
            return;
        entries_.emplace(backup.cid, std::move(backup));
    }

    webrtc::RtpTransceiverInit LiveKitClient::Impl::Publications::transceiver_init(Publication& publication) const {
        webrtc::RtpTransceiverInit init;
        init.direction = webrtc::RtpTransceiverDirection::kSendOnly;
        init.stream_ids = {publication.source == livekit::SCREEN_SHARE ||
                                   publication.source == livekit::SCREEN_SHARE_AUDIO
                               ? "screen"
                               : "camera"};
        init.send_encodings = detail::publication_encodings(publication.source,
                                                            publication.width,
                                                            publication.height,
                                                            publication_video_bitrate_mode(publication.source),
                                                            publication.max_fps,
                                                            publication.codec,
                                                            channel_media_,
                                                            publication.profile);
        apply_publication_quality(publication, init.send_encodings);
        return init;
    }

    bool LiveKitClient::Impl::Publications::add_transceiver(Publication& publication,
                                                            const webrtc::RtpTransceiverInit& init,
                                                            WebRtcRuntime::Impl& runtime,
                                                            webrtc::PeerConnectionInterface& pc) {
        auto result = pc.AddTransceiver(publication.track, init);
        if (!result.ok()) {
            notify(callbacks_.on_error, detail::rtc_error_message("LiveKit transceiver", result.error()));
            apply_video_bitrates();
            return false;
        }
        publication.transceiver = result.MoveValue();
        if (detail::publication_policy(publication.source)->type == livekit::VIDEO) {
            if (publication.source == livekit::SCREEN_SHARE && publication.codec == VideoCodec::Av1)
                offer_av1_frame_dimensions(*publication.transceiver);
            if (publication.source == livekit::SCREEN_SHARE && publication.codec == VideoCodec::HybridTile) {
                const std::array<std::string_view, 2> codecs{"HYBRIDTILE1", "H264"};
                detail::prefer_codecs(*runtime.factory, *publication.transceiver, codecs, "LiveKit");
            } else {
                const std::array codecs{detail::publication_codec(publication.source, publication.codec)};
                detail::prefer_codecs(*runtime.factory, *publication.transceiver, codecs, "LiveKit");
            }
            apply_video_bitrates();
        }
        return true;
    }

    LiveKitClient::Impl::Publications::PublishedResult
    LiveKitClient::Impl::Publications::on_published(const livekit::TrackPublishedResponse& response,
                                                    WebRtcRuntime::Impl& runtime,
                                                    webrtc::PeerConnectionInterface* pc) {
        const auto cid = response.cid();
        const auto it = entries_.find(cid);
        if (it == entries_.end() || it->second.transceiver || response.track().sid().empty())
            return {};
        auto& publication = it->second;
        publication.ack_pending = false;
        publication.info = response.track();
        LOG_INFO() << "Media publication event=acknowledged call_id=" << call_id_ << " cid=" << publication.cid
                   << " publication=" << publication.info.sid();
        if (publication.source == livekit::SCREEN_SHARE && publication.codec == VideoCodec::HybridTile &&
            publication.primary_cid.empty() && publication.state != PublicationState::Cancelled &&
            !publication.fallback_attempted) {
            const auto is_hybrid_mime = [](std::string_view mime) {
                return absl::EqualsIgnoreCase(mime, "video/HYBRIDTILE1");
            };
            const bool codecs_present = !response.track().codecs().empty();
            const bool has_hybrid =
                codecs_present && std::ranges::any_of(response.track().codecs(), [&](const auto& codec) {
                    return is_hybrid_mime(codec.mime_type());
                });
            const bool mime_rejected = !codecs_present && !response.track().mime_type().empty() &&
                                       !is_hybrid_mime(response.track().mime_type());
            if ((codecs_present && !has_hybrid) || mime_rejected) {
                PublishedResult fallback;
                if (retry_hybrid_tile_fallback(publication,
                                               runtime,
                                               pc,
                                               fallback.negotiate,
                                               fallback.update_readiness)) {
                    fallback.send_more = true;
                    return fallback;
                }
                const auto stop = fail(cid, "LiveKit HYBRIDTILE1 rejected and fallback failed: " + cid, runtime, pc);
                PublishedResult failed;
                failed.negotiate = stop.negotiate;
                failed.send_more = stop.send_more;
                failed.update_readiness = stop.update_readiness;
                failed.rejoin_reason = stop.rejoin_reason;
                return failed;
            }
        }
        if (!publication.primary_cid.empty()) {
            if (const auto primary = entries_.find(publication.primary_cid); primary != entries_.end()) {
                primary->second.info = response.track();
                publication.subscribed_quality = primary->second.subscribed_quality;
            }
        }
        auto init = transceiver_init(publication);
        if (publication.source == livekit::SCREEN_SHARE && publication.state != PublicationState::Cancelled &&
            !apply_video_bitrates(&publication, &init.send_encodings)) {
            if (++publication.budget_retries >= 3) {
                const auto stop = fail(cid, "LiveKit screen bitrate budget unavailable: " + cid, runtime, pc);
                apply_video_bitrates();
                PublishedResult failed;
                failed.negotiate = stop.negotiate;
                failed.send_more = stop.send_more;
                failed.update_readiness = stop.update_readiness;
                failed.rejoin_reason = stop.rejoin_reason;
                return failed;
            }
            PublishedResult retry;
            retry.retry_budget = true;
            return retry;
        }
        if (!pc || !add_transceiver(publication, init, runtime, *pc)) {
            const auto stop = fail(cid, "LiveKit transceiver creation failed: " + cid, runtime, pc);
            PublishedResult failed;
            failed.negotiate = stop.negotiate;
            failed.send_more = stop.send_more;
            failed.update_readiness = stop.update_readiness;
            failed.rejoin_reason = stop.rejoin_reason;
            return failed;
        }
        PublishedResult result;
        const bool notify_published =
            publication.state != PublicationState::Cancelled && publication.primary_cid.empty();
        if (publication.state != PublicationState::Cancelled)
            publication.state = PublicationState::Published;
        update_publisher_bitrate(pc);
        update_capture_diagnostics(true);
        if (publication.source == livekit::MICROPHONE)
            result.mute_requests = sync_microphone_mute(runtime, true);
        result.negotiate = true;
        if (publication.primary_cid.empty() && publication.subscribed_quality &&
            detail::subscribed_codec_requested(*publication.subscribed_quality, "h264")) {
            request_backup(publication, runtime);
            result.send_more = true;
        }
        if (notify_published)
            notify(callbacks_.on_published, response.track());
        return result;
    }

    void LiveKitClient::Impl::Publications::stop_publication(Publication& publication,
                                                             webrtc::PeerConnectionInterface* pc,
                                                             bool& needs_negotiate,
                                                             bool& needs_readiness,
                                                             bool notify_stopped) {
        if (publication.state == PublicationState::Removing)
            return;
        const bool first_stop = publication.state != PublicationState::Cancelled;
        if (first_stop && publication.primary_cid.empty()) {
            for (auto& [cid, backup] : entries_) {
                if (backup.primary_cid == publication.cid)
                    stop_publication(backup, pc, needs_negotiate, needs_readiness, notify_stopped);
            }
        }
        if (first_stop) {
            publication.track->set_enabled(false);
            publication.state = PublicationState::Cancelled;
            LOG_INFO() << "Media publication event=stop call_id=" << call_id_ << " cid=" << publication.cid
                       << " publication=" << publication.info.sid();
            update_capture_diagnostics(true);
            if (notify_stopped && publication.source == livekit::SCREEN_SHARE && publication.primary_cid.empty())
                notify(callbacks_.on_screen_share_stopped);
            if (publication.source == livekit::SCREEN_SHARE) {
                dual_screen_protection_ = {};
                if (!publication.primary_cid.empty())
                    apply_video_bitrates();
            }
            if (publication.source == livekit::MICROPHONE ||
                (publication.source == livekit::SCREEN_SHARE && publication.primary_cid.empty())) {
                const bool was_protecting = screen_voice_protection_.active();
                screen_voice_protection_ = {};
                if (was_protecting && publication.source == livekit::MICROPHONE)
                    apply_video_bitrates();
            }
            update_publisher_bitrate(pc);
        }
        if (publication.transceiver && negotiation_.acknowledged(publication.offer) && pc) {
            const auto result = pc->RemoveTrackOrError(publication.transceiver->sender());
            if (!result.ok()) {
                notify(callbacks_.on_error, detail::rtc_error_message("LiveKit unpublish", result));
                return;
            }
            if (publication.video_source)
                release_encoders(*publication.transceiver->sender());
            publication.state = PublicationState::Removing;
            negotiation_.removing(publication.offer);
            needs_negotiate = true;
        } else if (first_stop) {
            needs_readiness = true;
        }
    }

    bool LiveKitClient::Impl::Publications::retry_hybrid_tile_fallback(Publication& publication,
                                                                       WebRtcRuntime::Impl& runtime,
                                                                       webrtc::PeerConnectionInterface* pc,
                                                                       bool& needs_negotiate,
                                                                       bool& needs_readiness) {
        if (publication.source != livekit::SCREEN_SHARE || publication.codec != VideoCodec::HybridTile ||
            !publication.primary_cid.empty() || publication.fallback_attempted ||
            !publication.fallback_codec.has_value())
            return false;
        publication.fallback_attempted = true;
        const auto fallback_codec = *publication.fallback_codec;
        Publication replacement;
        replacement.source = publication.source;
        replacement.cid = next_publication_cid();
        replacement.width = publication.width;
        replacement.height = publication.height;
        replacement.max_fps = publication.max_fps;
        replacement.codec = fallback_codec;
        replacement.video_source = publication.video_source;
        replacement.fallback_attempted = true;
        if (!create_track(replacement, runtime))
            return false;
        LOG_WARNING() << "LiveKit: HYBRIDTILE1 rejected for cid=" << publication.cid
                      << ", retrying once with codec=" << detail::publication_codec(replacement.source, fallback_codec)
                      << " cid=" << replacement.cid;
        const std::string old_cid = publication.cid;
        stop_publication(publication, pc, needs_negotiate, needs_readiness, /*notify_stopped=*/false);
        if (!publication.transceiver && !publication.ack_pending)
            entries_.erase(old_cid);
        entries_.emplace(replacement.cid, std::move(replacement));
        return true;
    }

    LiveKitClient::Impl::Publications::StopResult
    LiveKitClient::Impl::Publications::fail(const std::string& cid,
                                            std::string reason,
                                            WebRtcRuntime::Impl& runtime,
                                            webrtc::PeerConnectionInterface* pc) {
        const auto it = entries_.find(cid);
        if (it == entries_.end())
            return {};
        const bool was_cancelled = it->second.state == PublicationState::Cancelled;
        const auto source = it->second.source;
        const bool primary = it->second.primary_cid.empty();
        it->second.ack_pending = false;
        StopResult result;
        if (!was_cancelled &&
            retry_hybrid_tile_fallback(it->second, runtime, pc, result.negotiate, result.update_readiness)) {
            result.send_more = true;
            return result;
        }
        if (was_cancelled && !it->second.transceiver) {
            const auto screen_source = it->second.source == livekit::SCREEN_SHARE ? it->second.video_source : nullptr;
            entries_.erase(it);
            release_screen_demand_if_unused(this, entries_, screen_source);
            result.update_readiness = true;
            return result;
        }
        stop_publication(it->second, pc, result.negotiate, result.update_readiness);
        if (!it->second.transceiver) {
            const auto screen_source = it->second.source == livekit::SCREEN_SHARE ? it->second.video_source : nullptr;
            entries_.erase(it);
            release_screen_demand_if_unused(this, entries_, screen_source);
        }
        if (was_cancelled) {
            result.update_readiness = true;
            return result;
        }
        if (primary && source == livekit::MICROPHONE) {
            result.rejoin_reason = std::move(reason);
            return result;
        }
        notify(callbacks_.on_error, std::move(reason));
        if (primary)
            notify(callbacks_.on_publish_failed, source);
        result.update_readiness = true;
        return result;
    }

    LiveKitClient::Impl::Publications::StopResult
    LiveKitClient::Impl::Publications::unpublish(livekit::TrackSource source, webrtc::PeerConnectionInterface* pc) {
        StopResult result;
        if (std::erase_if(entries_, [source](const auto& item) {
                return item.second.source == source && item.second.state == PublicationState::Queued;
            }) > 0) {
            result.update_readiness = true;
        }
        for (auto& [cid, publication] : entries_) {
            if (publication.source == source)
                stop_publication(publication, pc, result.negotiate, result.update_readiness);
        }
        return result;
    }

    LiveKitClient::Impl::Publications::StopResult
    LiveKitClient::Impl::Publications::on_unpublished(std::string_view track_sid, webrtc::PeerConnectionInterface* pc) {
        StopResult result;
        for (auto& [cid, publication] : entries_) {
            if (publication.info.sid() == track_sid)
                stop_publication(publication, pc, result.negotiate, result.update_readiness);
        }
        return result;
    }

    void LiveKitClient::Impl::Publications::on_muted_by_server(const livekit::MuteTrackRequest& request,
                                                               WebRtcRuntime::Impl& runtime) {
        for (auto& [cid, publication] : entries_) {
            if (publication.info.sid() == request.sid()) {
                publication.server_muted = request.muted();
                const bool muted = request.muted() || (publication.source == livekit::MICROPHONE && microphone_muted());
                if (publication.source == livekit::MICROPHONE && runtime.echo_reference)
                    runtime.echo_reference->set_muted(muted);
                publication.track->set_enabled(!muted);
            }
        }
    }

    bool LiveKitClient::Impl::Publications::microphone_muted() const {
        return voice_mode_ != handlers::VoiceMode::Active;
    }

    VideoBitrateMode
    LiveKitClient::Impl::Publications::publication_video_bitrate_mode(livekit::TrackSource source) const {
        return source == livekit::SCREEN_SHARE && screen_voice_protection_.active() ? VideoBitrateMode::Adaptive
                                                                                    : video_bitrate_mode_;
    }

    std::vector<livekit::SignalRequest>
    LiveKitClient::Impl::Publications::sync_microphone_mute(WebRtcRuntime::Impl& runtime, bool joined) {
        std::vector<livekit::SignalRequest> requests;
        for (auto& [cid, publication] : entries_) {
            if (publication.source != livekit::MICROPHONE || !publication.live())
                continue;
            const bool muted = microphone_muted() || publication.server_muted;
            if (runtime.echo_reference)
                runtime.echo_reference->set_muted(muted);
            publication.track->set_enabled(!muted);
            if (joined && !publication.info.sid().empty()) {
                livekit::SignalRequest request;
                request.mutable_mute()->set_sid(publication.info.sid());
                request.mutable_mute()->set_muted(muted);
                requests.push_back(std::move(request));
            }
        }
        return requests;
    }

    std::vector<livekit::SignalRequest> LiveKitClient::Impl::Publications::set_voice_mode(handlers::VoiceMode mode,
                                                                                          WebRtcRuntime::Impl& runtime,
                                                                                          bool joined) {
        voice_mode_ = mode;
        for (auto& [cid, publication] : entries_) {
            if (publication.source == livekit::MICROPHONE)
                publication.server_muted = false;
        }
        return sync_microphone_mute(runtime, joined);
    }

    void LiveKitClient::Impl::Publications::on_dynacast(const livekit::SubscribedQualityUpdate& update,
                                                        WebRtcRuntime::Impl& runtime,
                                                        webrtc::PeerConnectionInterface* pc) {
        for (auto& [cid, publication] : entries_) {
            if (publication.info.sid() != update.track_sid())
                continue;
            publication.subscribed_quality = update;
            if (publication.primary_cid.empty() && detail::subscribed_codec_requested(update, "h264"))
                request_backup(publication, runtime);
        }
        apply_video_bitrates();
        update_publisher_bitrate(pc);
    }

    void LiveKitClient::Impl::Publications::apply_publication_quality(
        const Publication& publication,
        std::vector<webrtc::RtpEncodingParameters>& encodings) const {
        const auto* policy = detail::publication_policy(publication.source, publication.profile);
        if (!policy || policy->type != livekit::VIDEO)
            return;
        const auto codec = detail::publication_codec(publication.source, publication.codec);
        if (publication.subscribed_quality)
            detail::apply_dynacast(*publication.subscribed_quality, *policy, encodings, codec);
        if (publication.source == livekit::SCREEN_SHARE)
            for (auto& encoding : encodings) encoding.max_framerate = publication.max_fps;
        detail::apply_video_bitrate(*policy,
                                    publication.width,
                                    publication.height,
                                    encodings,
                                    publication_video_bitrate_mode(publication.source),
                                    codec,
                                    channel_media_);
    }

    void LiveKitClient::Impl::Publications::update_capture_diagnostics(bool active_client) const {
        for (const auto& [cid, publication] : entries_) {
            if (publication.source != livekit::SCREEN_SHARE || !publication.video_source ||
                !publication.primary_cid.empty())
                continue;
            // SCREEN_SHARE sources enter through publish_screen(const ScreenCapture&).
            auto* source = static_cast<detail::DesktopVideoSource*>(publication.video_source.get());
            source->set_diagnostic_context("call_id=" + call_id_ + " cid=" + cid +
                                           " publication=" + publication.info.sid());
            const bool active =
                active_client && std::ranges::any_of(entries_, [&](const auto& entry) {
                    const auto& candidate = entry.second;
                    if (!candidate.live() || candidate.video_source != publication.video_source ||
                        !candidate.transceiver)
                        return false;
                    const auto parameters = candidate.transceiver->sender()->GetParameters();
                    return std::ranges::any_of(parameters.encodings, &webrtc::RtpEncodingParameters::active);
                });
            const bool wants_bgra = active_client && std::ranges::any_of(entries_, [&](const auto& entry) {
                                        const auto& candidate = entry.second;
                                        return candidate.live() && candidate.source == livekit::SCREEN_SHARE &&
                                               candidate.codec == VideoCodec::HybridTile &&
                                               candidate.video_source == publication.video_source;
                                    });
            if (!active_client) {
                source->clear_diagnostic_dynacast(this);
                source->clear_prefer_bgra(this);
            } else {
                source->set_prefer_bgra(wants_bgra, this);
                if (publication.transceiver)
                    source->set_diagnostic_dynacast(active, this);
            }
        }
    }

    bool LiveKitClient::Impl::Publications::apply_video_bitrates(
        Publication* pending_publication,
        std::vector<webrtc::RtpEncodingParameters>* pending_encodings) {
        struct Update {
            Publication* publication;
            webrtc::RtpParameters parameters;
            std::vector<webrtc::RtpEncodingParameters> previous;
            bool preference_changed;
        };
        std::vector<Update> updates;
        updates.reserve(entries_.size());
        std::map<std::string, detail::ScreenEncodings> screens;
        const auto group_screen = [&](Publication& publication, auto& encodings) {
            if (publication.source != livekit::SCREEN_SHARE || encodings.empty())
                return;
            auto& group = screens[publication.primary_cid.empty() ? publication.cid : publication.primary_cid];
            // Screen shares have one full-resolution encoding per codec.
            if (publication.codec == VideoCodec::H264)
                group.h264 = &encodings.front();
            else
                group.primary = &encodings.front();
        };
        for (auto& [cid, publication] : entries_) {
            const auto* policy = detail::publication_policy(publication.source, publication.profile);
            if (!publication.transceiver || !policy || policy->type != livekit::VIDEO || !publication.live())
                continue;
            auto parameters = publication.transceiver->sender()->GetParameters();
            auto previous = parameters.encodings;
            const auto preference = parameters.degradation_preference;
            apply_publication_quality(publication, parameters.encodings);
            parameters.degradation_preference = policy->degradation;
            const bool changed = preference != parameters.degradation_preference;
            auto& update =
                updates.emplace_back(Update{&publication, std::move(parameters), std::move(previous), changed});
            group_screen(publication, update.parameters.encodings);
        }
        if (pending_publication && pending_encodings)
            group_screen(*pending_publication, *pending_encodings);
        const auto screen_mode = publication_video_bitrate_mode(livekit::SCREEN_SHARE);
        bool dual = false;
        std::optional<int> headroom;
        for (auto& [cid, encodings] : screens) {
            if (!encodings.dual_active())
                continue;
            dual = true;
            detail::limit_screen_bitrate(encodings, screen_mode, channel_media_);
            if (dual_screen_protection_.active())
                headroom = encodings.reserve_headroom();
        }
        if (!dual)
            dual_screen_protection_ = {};

        for (const bool increasing : {false, true}) {
            for (auto& update : updates) {
                if (!update.preference_changed && update.previous == update.parameters.encodings)
                    continue;
                if ((active_bitrate(update.parameters.encodings) > active_bitrate(update.previous)) != increasing)
                    continue;
                auto& sender = *update.publication->transceiver->sender();
                if (const auto failure = sender.SetParameters(update.parameters); !failure.ok()) {
                    notify(callbacks_.on_error, detail::rtc_error_message("LiveKit video bitrate parameters", failure));
                    return false;
                }
                if (std::ranges::any_of(update.previous, &webrtc::RtpEncodingParameters::active) &&
                    std::ranges::none_of(update.parameters.encodings, &webrtc::RtpEncodingParameters::active)) {
                    release_encoders(sender);
                }
            }
        }
        dual_headroom_bps_ = headroom;
        update_capture_diagnostics(true);
        return true;
    }

    void LiveKitClient::Impl::Publications::update_publisher_bitrate(webrtc::PeerConnectionInterface* pc) {
        if (!pc)
            return;
        int video_bitrate = 0;
        int screen_bitrate = 0;
        int audio_bitrate = 0;
        if (video_bitrate_mode_ == VideoBitrateMode::Static) {
            for (const auto& [cid, publication] : entries_) {
                if (!publication.transceiver || !publication.live())
                    continue;
                const auto* policy = detail::publication_policy(publication.source);
                if (policy->type == livekit::AUDIO) {
                    audio_bitrate += detail::audio_bitrate_bps(*policy, channel_media_);
                    continue;
                }
                for (const auto& encoding : publication.transceiver->sender()->GetParameters().encodings) {
                    if (!encoding.active)
                        continue;
                    if (publication.source == livekit::SCREEN_SHARE)
                        screen_bitrate += encoding.max_bitrate_bps.value_or(0);
                    else
                        video_bitrate += encoding.min_bitrate_bps.value_or(0);
                }
            }
        }
        video_bitrate += screen_bitrate;
        // Recovery must fit the current nominal media budget, without startup padding.
        const int media_budget = video_bitrate ? video_bitrate + audio_bitrate + dual_headroom_bps_.value_or(0) : 0;
        const int budget = media_budget + video_bitrate / livekit_config::kStaticBitrateHeadroomDivisor;
        webrtc::BitrateSettings bitrate;
        const bool protect = screen_voice_protection_.active() || dual_headroom_bps_.has_value();
        if (!protect || screen_bitrate != publisher_screen_bps_ || media_budget != publisher_media_budget_bps_)
            screen_recovery_ = {};
        bitrate.min_bitrate_bps = protect ? screen_recovery_.minimum_bps() : budget;
        // A temporary release of the floor must preserve the congestion estimate.
        if (!protect && *bitrate.min_bitrate_bps > 0 && publisher_media_budget_bps_ != media_budget)
            bitrate.start_bitrate_bps = budget;
        if (publisher_min_bitrate_bps_ != bitrate.min_bitrate_bps || bitrate.start_bitrate_bps) {
            if (const auto failure = pc->SetBitrate(bitrate); !failure.ok()) {
                screen_recovery_ = {};
                notify(callbacks_.on_error, detail::rtc_error_message("LiveKit publisher bitrate", failure));
                return;
            }
            LOG_INFO() << "LiveKit publisher bitrate mode=" << static_cast<int>(video_bitrate_mode_)
                       << " voice_protection=" << screen_voice_protection_.active()
                       << " dual_screen_protection=" << dual_headroom_bps_.has_value()
                       << " min_bps=" << *bitrate.min_bitrate_bps << " start_budget_bps=" << budget;
        }
        publisher_protected_ = protect;
        publisher_screen_bps_ = screen_bitrate;
        publisher_media_budget_bps_ = media_budget;
        publisher_min_bitrate_bps_ = bitrate.min_bitrate_bps;
    }

    void LiveKitClient::Impl::Publications::apply_audio_bitrates() {
        for (auto& [cid, publication] : entries_) {
            const auto* policy = detail::publication_policy(publication.source);
            if (!publication.transceiver || !policy || policy->type != livekit::AUDIO || !publication.live())
                continue;
            auto& sender = *publication.transceiver->sender();
            auto parameters = sender.GetParameters();
            const int bitrate = detail::audio_bitrate_bps(*policy, channel_media_);
            bool changed = false;
            for (auto& encoding : parameters.encodings) {
                if (encoding.max_bitrate_bps != bitrate) {
                    encoding.max_bitrate_bps = bitrate;
                    changed = true;
                }
            }
            if (!changed)
                continue;
            if (const auto failure = sender.SetParameters(parameters); !failure.ok())
                notify(callbacks_.on_error, detail::rtc_error_message("LiveKit audio bitrate parameters", failure));
        }
    }

    bool LiveKitClient::Impl::Publications::set_channel_media(handlers::ChannelMedia value,
                                                              webrtc::PeerConnectionInterface* pc) {
        if (channel_media_ == value)
            return false;
        LOG_INFO() << "Media publication event=channel_media_settings call_id=" << call_id_;
        channel_media_ = std::move(value);
        apply_audio_bitrates();
        apply_video_bitrates();
        update_publisher_bitrate(pc);
        return true;
    }

    void LiveKitClient::Impl::Publications::set_video_bitrate_mode(VideoBitrateMode mode,
                                                                   webrtc::PeerConnectionInterface* pc) {
        if (video_bitrate_mode_ == mode)
            return;
        LOG_INFO() << "Media publication event=bitrate_mode call_id=" << call_id_
                   << " previous=" << static_cast<int>(video_bitrate_mode_) << " current=" << static_cast<int>(mode);
        video_bitrate_mode_ = mode;
        screen_voice_protection_ = {};
        dual_screen_protection_ = {};
        apply_video_bitrates();
        update_publisher_bitrate(pc);
    }

    void LiveKitClient::Impl::Publications::reset_publisher_budget() {
        screen_voice_protection_ = {};
        dual_screen_protection_ = {};
        screen_recovery_ = {};
        publisher_protected_ = false;
        publisher_screen_bps_ = 0;
        dual_headroom_bps_.reset();
        publisher_min_bitrate_bps_.reset();
        publisher_media_budget_bps_ = 0;
    }

    void LiveKitClient::Impl::Publications::update_screen_protection(const LiveKitPort::Stats& stats,
                                                                     webrtc::PeerConnectionInterface* pc) {
        if (video_bitrate_mode_ == VideoBitrateMode::Static && publisher_media_budget_bps_ > 0) {
            screen_voice_protection_.update(stats, publisher_media_budget_bps_);
            dual_screen_protection_.update(stats, publisher_media_budget_bps_);
            bool protect = screen_voice_protection_.active() || dual_screen_protection_.active();
            if (protect && publisher_protected_ &&
                screen_recovery_.update(stats,
                                        publisher_screen_bps_,
                                        publisher_media_budget_bps_,
                                        screen_voice_protection_.active())) {
                screen_voice_protection_ = {};
                dual_screen_protection_ = {};
                protect = false;
            }
            if (publisher_protected_ != protect || dual_headroom_bps_.has_value() != dual_screen_protection_.active()) {
                screen_recovery_ = {};
                if (apply_video_bitrates())
                    update_publisher_bitrate(pc);
            } else if (protect && publisher_min_bitrate_bps_ != screen_recovery_.minimum_bps()) {
                update_publisher_bitrate(pc);
            }
        }
    }

    void LiveKitClient::Impl::Publications::retry_hardware(const LiveKitPort::Stats& stats,
                                                           WebRtcRuntime::Impl& runtime) {
        std::vector<webrtc::scoped_refptr<webrtc::RtpSenderInterface>> senders;
        for (const auto& [cid, publication] : entries_) {
            if (publication.source != livekit::SCREEN_SHARE || !publication.live() || !publication.transceiver)
                continue;
            const auto mid = publication.transceiver->mid();
            const bool software = std::ranges::any_of(stats.publisher.outbound, [&](const auto& stream) {
                const auto* video = stream.video();
                return mid == stream.mid && video && !video->encoder_implementation.empty() &&
                       !video->power_efficient_encoder;
            });
            if (software)
                senders.push_back(publication.transceiver->sender());
        }
        if (senders.empty() || !runtime.retry_hardware_encoding())
            return;
        // Recreate WebRTC's send stream to leave its sticky software fallback, retaining the codec and track.
        for (const auto& sender : senders) release_encoders(*sender);
    }

    void LiveKitClient::Impl::Publications::clear() {
        std::vector<webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface>> screens;
        for (const auto& [cid, publication] : entries_) {
            if (publication.source == livekit::SCREEN_SHARE && publication.video_source)
                screens.push_back(publication.video_source);
        }
        entries_.clear();
        for (const auto& screen : screens) {
            auto* desktop = static_cast<detail::DesktopVideoSource*>(screen.get());
            desktop->clear_diagnostic_dynacast(this);
            desktop->clear_prefer_bgra(this);
        }
    }

    std::optional<unsigned> LiveKitClient::Impl::Publications::begin_offer() {
        const auto next = negotiation_.begin_offer();
        if (!next)
            return std::nullopt;
        for (auto& [cid, publication] : entries_) {
            if (publication.transceiver)
                negotiation_.include(publication.offer);
        }
        return next;
    }

    void LiveKitClient::Impl::Publications::mark_offer_sent(unsigned serial) { negotiation_.mark_offer_sent(serial); }

    void LiveKitClient::Impl::Publications::resume_negotiation() { negotiation_.resume(); }

    std::optional<unsigned> LiveKitClient::Impl::Publications::accept_answer(unsigned wire_serial,
                                                                             std::string_view sdp) {
        return negotiation_.accept_answer(wire_serial, sdp);
    }

    bool LiveKitClient::Impl::Publications::expects_local_description(unsigned serial) const {
        return negotiation_.expects_local(serial);
    }

    detail::PublisherNegotiation::AnswerResult
    LiveKitClient::Impl::Publications::accept_applied_answer(unsigned serial) {
        return negotiation_.answer_applied(serial);
    }

    LiveKitClient::Impl::Publications::AnswerFinishResult
    LiveKitClient::Impl::Publications::finish_answer(WebRtcRuntime::Impl& runtime,
                                                     webrtc::PeerConnectionInterface* pc) {
        std::vector<webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface>> removed_screens;
        std::erase_if(entries_, [this, &removed_screens](const auto& entry) {
            const auto& publication = entry.second;
            const bool erase =
                (publication.state == PublicationState::Removing && negotiation_.acknowledged(publication.offer)) ||
                (publication.state == PublicationState::Cancelled && !publication.transceiver &&
                 !publication.ack_pending);
            if (erase && publication.source == livekit::SCREEN_SHARE && publication.video_source)
                removed_screens.push_back(publication.video_source);
            return erase;
        });
        for (const auto& removed : removed_screens) release_screen_demand_if_unused(this, entries_, removed);
        AnswerFinishResult result;
        bool unused_readiness = false;
        for (auto& [cid, publication] : entries_) {
            if (publication.state == PublicationState::Cancelled && publication.transceiver)
                stop_publication(publication, pc, result.negotiate, unused_readiness);
        }
        std::vector<std::string> rejected_hybrid;
        for (const auto& [cid, publication] : entries_) {
            if (publication.source != livekit::SCREEN_SHARE || publication.codec != VideoCodec::HybridTile ||
                !publication.primary_cid.empty() || publication.fallback_attempted ||
                publication.state != PublicationState::Published || !publication.transceiver ||
                !negotiation_.acknowledged(publication.offer))
                continue;
            const auto params = publication.transceiver->sender()->GetParameters();
            if (params.codecs.empty() || !absl::EqualsIgnoreCase(params.codecs.front().name, "HYBRIDTILE1")) {
                rejected_hybrid.push_back(cid);
            }
        }
        for (const auto& cid : rejected_hybrid) {
            if (const auto it = entries_.find(cid); it != entries_.end()) {
                if (retry_hybrid_tile_fallback(it->second, runtime, pc, result.negotiate, unused_readiness)) {
                    result.send_more = true;
                } else {
                    const auto stop =
                        fail(cid, "LiveKit HYBRIDTILE1 SDP rejected and fallback failed: " + cid, runtime, pc);
                    result.negotiate |= stop.negotiate;
                    result.send_more |= stop.send_more;
                }
            }
        }
        apply_video_bitrates();
        update_publisher_bitrate(pc);
        return result;
    }

    bool LiveKitClient::Impl::Publications::offer_pending(unsigned serial) const {
        return negotiation_.pending(serial);
    }

    bool LiveKitClient::Impl::Publications::negotiation_started() const { return negotiation_.started(); }

    std::size_t LiveKitClient::Impl::Publications::count() const { return entries_.size(); }

    bool LiveKitClient::Impl::Publications::has_live() const {
        return std::ranges::any_of(entries_, [](const auto& entry) { return entry.second.live(); });
    }

    bool LiveKitClient::Impl::Publications::has_transceiver() const {
        return std::ranges::any_of(entries_, [](const auto& entry) { return entry.second.transceiver != nullptr; });
    }

    bool LiveKitClient::Impl::Publications::has_published() const {
        return std::ranges::any_of(entries_,
                                   [](const auto& entry) { return entry.second.state == PublicationState::Published; });
    }

    bool LiveKitClient::Impl::Publications::has_published_screen() const {
        return std::ranges::any_of(entries_, [](const auto& entry) {
            return entry.second.source == livekit::SCREEN_SHARE && entry.second.state == PublicationState::Published;
        });
    }

    bool LiveKitClient::Impl::Publications::ready_for_transport() const {
        for (const auto& [cid, publication] : entries_) {
            if (publication.state == PublicationState::Removing ||
                (publication.state == PublicationState::Cancelled && publication.transceiver)) {
                return false;
            }
            if (!publication.live())
                continue;
            if (publication.state != PublicationState::Published || !publication.transceiver ||
                !negotiation_.acknowledged(publication.offer)) {
                return false;
            }
        }
        return negotiation_.stable();
    }

    bool LiveKitClient::Impl::Publications::has_required_live(const std::set<livekit::TrackSource>& required) const {
        return std::ranges::all_of(required, [this](auto source) {
            return std::ranges::any_of(entries_, [source](const auto& entry) {
                const auto& publication = entry.second;
                return publication.primary_cid.empty() && publication.source == source && publication.live();
            });
        });
    }

    handlers::VoiceMode LiveKitClient::Impl::Publications::voice_mode() const { return voice_mode_; }

    const handlers::ChannelMedia& LiveKitClient::Impl::Publications::channel_media() const { return channel_media_; }

    void LiveKitClient::Impl::Publications::append_sync_tracks(livekit::SyncState& sync) const {
        for (const auto& [cid, publication] : entries_) {
            if (publication.info.sid().empty() || publication.state == PublicationState::Removing ||
                !publication.primary_cid.empty()) {
                continue;
            }
            auto* published = sync.add_publish_tracks();
            published->set_cid(cid);
            *published->mutable_track() = publication.info;
        }
    }

    void LiveKitClient::Impl::Publications::collect_stats(SessionStats& publisher_stats,
                                                          LiveKitPort::Stats& out) const {
        for (const auto& [cid, publication] : entries_) {
            if (!publication.transceiver)
                continue;
            const auto mid = publication.transceiver->mid();
            if (mid)
                out.published[*mid] = publication.source;
            const auto parameters = publication.transceiver->sender()->GetParameters();
            for (auto& stream : publisher_stats.outbound) {
                if (mid != stream.mid)
                    continue;
                const auto encoding =
                    std::ranges::find(parameters.encodings, stream.rid, &webrtc::RtpEncodingParameters::rid);
                if (encoding != parameters.encodings.end()) {
                    stream.min_bitrate_bps = encoding->min_bitrate_bps;
                    stream.max_bitrate_bps = encoding->max_bitrate_bps;
                }
            }
        }
    }

    std::map<std::string, std::string> LiveKitClient::Impl::Publications::sids_by_mid() const {
        std::map<std::string, std::string> by_mid;
        for (const auto& [cid, publication] : entries_) {
            if (publication.transceiver) {
                if (const auto mid = publication.transceiver->mid())
                    by_mid[*mid] = publication.info.sid();
            }
        }
        return by_mid;
    }

    void LiveKitClient::Impl::Publications::log() const {
        for (const auto& [cid, publication] : entries_) {
            if (!publication.transceiver || detail::publication_policy(publication.source)->type != livekit::VIDEO)
                continue;
            for (const auto& encoding : publication.transceiver->sender()->GetParameters().encodings) {
                LOG_INFO() << "LiveKit publish settings sid=" << publication.info.sid() << " cid=" << cid
                           << " mid=" << publication.transceiver->mid().value_or("")
                           << " codec=" << detail::publication_codec(publication.source, publication.codec)
                           << " rid=" << encoding.rid << " active=" << encoding.active
                           << " max_fps=" << encoding.max_framerate.value_or(0)
                           << " max_bitrate=" << encoding.max_bitrate_bps.value_or(0);
            }
        }
    }

    webrtc::PeerConnectionInterface* LiveKitClient::Impl::publisher_pc() const {
        return peers[livekit::PUBLISHER].core ? peers[livekit::PUBLISHER].core->current_pc().get() : nullptr;
    }

    void LiveKitClient::Impl::publish_audio(livekit::TrackSource source) {
        if (!publications.publish_audio(source, *runtime))
            return;
        transport_connected = false;
        send_publications();
    }

    void LiveKitClient::Impl::publish_video(livekit::TrackSource source,
                                            VideoSourcePtr video_source,
                                            VideoCodec codec,
                                            int max_fps,
                                            PublicationProfile profile) {
        const auto result =
            publications
                .publish_video(source, std::move(video_source), codec, max_fps, profile, *runtime, publisher_pc());
        for (const auto& [cid, request] : result.refresh_dimensions) refresh_screen_dimensions(cid, request);
        if (!result.added)
            return;
        transport_connected = false;
        if (!result.await_frame_cid.empty())
            await_frame(result.await_frame_cid);
        send_publications();
    }

    void LiveKitClient::Impl::await_frame(const std::string& cid) {
        after(kPublicationFrameRetry, [this, cid] {
            switch (publications.check_frame_dimensions(cid)) {
                case LiveKitClient::Impl::Publications::FrameCheck::Done:
                    return;
                case LiveKitClient::Impl::Publications::FrameCheck::Retry:
                    await_frame(cid);
                    return;
                case LiveKitClient::Impl::Publications::FrameCheck::Ready:
                    send_publications();
                    return;
            }
            LOG_ERROR() << "LiveKit: unknown frame check state";
        });
    }

    void LiveKitClient::Impl::refresh_screen_dimensions(const std::string& cid, uint64_t request) {
        if (publications.refresh_screen_dimensions(cid, request, publisher_pc()))
            after(kPublicationFrameRetry, [this, cid, request] { refresh_screen_dimensions(cid, request); });
    }

    void LiveKitClient::Impl::publication_failed(const std::string& cid, std::string reason) {
        auto result = publications.fail(cid, std::move(reason), *runtime, publisher_pc());
        if (result.rejoin_reason) {
            request_rejoin(std::move(*result.rejoin_reason));
            return;
        }
        if (result.negotiate)
            negotiate();
        if (result.send_more)
            send_publications();
        if (result.update_readiness)
            update_readiness();
    }

    void LiveKitClient::Impl::request_answered(const livekit::RequestResponse& response) {
        if (!response.has_add_track() || response.reason() == livekit::RequestResponse::OK ||
            response.reason() == livekit::RequestResponse::QUEUED)
            return;
        publication_failed(response.add_track().cid(),
                           "LiveKit refused publication " + response.add_track().cid() + ": " + response.message());
    }

    void LiveKitClient::Impl::send_publications() {
        if (state != State::Joined)
            return;
        const auto server = ScreenCodecSupport::from_server(enabled_publish_codecs);
        auto requests = publications.take_pending_requests(*runtime, server);
        for (auto& pending : requests.ready) {
            auto cid = std::move(pending.cid);
            signal.send(std::move(pending.request));
            after(livekit_config::kPublishTimeout, [this, cid = std::move(cid)] {
                publications.expire_cancelled_unacked(cid);
                if (state == State::Joined && publications.is_awaiting_ack(cid))
                    publication_failed(cid, "LiveKit publication acknowledgement timed out: " + cid);
            });
        }
        if (const auto& cid = requests.unsupported_screen_cid)
            publication_failed(*cid, "LiveKit: no common codec for screen sharing: " + *cid);
    }

    void LiveKitClient::Impl::published(const livekit::TrackPublishedResponse& response) {
        if (state != State::Joined)
            return;
        auto result = publications.on_published(response, *runtime, publisher_pc());
        if (result.retry_budget) {
            after(kPublicationFrameRetry, [this, response] {
                if (publications.is_requested(response.cid()))
                    published(response);
            });
            return;
        }
        if (result.rejoin_reason) {
            request_rejoin(std::move(*result.rejoin_reason));
            return;
        }
        for (auto& request : result.mute_requests) signal.send(std::move(request));
        if (result.negotiate)
            negotiate();
        if (result.send_more)
            send_publications();
        if (result.update_readiness)
            update_readiness();
    }

    void LiveKitClient::Impl::unpublish(livekit::TrackSource source) {
        const auto result = publications.unpublish(source, publisher_pc());
        if (result.negotiate)
            negotiate();
        if (result.update_readiness)
            update_readiness();
    }

    void LiveKitClient::Impl::unpublished(const livekit::TrackUnpublishedResponse& response) {
        const auto result = publications.on_unpublished(response.track_sid(), publisher_pc());
        if (result.negotiate)
            negotiate();
        if (result.update_readiness)
            update_readiness();
    }

    void LiveKitClient::Impl::muted_by_server(const livekit::MuteTrackRequest& request) {
        publications.on_muted_by_server(request, *runtime);
    }

    void LiveKitClient::Impl::send_voice() {
        if (state != State::Joined || mode == Mode::PreviewOnly)
            return;
        livekit::SignalRequest request;
        (*request.mutable_update_metadata()->mutable_attributes())["voice"] =
            handlers::to_string(publications.voice_mode());
        signal.send(std::move(request));
    }

    void LiveKitClient::Impl::set_voice_mode(handlers::VoiceMode mode_value) {
        for (auto& request : publications.set_voice_mode(mode_value, *runtime, state == State::Joined))
            signal.send(std::move(request));
        send_voice();
        for (auto& [receiver, remote] : remotes) apply_sound(remote);
    }

    void LiveKitClient::Impl::set_audio_processing(AudioProcessingSettings settings_value) {
        runtime->set_echo_cancellation(settings_value.echo_cancellation);
        runtime->ensure_peer_connection_factory();
        runtime->factory->CreateAudioSource(detail::to_audio_options(settings_value));
    }

    void LiveKitClient::Impl::dynacast(const livekit::SubscribedQualityUpdate& update) {
        publications.on_dynacast(update, *runtime, publisher_pc());
        send_publications();
    }

    void LiveKitClient::Impl::set_channel_media(handlers::ChannelMedia value) {
        if (!publications.set_channel_media(std::move(value), publisher_pc()))
            return;
        for (auto& [receiver, remote] : remotes)
            detail::apply_audio_receive_delay(*remote.receiver,
                                              remote.track ? &*remote.track : nullptr,
                                              publications.channel_media());
    }

    void LiveKitClient::Impl::set_video_bitrate_mode(VideoBitrateMode mode_value) {
        publications.set_video_bitrate_mode(mode_value, publisher_pc());
    }
} // namespace driscord::media
