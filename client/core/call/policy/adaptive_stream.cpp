#include "call/policy/adaptive_stream.hpp"
#include "call/participant_key.hpp"
#include "media/media_config.hpp"
#include <algorithm>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>

namespace driscord::call {
    AdaptiveStream::AdaptiveStream(std::function<void(livekit::UpdateTrackSettings)> send)
        : send_(std::move(send)) {}

    void AdaptiveStream::tracks(std::vector<media::LiveKitTrack> tracks) {
        tracks_ = std::move(tracks);
        track_keys_.clear();
        track_keys_.reserve(tracks_.size());
        video_tracks_by_view_.clear();
        camera_tracks_by_key_.clear();
        screen_tracks_by_key_.clear();

        std::set<std::string_view> active_sids;
        for (size_t index = 0; index < tracks_.size(); ++index) {
            const auto& track = tracks_[index];
            active_sids.insert(track.info.sid());
            auto key = participant_key_from_identity(track.identity);
            const auto source = track.info.source();
            if (track.info.type() == livekit::VIDEO) {
                const auto kind = source == livekit::SCREEN_SHARE ? TileKind::Stream : TileKind::Participant;
                video_tracks_by_view_[ViewportKey{key, kind}].push_back(index);
            }
            if (source == livekit::CAMERA) {
                camera_tracks_by_key_[key].push_back(index);
            } else if (source == livekit::SCREEN_SHARE) {
                screen_tracks_by_key_[key].push_back(index);
            }
            track_keys_.push_back(std::move(key));
        }

        std::erase_if(sent_, [&](const auto& entry) { return !active_sids.contains(entry.first); });

        for (size_t index = 0; index < tracks_.size(); ++index) {
            update_track(index);
        }
    }

    void AdaptiveStream::viewport(TileViewport viewport) {
        std::optional<ViewportKey> old_target;
        if (const auto existing = views_.find(viewport.id); existing != views_.end()) {
            old_target = ViewportKey{existing->second.key, existing->second.kind};
            if (const auto bucket = views_by_target_.find(*old_target); bucket != views_by_target_.end()) {
                bucket->second.erase(viewport.id);
                if (bucket->second.empty()) {
                    views_by_target_.erase(bucket);
                }
            }
        }

        std::optional<ViewportKey> new_target;
        if (viewport.width <= 0 || viewport.height <= 0 || viewport.key.empty()) {
            views_.erase(viewport.id);
        } else {
            new_target = ViewportKey{viewport.key, viewport.kind};
            views_by_target_[*new_target].insert(viewport.id);
            views_.insert_or_assign(viewport.id, std::move(viewport));
        }

        if (old_target && old_target != new_target) {
            update_view_target(*old_target);
        }
        if (new_target) {
            update_view_target(*new_target);
        }
    }

    void AdaptiveStream::focus(const Focus& focus) {
        const auto* screen = std::get_if<StreamFocus>(&focus);
        std::string next_pinned = screen && screen->phase == StreamFocus::Phase::Live ? screen->key : std::string{};
        if (next_pinned == pinned_screen_) {
            return;
        }
        const auto old_pinned = std::exchange(pinned_screen_, std::move(next_pinned));
        if (!old_pinned.empty()) {
            if (const auto it = screen_tracks_by_key_.find(old_pinned); it != screen_tracks_by_key_.end()) {
                for (const size_t index : it->second) update_track(index);
            }
        }
        if (!pinned_screen_.empty()) {
            if (const auto it = screen_tracks_by_key_.find(pinned_screen_); it != screen_tracks_by_key_.end()) {
                for (const size_t index : it->second) update_track(index);
            }
        }
    }

    void AdaptiveStream::speaking(const std::vector<std::string>& keys) {
        std::set<std::string> next(keys.begin(), keys.end());
        if (next == speakers_) {
            return;
        }
        std::vector<std::string> changed;
        std::set_symmetric_difference(speakers_.begin(),
                                      speakers_.end(),
                                      next.begin(),
                                      next.end(),
                                      std::back_inserter(changed));
        speakers_ = std::move(next);
        for (const auto& key : changed) {
            if (const auto it = camera_tracks_by_key_.find(key); it != camera_tracks_by_key_.end()) {
                for (const size_t index : it->second) update_track(index);
            }
        }
    }

    void AdaptiveStream::clear() {
        tracks_.clear();
        track_keys_.clear();
        video_tracks_by_view_.clear();
        camera_tracks_by_key_.clear();
        screen_tracks_by_key_.clear();
        views_.clear();
        views_by_target_.clear();
        sent_.clear();
        speakers_.clear();
        pinned_screen_.clear();
    }

    void AdaptiveStream::update_view_target(const ViewportKey& target) {
        const auto it = video_tracks_by_view_.find(target);
        if (it == video_tracks_by_view_.end()) {
            return;
        }
        for (const size_t index : it->second) {
            update_track(index);
        }
    }

    void AdaptiveStream::update_track(size_t index) {
        using namespace media::livekit_config;
        const auto& track = tracks_[index];
        const auto source = track.info.source();
        const auto& key = track_keys_[index];

        TrackSettingValues next;
        next.priority = kCameraPriority;
        if (source == livekit::MICROPHONE)
            next.priority = kVoicePriority;
        else if (source == livekit::SCREEN_SHARE_AUDIO)
            next.priority = kStreamAudioPriority;
        else if (source == livekit::SCREEN_SHARE && key == pinned_screen_)
            next.priority = kPinnedScreenPriority;
        else if (source == livekit::CAMERA && speakers_.contains(key))
            next.priority = kSpeakerPriority;

        if (track.info.type() == livekit::VIDEO) {
            next.is_video = true;
            const auto kind = source == livekit::SCREEN_SHARE ? TileKind::Stream : TileKind::Participant;
            if (const auto bucket = views_by_target_.find(ViewportKey{key, kind}); bucket != views_by_target_.end()) {
                for (const uint64_t id : bucket->second) {
                    const auto& view = views_.at(id);
                    auto width = static_cast<unsigned>(view.width);
                    auto height = static_cast<unsigned>(view.height);
                    if (source == livekit::SCREEN_SHARE && track.info.width() && track.info.height()) {
                        // Request the picture that fits the monitor, excluding letterbox space.
                        const uint64_t across = uint64_t(width) * track.info.height();
                        const uint64_t down = uint64_t(height) * track.info.width();
                        if (across <= down)
                            height = std::max(1u, static_cast<unsigned>(across / track.info.width()));
                        else
                            width = std::max(1u, static_cast<unsigned>(down / track.info.height()));
                    }
                    next.width = std::max(next.width, width);
                    next.height = std::max(next.height, height);
                }
            }
            next.disabled = next.width == 0 || next.height == 0;
        }

        const auto [it, inserted] = sent_.try_emplace(track.info.sid(), next);
        if (!inserted && it->second == next) {
            return;
        }
        it->second = next;

        livekit::UpdateTrackSettings settings;
        settings.add_track_sids(track.info.sid());
        settings.set_priority(next.priority);
        if (next.is_video) {
            settings.set_width(next.width);
            settings.set_height(next.height);
            settings.set_disabled(next.disabled);
        }
        send_(std::move(settings));
    }
} // namespace driscord::call
