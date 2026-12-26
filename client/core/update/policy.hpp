#pragma once

#include "update/download.hpp"
#include "update/enums.hpp"
#include "update/install_layout.hpp"
#include "update/install_swap.hpp"
#include "update/minisign.hpp"
#include "update/platform.hpp"
#include "update/release_info.hpp"
#include "update/releases.hpp"
#include "update/version.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace driscord::update {

    [[nodiscard]] bool busy(UpdateState state);

    enum class CheckKind
    {
        Background,
        Manual,
        Refresh,
        Startup,
    };

    struct UpdateView {
        UpdateState state = UpdateState::Disabled;
        bool busy = false;
        std::string current_version;
        std::string latest_version;
        std::string latest_channel;
        std::string latest_notes;
        std::string notes_version;
        std::string error;
        double progress = 0.0;
        bool can_apply = false;
        std::string apply_hint;
        std::string manual_install_path;
        std::string manual_download_url;
        bool automatic_updates = false;
        bool startup_pending = false;
        bool update_required = false;
        std::string minimum_version;
        bool notice_visible = false;
        bool install_on_restart = false;
        Track track = Track::Stable;
        std::vector<Release> releases;
        std::vector<ReleaseNotes> release_notes;

        bool operator==(const UpdateView&) const;
    };

    struct UpdateDelays {
        std::chrono::milliseconds cleanup{3'000};
        std::chrono::milliseconds first_check{15'000};
        std::chrono::milliseconds period{6 * 60 * 60 * 1'000};
        std::chrono::milliseconds stall{60'000};
        std::chrono::milliseconds apply_retry{500};
        std::chrono::milliseconds startup_check{8'000};
    };

    class UpdateService {
    public:
        using Clock = std::chrono::steady_clock;
        using ms = std::chrono::milliseconds;
        using Fetched = std::expected<std::string, std::string>;
        using Outcome = std::expected<void, std::string>;

        struct Config {
            std::string base_url;
            std::string project = "driscord";
            std::string compatibility_base_url;
            std::string compatibility_project;
            std::string channel;
            std::string beta_channel = "beta";
            ArtifactTarget target = kArtifactTarget;
            std::string current_version;
            std::string current_display;
            std::vector<minisign::PublicKey> trusted_keys;
            bool automatic_checks = false;
            InstallLayout layout;
            bool install_dir_writable = false;
            std::filesystem::path fallback_staging_dir;
        };

        struct Stored {
            std::string track;
            std::string dismissed;
            std::optional<bool> automatic_updates = std::nullopt;
            std::string failed_version{};
        };

        using Delays = UpdateDelays;

        enum class Timer
        {
            Cleanup,
            Check,
            Stall,
            Apply,
            Startup,
        };
        static constexpr std::size_t kTimers = 5;
        static constexpr int kApplyAttempts = 8;

        struct Ports {
            std::function<void(std::uint64_t, const std::string&, std::size_t)> fetch;
            std::function<void(std::uint64_t, const std::string&, const std::filesystem::path&, std::int64_t)> download;
            std::function<void(std::uint64_t)> cancel;
            std::function<void(const std::filesystem::path&)> discard;
            std::function<void(std::uint64_t, const std::filesystem::path&, const std::filesystem::path&)> stage_image;
            std::function<void(std::uint64_t,
                               const std::filesystem::path&,
                               const std::filesystem::path&,
                               const std::filesystem::path&)>
                extract;
            std::function<void(std::uint64_t, const std::filesystem::path&, const std::filesystem::path&)> stage_apk;
            std::function<void(const std::filesystem::path&)> install_apk;
            std::function<void(std::uint64_t, const std::filesystem::path&, const std::filesystem::path&)>
                stage_installer;
            std::function<void(const std::filesystem::path&, const std::filesystem::path&)> run_installer;
            std::function<void(const InstallLayout&, const std::filesystem::path&)> apply;
            std::function<void(const std::filesystem::path&)> clean_up;
            std::function<void(const std::filesystem::path&, const std::filesystem::path&)> restart;
            std::function<void(const std::string&)> dismissed;
            std::function<void(Track)> track;
            std::function<void(Timer, std::uint64_t, Clock::time_point)> wake;
            std::function<void(bool)> automatic_updates;
        };
        struct Listener {
            std::function<void(const UpdateView&)> view;
            std::function<void(double)> progress{};
        };

        UpdateService(Config config, const Stored& stored, Ports ports, Listener listener, Delays delays = {});

        void start(Clock::time_point now);
        void begin_startup(Clock::time_point now);
        void continue_startup();
        void defer_until_restart();
        void set_automatic_updates(bool enabled);
        void set_minimum_version(std::string_view version, Clock::time_point now);
        void check(CheckKind kind);
        void download(Clock::time_point now);
        void download_required(Clock::time_point now);
        void apply();
        [[nodiscard]] bool confirm_apply();
        void install_version(std::string_view version, std::string_view channel);
        void show_release_notes(std::string_view version, std::string_view channel);
        void load_releases();
        void dismiss();
        void choose_track(std::string_view track);

        void fetched(std::uint64_t request, const Fetched& result, Clock::time_point now);
        void download_data(std::uint64_t request, std::span<const std::uint8_t> chunk, Clock::time_point now);
        void download_finished(std::uint64_t request, const Outcome& outcome);
        void unpack_finished(std::uint64_t request, const Outcome& outcome);
        void apply_finished(const SwapResult& result, Clock::time_point now);
        void restart_failed();
        void installer_failed(std::string error);
        void apk_install_finished(const Outcome& outcome);
        void timer(Timer timer, std::uint64_t serial, Clock::time_point now);

        [[nodiscard]] const UpdateView& view() const noexcept;

    private:
        enum class Stage
        {
            Off,
            Idle,
            CheckingManifest,
            CheckingSignature,
            UpToDate,
            Available,
            Downloading,
            Unpacking,
            ReadyInPlace,
            ReadyByHand,
            Applying,
            Failed,
        };
        enum class Startup
        {
            None,
            Automatic,
            Required,
        };

        struct Check {
            CheckKind kind = CheckKind::Manual;
            Track track = Track::Stable;
            Stage before = Stage::Idle;
            std::optional<Version> wanted;
            std::vector<std::string> channels_left;
            std::vector<Candidate> candidates;
            std::string channel;
            std::string url;
            std::string manifest;

            void begin(CheckKind check, Track of, Stage from, std::vector<std::string> channels);
            [[nodiscard]] std::optional<std::string> next_channel();
        };

        struct Download {
            DownloadCheck check;
            std::filesystem::path part;
            std::filesystem::path file;
            Clock::time_point last_data{};
            double shown_progress = 0.0;
            bool automatic = false;

            [[nodiscard]] bool advance();
        };

        struct Staged {
            std::filesystem::path path;
            std::filesystem::path archive{};
            std::string hint;
            int attempts = 0;
        };

        struct Failure {
            std::string error;
            std::string latest;
        };

        struct Notice {
            std::optional<Version> shown;
            std::string dismissed;

            void announce(const Version& version);
            [[nodiscard]] bool visible_for(const std::string& latest) const;
        };

        struct Timers {
            std::array<std::uint64_t, kTimers> armed{};
            std::uint64_t serial = 0;

            [[nodiscard]] bool fired(Timer timer, std::uint64_t at);
        };

        void fetch_manifest(const std::string& channel, std::string url);
        void manifest_fetched(const Fetched& result, Clock::time_point now);
        void signature_fetched(const std::string& manifest, const std::string& signature, Clock::time_point now);
        void manifest_missing(const std::string& reason, Clock::time_point now);
        void manifest_verified(Manifest manifest, Clock::time_point now);
        void next_channel(Clock::time_point now);
        void offer(Candidate candidate, CheckKind kind, Clock::time_point now);
        void check_failed(std::string error);
        void start_startup_check(Startup intent, Clock::time_point now);
        void end_startup();
        void cancel_deferred_update();
        void stop_download(Stage next);
        [[nodiscard]] bool incompatible_track() const;
        void discard_offer();
        [[nodiscard]] bool update_required() const;
        [[nodiscard]] bool compatible(const Version& version) const;

        void index_fetched(std::uint64_t request, const Fetched& result);
        void load_release_indexes();
        void load_release_notes();
        void load_latest_notes();
        void next_latest_notes();
        void start_notes_check(std::string channel, std::optional<Version> version = {});
        void notes_fetched(std::uint64_t request, const Fetched& result);

        [[nodiscard]] std::string offer_download_url() const;
        void start_download(Clock::time_point now);
        void fail(std::string error);
        void failed(std::string error);

        void arm(Timer timer, Clock::time_point at);
        void disarm(Timer timer);
        void cleanup_fired(std::uint64_t serial);
        void check_fired(std::uint64_t serial, Clock::time_point now);
        void stall_fired(std::uint64_t serial, Clock::time_point now);

        void publish();
        [[nodiscard]] UpdateView make_view() const;
        [[nodiscard]] UpdateState shown_state() const;
        [[nodiscard]] std::string latest_version() const;
        [[nodiscard]] std::string channel_url(std::string_view channel) const;
        [[nodiscard]] std::filesystem::path staging_dir() const;
        [[nodiscard]] bool staging_in_install_dir() const;
        [[nodiscard]] std::uint64_t next_request() noexcept;

        const Ports ports_;
        const Listener listener_;
        const Config config_;
        const Delays delays_;
        const Version current_;
        const std::optional<Version> failed_version_;

        Stage stage_ = Stage::Off;
        Startup startup_ = Startup::None;
        bool deferred_until_restart_ = false;
        bool automatic_updates_ = false;
        std::optional<Version> minimum_version_;
        Track track_ = Track::Stable;
        Check check_;
        Version latest_;
        Candidate offer_;
        std::optional<Download> download_;
        Staged staged_;
        Failure failure_;
        Notice notice_;
        ReleaseInfoTracker release_info_;
        ReleaseListing listing_;
        std::vector<Release> releases_;
        UpdateView view_;
        std::uint64_t pending_request_ = 0;
        std::uint64_t request_ = 0;
        Timers timers_;
    };

} // namespace driscord::update
