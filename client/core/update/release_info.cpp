#include "update/release_info.hpp"

#include "utils/log.hpp"

#include <algorithm>
#include <utility>

namespace driscord::update {

    ReleaseInfoTracker::ReleaseInfoTracker(std::vector<minisign::PublicKey> trusted_keys,
                                           ArtifactTarget target,
                                           std::string channel,
                                           std::string project)
        : trusted_keys_(std::move(trusted_keys))
        , target_(target)
        , channel_(std::move(channel))
        , project_(std::move(project)) {}

    void ReleaseInfoTracker::add(std::uint64_t request,
                                 std::string channel,
                                 std::string manifest_url,
                                 std::optional<Version> version) {
        checks_.push_back({.stage = Check::Stage::Manifest,
                           .request = request,
                           .channel = std::move(channel),
                           .manifest_url = std::move(manifest_url),
                           .version = std::move(version),
                           .unverified_manifest = {}});
    }

    bool ReleaseInfoTracker::waits_for(std::uint64_t request) const { return find(request) != checks_.end(); }

    bool ReleaseInfoTracker::awaits_signature(std::uint64_t request) const {
        const auto check = find(request);
        return check != checks_.end() && check->stage == Check::Stage::Signature;
    }

    bool ReleaseInfoTracker::of_the_track(std::uint64_t request) const {
        const auto check = find(request);
        return check != checks_.end() && !check->version;
    }

    std::string
    ReleaseInfoTracker::manifest_arrived(std::uint64_t request, std::string manifest, std::uint64_t signature_request) {
        const auto check = find(request);
        if (check == checks_.end()) {
            return {};
        }
        check->unverified_manifest = std::move(manifest);
        check->stage = Check::Stage::Signature;
        check->request = signature_request;
        return check->manifest_url + ".minisig";
    }

    void ReleaseInfoTracker::signature_arrived(std::uint64_t request, const std::string& signature) {
        const auto check = find(request);
        if (check == checks_.end()) {
            return;
        }
        auto manifest =
            verified_manifest(check->unverified_manifest, signature, check->channel, trusted_keys_, target_, project_);
        if (!manifest) {
            return rejected(check, manifest.error());
        }
        if (check->version && !(manifest->version == *check->version)) {
            return rejected(check, "manifest describes a different version");
        }
        if (check->version) {
            checks_.erase(check);
            return list(std::move(*manifest));
        }
        latest_candidates_.push_back(
            {.manifest = std::move(*manifest), .manifest_url = std::move(check->manifest_url)});
        checks_.erase(check);
    }

    void ReleaseInfoTracker::failed(std::uint64_t request, const std::string& reason) {
        const auto check = find(request);
        if (check == checks_.end()) {
            return;
        }
        return rejected(check, reason);
    }

    void ReleaseInfoTracker::rejected(std::vector<Check>::iterator check, const std::string& reason) {
        LOG_WARNING() << "update: release notes unavailable from " << check->manifest_url << ": " << reason;
        // The track's own channel is the last word; a missing beta leaves it
        // to decide alone.
        const bool last_word = !check->version && check->channel == channel_;
        checks_.erase(check);
        if (last_word) {
            latest_channels_.clear();
            latest_candidates_.clear();
        }
    }

    void ReleaseInfoTracker::ask_latest(std::vector<std::string> channels) {
        cancel_latest();
        latest_channels_ = std::move(channels);
    }

    void ReleaseInfoTracker::cancel_latest() {
        std::erase_if(checks_, [](const Check& check) { return !check.version; });
        latest_channels_.clear();
        latest_candidates_.clear();
    }

    std::optional<std::string> ReleaseInfoTracker::advance_latest() {
        if (!latest_channels_.empty()) {
            auto channel = std::move(latest_channels_.front());
            latest_channels_.erase(latest_channels_.begin());
            return channel;
        }
        if (const auto latest = newest(latest_candidates_)) {
            show(latest->manifest);
        }
        latest_candidates_.clear();
        return std::nullopt;
    }

    void ReleaseInfoTracker::forget_listed() {
        std::erase_if(checks_, [](const Check& check) { return check.version.has_value(); });
    }

    void ReleaseInfoTracker::keep_listed(std::span<const Release> releases) {
        std::erase_if(listed_, [releases](const ReleaseNotes& notes) {
            return std::ranges::none_of(releases, [&notes](const Release& release) {
                return release.version == notes.version && release.channel == notes.channel;
            });
        });
    }

    void ReleaseInfoTracker::show(const Manifest& manifest) {
        latest_notes_ = manifest.notes;
        notes_version_ = latest_notes_.empty() ? std::string{} : manifest.version.to_string();
    }

    void ReleaseInfoTracker::list(Manifest manifest) {
        std::erase_if(listed_, [&manifest](const ReleaseNotes& notes) {
            return notes.version == manifest.version && notes.channel == manifest.channel;
        });
        if (manifest.notes.empty()) {
            return;
        }
        listed_.push_back(
            {.version = manifest.version, .channel = manifest.channel, .notes = std::move(manifest.notes)});
        std::ranges::sort(listed_, [](const ReleaseNotes& a, const ReleaseNotes& b) { return a.version > b.version; });
    }

    std::vector<ReleaseInfoTracker::Check>::iterator ReleaseInfoTracker::find(std::uint64_t request) {
        return std::ranges::find(checks_, request, &Check::request);
    }

    std::vector<ReleaseInfoTracker::Check>::const_iterator ReleaseInfoTracker::find(std::uint64_t request) const {
        return std::ranges::find(checks_, request, &Check::request);
    }

    const std::string& ReleaseInfoTracker::latest_notes() const noexcept { return latest_notes_; }
    const std::string& ReleaseInfoTracker::notes_version() const noexcept { return notes_version_; }
    const std::vector<ReleaseNotes>& ReleaseInfoTracker::listed() const noexcept { return listed_; }

} // namespace driscord::update
