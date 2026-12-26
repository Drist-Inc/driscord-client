#include "update/policy.hpp"

#include "update/staging.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace {
    constexpr std::size_t kMaxManifestBytes = 64 * 1024;
    constexpr std::size_t kMaxSignatureBytes = 4 * 1024;
    constexpr std::size_t kMaxIndexBytes = 512 * 1024;
    constexpr double kProgressStep = 0.01;
    constexpr auto kNoCompatibleUpdate = "no update on this channel meets the minimum supported version";
    namespace fs = std::filesystem;
    using namespace driscord;
    using namespace driscord::update;

    std::string_view origin_of(std::string_view url) {
        const auto scheme_end = url.find("://");
        if (scheme_end == std::string_view::npos || scheme_end == 0) {
            return {};
        }
        return url.substr(0, url.find_first_of("/?#", scheme_end + 3));
    }

    std::string resolve(std::string_view document, std::string_view relative) {
        return std::string(document.substr(0, document.rfind('/') + 1)) + std::string(relative);
    }

    fs::path from_utf8(std::string_view text) {
        return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
    }

    bool announces(CheckKind kind) {
        switch (kind) {
            case CheckKind::Background:
                return true;
            case CheckKind::Manual:
            case CheckKind::Refresh:
            case CheckKind::Startup:
                return false;
        }
        LOG_ERROR() << "update: unknown check kind " << static_cast<int>(kind);
        return false;
    }

    bool reports_failure(CheckKind kind) {
        switch (kind) {
            case CheckKind::Manual:
            case CheckKind::Startup:
                return true;
            case CheckKind::Background:
            case CheckKind::Refresh:
                return false;
        }
        LOG_ERROR() << "update: unknown check kind " << static_cast<int>(kind);
        return true;
    }

    bool rechecks(UpdateState state) {
        switch (state) {
            case UpdateState::Idle:
            case UpdateState::UpToDate:
            // An offer holds no files yet, so nothing is lost by asking the
            // channel again; the build it names may have been superseded
            // since the check that found it.
            case UpdateState::UpdateAvailable:
            case UpdateState::Error:
                return true;
            case UpdateState::Disabled:
            case UpdateState::Checking:
            case UpdateState::Downloading:
            case UpdateState::Verifying:
            case UpdateState::Extracting:
            case UpdateState::ReadyToApply:
            case UpdateState::Applying:
                return false;
        }
        LOG_ERROR() << "update: unknown state " << static_cast<int>(state);
        return false;
    }

    bool holds_files(UpdateState state) {
        switch (state) {
            case UpdateState::Downloading:
            case UpdateState::Verifying:
            case UpdateState::Extracting:
            case UpdateState::ReadyToApply:
            case UpdateState::Applying:
                return true;
            case UpdateState::Disabled:
            case UpdateState::Idle:
            case UpdateState::Checking:
            case UpdateState::UpToDate:
            case UpdateState::UpdateAvailable:
            case UpdateState::Error:
                return false;
        }
        LOG_ERROR() << "update: unknown state " << static_cast<int>(state);
        return true;
    }

    UpdateState unpacking_state(Artifact artifact) {
        switch (artifact) {
            case Artifact::Image:
            case Artifact::Apk:
            case Artifact::Installer:
                return UpdateState::Verifying;
            case Artifact::Archive:
                return UpdateState::Extracting;
        }
        LOG_ERROR() << "update: unknown artifact " << static_cast<int>(artifact);
        return UpdateState::Extracting;
    }
} // namespace

namespace driscord::update {

    bool busy(UpdateState state) {
        switch (state) {
            case UpdateState::Checking:
            case UpdateState::Downloading:
            case UpdateState::Verifying:
            case UpdateState::Extracting:
            case UpdateState::Applying:
                return true;
            case UpdateState::Disabled:
            case UpdateState::Idle:
            case UpdateState::UpToDate:
            case UpdateState::UpdateAvailable:
            case UpdateState::ReadyToApply:
            case UpdateState::Error:
                return false;
        }
        LOG_ERROR() << "update: unknown state " << static_cast<int>(state);
        return false;
    }

    UpdateService::UpdateService(Config config, const Stored& stored, Ports ports, Listener listener, Delays delays)
        : ports_(std::move(ports))
        , listener_(std::move(listener))
        , config_(std::move(config))
        , delays_(delays)
        , current_(Version::parse(config_.current_version).value_or(Version{}))
        , failed_version_(Version::parse(stored.failed_version))
        , automatic_updates_(stored.automatic_updates.value_or(config_.automatic_checks))
        , track_(parse_track(stored.track).value_or(default_track(current_)))
        , notice_{.shown = std::nullopt, .dismissed = stored.dismissed}
        , release_info_(config_.trusted_keys, config_.target, config_.channel, config_.project) {
        if (!config_.base_url.empty() && !config_.trusted_keys.empty()) {
            stage_ = Stage::Idle;
        }
        view_ = make_view();
    }

    void UpdateService::start(Clock::time_point now) {
        if (config_.layout.portable()) {
            arm(Timer::Cleanup, now + delays_.cleanup);
        }
        if (stage_ == Stage::Off || !config_.automatic_checks) {
            return;
        }
        arm(Timer::Check, now + delays_.first_check);
    }

    void UpdateService::begin_startup(Clock::time_point now) {
        if (deferred_until_restart_ && !update_required())
            return;
        if (startup_ != Startup::None && stage_ != Stage::Failed)
            return;
        start_startup_check(Startup::Automatic, now);
    }

    void UpdateService::start_startup_check(Startup intent, Clock::time_point now) {
        if (stage_ == Stage::Off || holds_files(shown_state()))
            return;
        const auto checking = shown_state() == UpdateState::Checking;
        if (checking && check_.wanted)
            return;

        startup_ = intent;
        arm(Timer::Startup, now + delays_.startup_check);
        if (checking && check_.track == track_) {
            check_.kind = CheckKind::Startup;
            return publish();
        }
        if (checking)
            stage_ = Stage::Idle;
        return check(CheckKind::Startup);
    }

    void UpdateService::end_startup() {
        startup_ = Startup::None;
        disarm(Timer::Startup);
    }

    void UpdateService::continue_startup() {
        if (update_required() || stage_ == Stage::Applying)
            return;
        end_startup();
        return publish();
    }

    void UpdateService::defer_until_restart() {
        if (deferred_until_restart_)
            return;
        deferred_until_restart_ = true;
        LOG_INFO() << "[update] event=call_defer required=" << update_required();
        cancel_deferred_update();
        return publish();
    }

    void UpdateService::cancel_deferred_update() {
        if (!deferred_until_restart_ || update_required() || stage_ == Stage::Applying)
            return;
        if (startup_ == Startup::Automatic)
            end_startup();
        // A download can outlive "Continue startup" and still be automatic.
        if (download_ && download_->automatic)
            stop_download(Stage::Available);
        if (!check_.wanted && offer_.manifest.version > current_ &&
            (stage_ == Stage::Available || stage_ == Stage::Unpacking || stage_ == Stage::ReadyInPlace))
            notice_.announce(offer_.manifest.version);
    }

    void UpdateService::set_automatic_updates(bool enabled) {
        if (automatic_updates_ == enabled)
            return;
        automatic_updates_ = enabled;
        if (ports_.automatic_updates)
            ports_.automatic_updates(enabled);
        if (!enabled && startup_ == Startup::Automatic && shown_state() != UpdateState::Checking &&
            stage_ != Stage::Applying) {
            end_startup();
            if (stage_ == Stage::Downloading)
                stop_download(Stage::Available);
        }
        return publish();
    }

    void UpdateService::stop_download(Stage next) {
        const auto request = pending_request_;
        download_.reset();
        disarm(Timer::Stall);
        stage_ = next;
        ports_.cancel(request);
    }

    void UpdateService::set_minimum_version(std::string_view version, Clock::time_point) {
        const auto parsed = Version::parse(version);
        if ((!version.empty() && !parsed) || minimum_version_ == parsed)
            return;
        minimum_version_ = parsed;
        cancel_deferred_update();

        if (stage_ == Stage::UpToDate && update_required())
            return failed(kNoCompatibleUpdate);
        if (compatible(offer_.manifest.version))
            return publish();
        switch (stage_) {
            case Stage::Downloading: {
                const auto request = pending_request_;
                fail("this update does not meet the minimum supported version");
                ports_.cancel(request);
                return publish();
            }
            case Stage::Available:
            case Stage::ReadyInPlace:
            case Stage::ReadyByHand:
                return failed("this update does not meet the minimum supported version");
            case Stage::Off:
            case Stage::Idle:
            case Stage::CheckingManifest:
            case Stage::CheckingSignature:
            case Stage::UpToDate:
            case Stage::Unpacking:
            case Stage::Applying:
            case Stage::Failed:
                return publish();
        }
        LOG_ERROR() << "update: unknown stage " << static_cast<int>(stage_);
    }

    bool UpdateService::compatible(const Version& version) const {
        return !minimum_version_ || version >= *minimum_version_;
    }

    bool UpdateService::update_required() const { return !compatible(current_); }

    void UpdateService::check(CheckKind kind) {
        if (stage_ == Stage::Off || busy(shown_state())) {
            return;
        }
        auto channels = track_channels(track_, config_.channel, config_.beta_channel);
        if (channels.empty()) {
            return;
        }
        if (kind != CheckKind::Startup)
            end_startup();
        check_.begin(kind, track_, stage_, std::move(channels));
        release_info_.cancel_latest();
        const auto first = *check_.next_channel();
        fetch_manifest(first, channel_url(first) + "latest.json");
        return publish();
    }

    void UpdateService::download(Clock::time_point now) {
        if (stage_ != Stage::Available) {
            return;
        }
        start_download(now);
        return publish();
    }

    void UpdateService::download_required(Clock::time_point now) {
        if (!update_required())
            return;
        if (stage_ == Stage::ReadyInPlace && compatible(offer_.manifest.version))
            return apply();
        if (stage_ != Stage::Available)
            return start_startup_check(Startup::Required, now);
        startup_ = Startup::Required;
        disarm(Timer::Startup);
        return download(now);
    }

    void UpdateService::apply() {
        if (stage_ != Stage::ReadyInPlace) {
            return;
        }
        if (!compatible(offer_.manifest.version))
            return failed("this update does not meet the minimum supported version");
        const auto staged = staged_.path;
        stage_ = Stage::Applying;
        staged_.attempts = 1;
        if (config_.target.artifact == Artifact::Apk)
            ports_.install_apk(staged);
        else if (config_.target.artifact == Artifact::Installer)
            ports_.run_installer(staged, config_.layout.root_dir);
        else
            ports_.apply(config_.layout, staged);
        return publish();
    }

    bool UpdateService::confirm_apply() {
        if (stage_ != Stage::Applying)
            return false;
        // Once the first attempt has released live activities, finish the swap or its recovery.
        if (staged_.attempts > 1)
            return true;
        const bool automatic = startup_ == Startup::Automatic;
        if (automatic && deferred_until_restart_ && !update_required()) {
            stage_ = Stage::ReadyInPlace;
            cancel_deferred_update();
            LOG_INFO() << "[update] event=apply_deferred reason=call version=" << offer_.manifest.version.to_string();
            publish();
            return false;
        }
        LOG_INFO() << "[update] event=apply version=" << offer_.manifest.version.to_string()
                   << " automatic=" << automatic << " required=" << update_required()
                   << " deferred=" << deferred_until_restart_;
        return true;
    }

    void UpdateService::install_version(std::string_view version, std::string_view channel) {
        const auto wanted = Version::parse(version);
        const auto channels = listed_channels(config_.channel, config_.beta_channel);
        if (stage_ == Stage::Off || busy(shown_state()) || !wanted || !compatible(*wanted) ||
            std::ranges::find(channels, channel) == channels.end()) {
            return;
        }
        end_startup();
        const std::string chosen(channel);
        check_.wanted = *wanted;
        check_.channels_left.clear();
        check_.candidates.clear();
        fetch_manifest(chosen, channel_url(chosen) + wanted->to_string() + "/manifest.json");
        return publish();
    }

    void UpdateService::load_releases() {
        if (stage_ == Stage::Off) {
            return;
        }
        load_release_indexes();
        load_latest_notes();
    }

    void UpdateService::load_release_indexes() {
        release_info_.forget_listed();
        std::vector<std::pair<std::uint64_t, std::string>> requests;
        for (auto& channel : track_channels(track_, config_.channel, config_.beta_channel)) {
            requests.emplace_back(next_request(), std::move(channel));
        }
        listing_.start(track_, requests);
        for (const auto& [request, channel] : requests) {
            ports_.fetch(request, channel_url(channel), kMaxIndexBytes);
        }
    }

    void UpdateService::show_release_notes(std::string_view version, std::string_view channel) {
        const auto wanted = Version::parse(version);
        const auto channels = listed_channels(config_.channel, config_.beta_channel);
        if (stage_ == Stage::Off || !wanted || std::ranges::find(channels, channel) == channels.end()) {
            return;
        }
        start_notes_check(std::string(channel), wanted);
    }

    void UpdateService::load_latest_notes() {
        if (stage_ == Stage::Off) {
            return;
        }
        release_info_.cancel_latest();
        if (rechecks(shown_state())) {
            return check(CheckKind::Refresh);
        }
        if ((stage_ == Stage::CheckingManifest || stage_ == Stage::CheckingSignature) && !check_.wanted &&
            check_.track == track_) {
            return;
        }
        release_info_.ask_latest(track_channels(track_, config_.channel, config_.beta_channel));
        return next_latest_notes();
    }

    void UpdateService::next_latest_notes() {
        // Notes are shown, never acted on: what is offered, downloading or
        // staged stays the business of check(), which guards its own
        // requests. These notes may well describe a newer build than the one
        // the user is already installing.
        if (auto channel = release_info_.advance_latest()) {
            return start_notes_check(std::move(*channel));
        }
        return publish();
    }

    void UpdateService::start_notes_check(std::string channel, std::optional<Version> version) {
        const auto request = next_request();
        const auto url = channel_url(channel) + (version ? version->to_string() + "/manifest.json" : "latest.json");
        release_info_.add(request, std::move(channel), url, std::move(version));
        ports_.fetch(request, url, kMaxManifestBytes);
    }

    void UpdateService::notes_fetched(std::uint64_t request, const Fetched& result) {
        if (result && !release_info_.awaits_signature(request)) {
            const auto signature = next_request();
            ports_.fetch(signature, release_info_.manifest_arrived(request, *result, signature), kMaxSignatureBytes);
            return;
        }
        const bool of_the_track = release_info_.of_the_track(request);
        if (result) {
            release_info_.signature_arrived(request, *result);
        } else {
            release_info_.failed(request, result.error());
        }
        if (of_the_track) {
            return next_latest_notes();
        }
        return publish();
    }

    void UpdateService::dismiss() {
        if (auto latest = latest_version(); !latest.empty()) {
            notice_.dismissed = latest;
            ports_.dismissed(latest);
        }
        notice_.shown.reset();
        return publish();
    }

    void UpdateService::choose_track(std::string_view track) {
        const auto chosen = parse_track(track);
        if (!chosen || *chosen == track_) {
            return;
        }
        track_ = *chosen;
        release_info_.cancel_latest();
        ports_.track(track_);
        if (listing_.started()) {
            releases_.clear();
            release_info_.keep_listed(releases_);
            load_release_indexes();
        }
        if (!check_.wanted && shown_state() == UpdateState::Checking &&
            (track_ == Track::Stable || check_.kind == CheckKind::Startup)) {
            // The new request supersedes the old one without extending the startup deadline.
            stage_ = Stage::Idle;
            return check(startup_ == Startup::None ? CheckKind::Manual : CheckKind::Startup);
        }
        if (stage_ != Stage::Applying)
            end_startup();
        if (incompatible_track() && stage_ != Stage::Applying && stage_ != Stage::Unpacking) {
            if (stage_ == Stage::Downloading)
                stop_download(Stage::Idle);
            discard_offer();
        }
        publish();
        if (rechecks(shown_state()))
            return check(CheckKind::Manual);
        load_latest_notes();
    }

    bool UpdateService::incompatible_track() const {
        return track_ == Track::Stable && !check_.wanted &&
               (offer_.manifest.version.is_prerelease() ||
                (!offer_.manifest.channel.empty() && offer_.manifest.channel != config_.channel));
    }

    void UpdateService::discard_offer() {
        if (!staged_.archive.empty())
            ports_.discard(staged_.archive);
        else if (!staged_.path.empty())
            ports_.discard(staged_.path);
        offer_ = {};
        staged_ = {};
        stage_ = Stage::Idle;
    }

    void UpdateService::fetched(std::uint64_t request, const Fetched& result, Clock::time_point now) {
        if ((stage_ == Stage::CheckingManifest || stage_ == Stage::CheckingSignature) && pending_request_ == request) {
            return manifest_fetched(result, now);
        }
        if (release_info_.waits_for(request)) {
            return notes_fetched(request, result);
        }
        return index_fetched(request, result);
    }

    void UpdateService::manifest_fetched(const Fetched& result, Clock::time_point now) {
        if (!result) {
            return manifest_missing(result.error(), now);
        }
        if (stage_ == Stage::CheckingSignature) {
            const auto manifest = std::move(check_.manifest);
            return signature_fetched(manifest, *result, now);
        }
        pending_request_ = next_request();
        check_.manifest = *result;
        stage_ = Stage::CheckingSignature;
        ports_.fetch(pending_request_, check_.url + ".minisig", kMaxSignatureBytes);
    }

    void
    UpdateService::signature_fetched(const std::string& manifest, const std::string& signature, Clock::time_point now) {
        auto parsed = verified_manifest(manifest,
                                        signature,
                                        check_.channel,
                                        config_.trusted_keys,
                                        config_.target,
                                        config_.project);
        if (!parsed) {
            return check_failed(parsed.error());
        }
        return manifest_verified(std::move(*parsed), now);
    }

    void UpdateService::check_failed(std::string error) {
        // Only a check the user asked for reports that the channel could not
        // answer. An incidental one leaves the build an earlier check already
        // verified standing: it holds no files, and trading a working offer
        // for an error message helps nobody.
        if (check_.kind == CheckKind::Startup)
            end_startup();
        if (check_.wanted || reports_failure(check_.kind) || check_.before != Stage::Available ||
            !compatible(offer_.manifest.version)) {
            return failed(std::move(error));
        }
        LOG_WARNING() << "update: " << error << "; keeping " << offer_.manifest.version.to_string();
        stage_ = Stage::Available;
        return publish();
    }

    void UpdateService::manifest_missing(const std::string& reason, Clock::time_point now) {
        const auto error = "update check failed: " + reason;
        if (check_.wanted) {
            return failed("build " + check_.wanted->to_string() +
                          " cannot be installed: its signed manifest is missing (" + error + ")");
        }
        if (check_.channel == config_.channel) {
            return check_failed(error);
        }
        LOG_INFO() << "update: no " << check_.channel << " channel: " << error;
        return next_channel(now);
    }

    void UpdateService::manifest_verified(Manifest manifest, Clock::time_point now) {
        if (!check_.wanted && check_.track == Track::Stable && manifest.version.is_prerelease())
            return check_failed("manifest rejected: stable channel returned a prerelease");
        Candidate candidate{.manifest = std::move(manifest), .manifest_url = check_.url};
        if (check_.wanted) {
            if (!(candidate.manifest.version == *check_.wanted)) {
                return failed("manifest rejected: it describes " + candidate.manifest.version.to_string());
            }
            offer_ = std::move(candidate);
            stage_ = Stage::Available;
            start_download(now);
            return publish();
        }
        check_.candidates.push_back(std::move(candidate));
        return next_channel(now);
    }

    void UpdateService::next_channel(Clock::time_point now) {
        if (const auto channel = check_.next_channel()) {
            return fetch_manifest(*channel, channel_url(*channel) + "latest.json");
        }
        auto best = update::newest(check_.candidates);
        if (!best) {
            return check_failed("update check failed: no channel answered");
        }
        check_.candidates.clear();
        return offer(std::move(*best), check_.kind, now);
    }

    void UpdateService::offer(Candidate candidate, CheckKind kind, Clock::time_point now) {
        const auto version = candidate.manifest.version;
        if (update_required() && !compatible(version))
            return check_failed(kNoCompatibleUpdate);
        if (check_.track == track_) {
            release_info_.show(candidate.manifest);
        }
        offer_ = std::move(candidate);
        if (kind == CheckKind::Startup) {
            disarm(Timer::Startup);
            const auto install = startup_ == Startup::Required ||
                                 (startup_ == Startup::Automatic && automatic_updates_ && failed_version_ != version);
            if (version > current_ && check_.track == track_ && install) {
                stage_ = Stage::Available;
                start_download(now);
                return publish();
            }
            end_startup();
        }
        if (!(version > current_)) {
            latest_ = version;
            stage_ = Stage::UpToDate;
            if (announces(kind)) {
                notice_.shown.reset();
            }
            return publish();
        }
        stage_ = Stage::Available;
        if (announces(kind) || (kind == CheckKind::Startup && deferred_until_restart_ && !update_required())) {
            notice_.announce(version);
        }
        return publish();
    }

    void UpdateService::index_fetched(std::uint64_t request, const Fetched& result) {
        auto releases = listing_.answered(request, result ? std::optional(*result) : std::nullopt, current_);
        if (!releases) {
            return;
        }
        releases_ = std::move(*releases);
        load_release_notes();
        return publish();
    }

    void UpdateService::load_release_notes() {
        release_info_.keep_listed(releases_);
        for (const auto& release : releases_) {
            start_notes_check(release.channel, release.version);
        }
    }

    void
    UpdateService::download_data(std::uint64_t request, std::span<const std::uint8_t> chunk, Clock::time_point now) {
        if (stage_ != Stage::Downloading || pending_request_ != request) {
            return;
        }
        download_->last_data = now;
        if (!download_->check.add(chunk)) {
            fail("download size mismatch");
            ports_.cancel(request);
            return publish();
        }
        if (download_->advance()) {
            if (view_.state == UpdateState::Downloading) {
                if (view_.progress == download_->shown_progress) {
                    return;
                }
                view_.progress = download_->shown_progress;
                if (listener_.progress) {
                    listener_.progress(view_.progress);
                } else if (listener_.view) {
                    listener_.view(view_);
                }
                return;
            }
            return publish();
        }
    }

    void UpdateService::download_finished(std::uint64_t request, const Outcome& outcome) {
        if (stage_ != Stage::Downloading || pending_request_ != request) {
            return;
        }
        if (!outcome) {
            return failed("download failed: " + outcome.error());
        }
        if (auto verdict = download_->check.finish(); !verdict) {
            const auto part = download_->part;
            fail(std::move(verdict.error()));
            ports_.discard(part);
            return publish();
        }
        auto part = std::move(download_->part);
        auto file = std::move(download_->file);
        const auto unpack = next_request();
        pending_request_ = unpack;
        download_.reset();
        disarm(Timer::Stall);
        staged_ = {.path = file};
        stage_ = Stage::Unpacking;
        switch (config_.target.artifact) {
            case Artifact::Apk:
                ports_.stage_apk(unpack, part, file);
                return publish();
            case Artifact::Installer:
                ports_.stage_installer(unpack, part, file);
                return publish();
            case Artifact::Image:
                ports_.stage_image(unpack, part, file);
                return publish();
            case Artifact::Archive: {
                auto payload = staging_dir() / "payload";
                staged_ = {.path = payload, .archive = file};
                ports_.extract(unpack, part, file, payload);
                return publish();
            }
        }

        LOG_ERROR() << "update: unknown artifact " << static_cast<int>(config_.target.artifact);
        fail("unknown update artifact");
        ports_.discard(part);
        return publish();
    }

    void UpdateService::unpack_finished(std::uint64_t request, const Outcome& outcome) {
        if (stage_ != Stage::Unpacking || pending_request_ != request) {
            return;
        }
        // The archive worker owns the staging directory until this callback.
        if (incompatible_track()) {
            discard_offer();
            return check(CheckKind::Manual);
        }
        if (!outcome) {
            return failed(outcome.error());
        }
        if (!compatible(offer_.manifest.version))
            return failed("this update does not meet the minimum supported version");
        staged_.hint = apply_hint(config_.target.artifact,
                                  config_.layout.kind,
                                  staging_in_install_dir(),
                                  display_path(staging_dir()));
        stage_ = staged_.hint.empty() ? Stage::ReadyInPlace : Stage::ReadyByHand;
        if (stage_ == Stage::ReadyInPlace && config_.target.artifact != Artifact::Apk &&
            (startup_ == Startup::Required || (startup_ == Startup::Automatic && automatic_updates_)))
            return apply();
        return publish();
    }

    void UpdateService::apk_install_finished(const Outcome& outcome) {
        if (stage_ != Stage::Applying || config_.target.artifact != Artifact::Apk)
            return;
        // Android owns installation and may be canceled; keep the verified APK for retry.
        stage_ = Stage::ReadyInPlace;
        staged_.hint = outcome ? "Finish installation in the Android installer." : outcome.error();
        publish();
    }

    void UpdateService::apply_finished(const SwapResult& result, Clock::time_point now) {
        if (stage_ != Stage::Applying) {
            return;
        }
        if (result) {
            ports_.restart(config_.layout.relaunch_path, config_.layout.root_dir);
            return;
        }
        // Nothing changed, so trying again is safe. A file in use by a process
        // that is exiting frees up within moments; anything else fails the same
        // way a few more times and is then reported.
        if (result.error().rollback == Rollback::Restored && staged_.attempts < kApplyAttempts) {
            ++staged_.attempts;
            arm(Timer::Apply, now + delays_.apply_retry);
            return;
        }
        return failed(swap_error_text(result.error(), config_.layout));
    }

    void UpdateService::restart_failed() {
        if (stage_ != Stage::Applying) {
            return;
        }
        return failed("the new version is installed but could not be started; restart manually");
    }

    void UpdateService::installer_failed(std::string error) {
        if (stage_ != Stage::Applying || config_.target.artifact != Artifact::Installer) {
            return;
        }
        return failed(std::move(error));
    }

    void UpdateService::timer(Timer timer, std::uint64_t serial, Clock::time_point now) {
        if (!timers_.fired(timer, serial)) {
            return;
        }
        switch (timer) {
            case Timer::Cleanup:
                return cleanup_fired(serial);
            case Timer::Check:
                return check_fired(serial, now);
            case Timer::Stall:
                return stall_fired(serial, now);
            case Timer::Apply:
                if (stage_ == Stage::Applying) {
                    ports_.apply(config_.layout, staged_.path);
                }
                return;
            case Timer::Startup:
                if (startup_ != Startup::None && shown_state() == UpdateState::Checking)
                    return check_failed("update check timed out");
                return;
        }
        LOG_ERROR() << "update: unknown timer " << static_cast<int>(timer);
    }

    void UpdateService::cleanup_fired(std::uint64_t) {
        if (!holds_files(shown_state())) {
            ports_.clean_up(config_.layout.root_dir);
        }
    }

    void UpdateService::check_fired(std::uint64_t, Clock::time_point now) {
        arm(Timer::Check, now + delays_.period);
        if (rechecks(shown_state())) {
            check(CheckKind::Background);
        }
    }

    void UpdateService::stall_fired(std::uint64_t, Clock::time_point now) {
        if (stage_ != Stage::Downloading) {
            return;
        }
        const auto due = download_->last_data + delays_.stall;
        if (now < due) {
            return arm(Timer::Stall, due);
        }
        const auto quiet = std::chrono::duration_cast<std::chrono::seconds>(delays_.stall).count();
        const auto request = pending_request_;
        fail("download failed: no data for " + std::to_string(quiet) + " s");
        ports_.cancel(request);
        return publish();
    }

    void UpdateService::fetch_manifest(const std::string& channel, std::string url) {
        pending_request_ = next_request();
        check_.channel = channel;
        check_.url = std::move(url);
        check_.manifest.clear();
        stage_ = Stage::CheckingManifest;
        ports_.fetch(pending_request_, check_.url, kMaxManifestBytes);
    }

    std::string UpdateService::offer_download_url() const {
        auto url = resolve(offer_.manifest_url, offer_.manifest.file.url);
        const auto origin = origin_of(url);
        return !origin.empty() && origin == origin_of(config_.base_url) ? std::move(url) : std::string{};
    }

    void UpdateService::start_download(Clock::time_point now) {
        if (!compatible(offer_.manifest.version)) {
            fail("this update does not meet the minimum supported version");
            return;
        }
        const auto url = offer_download_url();
        if (url.empty()) {
            fail("artifact url leaves the update origin");
            return;
        }
        const auto dir = staging_dir() / "download";
        const auto request = next_request();
        pending_request_ = request;
        download_.emplace(Download{.check = DownloadCheck(offer_.manifest.file),
                                   .part = dir / from_utf8(offer_.manifest.file.name + ".part"),
                                   .file = dir / from_utf8(offer_.manifest.file.name),
                                   .last_data = now,
                                   .shown_progress = 0.0,
                                   .automatic = startup_ == Startup::Automatic});
        stage_ = Stage::Downloading;
        ports_.download(request, url, download_->part, offer_.manifest.file.size);
        arm(Timer::Stall, now + delays_.stall);
    }

    void UpdateService::fail(std::string error) {
        LOG_WARNING() << "update: " << error;
        failure_ = {.error = std::move(error), .latest = latest_version()};
        download_.reset();
        disarm(Timer::Stall);
        stage_ = Stage::Failed;
    }

    void UpdateService::arm(Timer timer, Clock::time_point at) {
        const auto serial = ++timers_.serial;
        timers_.armed[static_cast<std::size_t>(timer)] = serial;
        ports_.wake(timer, serial, at);
    }

    void UpdateService::disarm(Timer timer) { timers_.armed[static_cast<std::size_t>(timer)] = 0; }

    void UpdateService::failed(std::string error) {
        fail(std::move(error));
        return publish();
    }

    void UpdateService::publish() {
        auto view = make_view();
        if (view == view_) {
            return;
        }
        view_ = std::move(view);
        listener_.view(view_);
    }

    std::string UpdateService::channel_url(std::string_view channel) const {
        return config_.base_url + "/" + std::string(channel) + "/" + std::string(config_.target.path_target) + "/";
    }

    fs::path UpdateService::staging_dir() const {
        if (staging_in_install_dir()) {
            return config_.layout.root_dir / kUpdateDirName;
        }
        return config_.fallback_staging_dir;
    }

    bool UpdateService::staging_in_install_dir() const {
        return config_.layout.portable() && config_.install_dir_writable;
    }

    UpdateState UpdateService::shown_state() const {
        switch (stage_) {
            case Stage::Off:
                return UpdateState::Disabled;
            case Stage::Idle:
                return UpdateState::Idle;
            case Stage::CheckingManifest:
            case Stage::CheckingSignature:
                return UpdateState::Checking;
            case Stage::UpToDate:
                return UpdateState::UpToDate;
            case Stage::Available:
                return UpdateState::UpdateAvailable;
            case Stage::Downloading:
                return UpdateState::Downloading;
            case Stage::Unpacking:
                return unpacking_state(config_.target.artifact);
            case Stage::ReadyInPlace:
            case Stage::ReadyByHand:
                return UpdateState::ReadyToApply;
            case Stage::Applying:
                return UpdateState::Applying;
            case Stage::Failed:
                return UpdateState::Error;
        }
        LOG_ERROR() << "update: unknown stage " << static_cast<int>(stage_);
        return UpdateState::Error;
    }

    std::string UpdateService::latest_version() const {
        switch (stage_) {
            case Stage::UpToDate:
                return latest_.to_string();
            case Stage::Available:
            case Stage::Downloading:
            case Stage::Unpacking:
            case Stage::ReadyInPlace:
            case Stage::ReadyByHand:
            case Stage::Applying:
                return offer_.manifest.version.to_string();
            case Stage::Failed:
                return failure_.latest;
            case Stage::Off:
            case Stage::Idle:
            case Stage::CheckingManifest:
            case Stage::CheckingSignature:
                return {};
        }
        LOG_ERROR() << "update: unknown stage " << static_cast<int>(stage_);
        return {};
    }

    UpdateView UpdateService::make_view() const {
        UpdateView view;
        view.state = shown_state();
        view.busy = busy(view.state);
        view.current_version = config_.current_display;
        view.latest_version = latest_version();
        if (minimum_version_ && !view.latest_version.empty()) {
            const auto version = Version::parse(view.latest_version);
            if (!version || !compatible(*version))
                view.latest_version.clear();
        }
        if (!view.latest_version.empty() && view.latest_version == offer_.manifest.version.to_string()) {
            view.latest_channel = offer_.manifest.channel;
            if (compatible(offer_.manifest.version))
                view.manual_download_url = offer_download_url();
        }
        view.latest_notes = release_info_.latest_notes();
        view.notes_version = release_info_.notes_version();
        view.notice_visible = notice_.visible_for(view.latest_version);
        view.install_on_restart = view.notice_visible && automatic_updates_ && !update_required() && !check_.wanted &&
                                  failed_version_ != offer_.manifest.version &&
                                  config_.target.artifact != Artifact::Apk &&
                                  (stage_ == Stage::ReadyInPlace ||
                                   (stage_ == Stage::Available && staging_in_install_dir() &&
                                    apply_hint(config_.target.artifact, config_.layout.kind, true, {}).empty()));
        view.track = track_;
        view.releases = releases_;
        std::erase_if(view.releases, [this](const Release& release) { return !compatible(release.version); });
        view.release_notes = release_info_.listed();
        view.automatic_updates = automatic_updates_;
        view.startup_pending = startup_ != Startup::None;
        view.update_required = update_required();
        if (minimum_version_)
            view.minimum_version = minimum_version_->to_string();
        if (stage_ == Stage::Downloading) {
            view.progress = download_ ? download_->shown_progress : 0.0;
        } else if (stage_ == Stage::ReadyInPlace) {
            view.can_apply = true;
            view.apply_hint = staged_.hint;
        } else if (stage_ == Stage::ReadyByHand) {
            view.apply_hint = staged_.hint;
        } else if (stage_ == Stage::Failed) {
            view.error = failure_.error;
        }
        if (stage_ == Stage::ReadyByHand || stage_ == Stage::ReadyInPlace)
            view.manual_install_path = display_path(staged_.archive.empty() ? staged_.path : staged_.archive);
        return view;
    }

    void UpdateService::Check::begin(CheckKind check, Track of, Stage from, std::vector<std::string> channels) {
        kind = check;
        track = of;
        before = from;
        wanted.reset();
        channels_left = std::move(channels);
        candidates.clear();
    }

    std::optional<std::string> UpdateService::Check::next_channel() {
        if (channels_left.empty())
            return std::nullopt;
        auto next = std::move(channels_left.front());
        channels_left.erase(channels_left.begin());
        return next;
    }

    bool UpdateService::Download::advance() {
        const auto progress = check.progress();
        if (progress < shown_progress + kProgressStep && progress < 1.0)
            return false;
        shown_progress = progress;
        return true;
    }

    void UpdateService::Notice::announce(const Version& version) {
        shown = version.to_string() != dismissed ? std::optional(version) : std::nullopt;
    }

    bool UpdateService::Notice::visible_for(const std::string& latest) const {
        return shown && !latest.empty() && latest == shown->to_string();
    }

    bool UpdateService::Timers::fired(Timer timer, std::uint64_t at) {
        const auto index = static_cast<std::size_t>(timer);
        if (index >= armed.size()) {
            LOG_ERROR() << "update: unknown timer " << static_cast<int>(timer);
            return false;
        }
        if (at == 0 || armed[index] != at)
            return false;
        armed[index] = 0;
        return true;
    }

    bool UpdateView::operator==(const UpdateView&) const = default;
    const UpdateView& UpdateService::view() const noexcept { return view_; }
    std::uint64_t UpdateService::next_request() noexcept { return ++request_; }

} // namespace driscord::update
