#include "update/hash.hpp"
#include "update/install_swap.hpp"
#include "update/minisign.hpp"
#include "update/policy.hpp"
#include "update/staging.hpp"

#include "minisign_signer.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

    using namespace std::chrono_literals;
    namespace update = driscord::update;
    using test_support::MinisignKeyPair;
    using update::Artifact;
    using update::CheckKind;
    using update::InstallLayout;
    using update::Track;
    using update::UpdateState;

    constexpr std::string_view kBase = "https://updates.test/driscord";
    constexpr std::string_view kStableDir = "https://updates.test/driscord/stable/linux-amd64/";
    constexpr std::string_view kBetaDir = "https://updates.test/driscord/beta/linux-amd64/";
    const std::filesystem::path kRoot = "/opt/driscord";
    const std::filesystem::path kFallback = "/home/user/.local/share/driscord/updates";

    struct Build {
        std::string version;
        std::string name;
        std::string archive;
        std::string manifest;
        std::string signature;
    };

    using test_support::sha256_of;

    Build signed_build(const MinisignKeyPair& key,
                       const std::string& version,
                       const std::string& channel = "stable",
                       bool served_from_version_dir = false,
                       std::string archive = {}) {
        Build build;
        build.version = version;
        build.name = "driscord-client-" + version + "-linux-x86_64.tar.gz";
        build.archive = archive.empty() ? "archive of " + version : std::move(archive);
        build.manifest =
            test_support::update_manifest(version, build.name, build.archive, channel, served_from_version_dir);
        build.signature = key.sign_content(build.manifest);
        return build;
    }

    enum class Action
    {
        Fetch,
        Download,
        Cancel,
        Discard,
        StageImage,
        StageApk,
        InstallApk,
        StageInstaller,
        RunInstaller,
        Extract,
        Apply,
        Restart,
        CleanUp,
        StoreDismissed,
        StoreTrack,
        StoreAutomaticUpdates,
        Wake,
        Publish
    };
    struct Invocation {
        Action action;
        std::uint64_t request = 0;
        std::string url{};
        std::size_t max_bytes = 0;
        std::filesystem::path part{};
        std::int64_t size = 0;
        std::filesystem::path path{};
        std::filesystem::path image{};
        std::filesystem::path archive{};
        std::filesystem::path payload{};
        InstallLayout layout{};
        std::filesystem::path staged{};
        std::filesystem::path program{};
        std::filesystem::path working_dir{};
        std::filesystem::path root_dir{};
        std::string version{};
        Track track = Track::Stable;
        bool enabled = false;
        update::UpdateService::Timer timer = update::UpdateService::Timer::Cleanup;
        std::uint64_t serial = 0;
        update::UpdateService::Clock::time_point at{};
        update::UpdateView view{};
    };
    using Calls = std::vector<Invocation>;
    class FakeUpdate {
    public:
        using Service = update::UpdateService;
        using Config = Service::Config;
        using Stored = Service::Stored;
        using Clock = Service::Clock;
        using Fetched = Service::Fetched;
        using Outcome = Service::Outcome;
        using Timer = Service::Timer;
        using Delays = Service::Delays;
        static constexpr Action Fetch = Action::Fetch;
        static constexpr Action Download = Action::Download;
        static constexpr Action Cancel = Action::Cancel;
        static constexpr Action Discard = Action::Discard;
        static constexpr Action StageImage = Action::StageImage;
        static constexpr Action Extract = Action::Extract;
        static constexpr Action Apply = Action::Apply;
        static constexpr Action Restart = Action::Restart;
        static constexpr Action CleanUp = Action::CleanUp;
        static constexpr Action StoreDismissed = Action::StoreDismissed;
        static constexpr Action StoreTrack = Action::StoreTrack;
        static constexpr Action StoreAutomaticUpdates = Action::StoreAutomaticUpdates;
        static constexpr Action Wake = Action::Wake;
        static constexpr Action Publish = Action::Publish;
        FakeUpdate(Config config, const Stored& stored, Delays delays = {})
            : service(
                  std::move(config),
                  stored,
                  ports(),
                  {.view =
                       [this](const update::UpdateView& view) { calls.push_back({.action = Publish, .view = view}); },
                   .progress = [this](double value) { progress.push_back(value); }},
                  delays) {}

    private:
        Service::Ports ports() {
            return {
                .fetch =
                    [this](std::uint64_t request, const std::string& url, std::size_t max_bytes) {
                        calls.push_back({.action = Fetch, .request = request, .url = url, .max_bytes = max_bytes});
                    },
                .download =
                    [this](std::uint64_t request,
                           const std::string& url,
                           const std::filesystem::path& part,
                           std::int64_t size) {
                        calls.push_back(
                            {.action = Download, .request = request, .url = url, .part = part, .size = size});
                    },
                .cancel = [this](std::uint64_t request) { calls.push_back({.action = Cancel, .request = request}); },
                .discard =
                    [this](const std::filesystem::path& path) { calls.push_back({.action = Discard, .path = path}); },
                .stage_image =
                    [this](std::uint64_t request,
                           const std::filesystem::path& part,
                           const std::filesystem::path& image) {
                        calls.push_back({.action = StageImage, .request = request, .part = part, .image = image});
                    },
                .extract =
                    [this](std::uint64_t request,
                           const std::filesystem::path& part,
                           const std::filesystem::path& archive,
                           const std::filesystem::path& payload) {
                        calls.push_back({.action = Extract,
                                         .request = request,
                                         .part = part,
                                         .archive = archive,
                                         .payload = payload});
                    },
                .stage_apk =
                    [this](std::uint64_t request, const std::filesystem::path& part, const std::filesystem::path& apk) {
                        calls.push_back({.action = Action::StageApk, .request = request, .part = part, .path = apk});
                    },
                .install_apk =
                    [this](const std::filesystem::path& apk) {
                        calls.push_back({.action = Action::InstallApk, .path = apk});
                    },
                .stage_installer =
                    [this](std::uint64_t request,
                           const std::filesystem::path& part,
                           const std::filesystem::path& installer) {
                        calls.push_back(
                            {.action = Action::StageInstaller, .request = request, .part = part, .path = installer});
                    },
                .run_installer =
                    [this](const std::filesystem::path& installer, const std::filesystem::path& install_dir) {
                        calls.push_back({.action = Action::RunInstaller, .path = installer, .root_dir = install_dir});
                    },
                .apply =
                    [this](const InstallLayout& layout, const std::filesystem::path& staged) {
                        calls.push_back({.action = Apply, .layout = layout, .staged = staged});
                    },
                .clean_up =
                    [this](const std::filesystem::path& root_dir) {
                        calls.push_back({.action = CleanUp, .root_dir = root_dir});
                    },
                .restart =
                    [this](const std::filesystem::path& program, const std::filesystem::path& working_dir) {
                        calls.push_back({.action = Restart, .program = program, .working_dir = working_dir});
                    },
                .dismissed =
                    [this](const std::string& version) {
                        calls.push_back({.action = StoreDismissed, .version = version});
                    },
                .track = [this](Track track) { calls.push_back({.action = StoreTrack, .track = track}); },
                .wake =
                    [this](Timer timer, std::uint64_t serial, Clock::time_point at) {
                        calls.push_back({.action = Wake, .timer = timer, .serial = serial, .at = at});
                    },
                .automatic_updates =
                    [this](bool enabled) { calls.push_back({.action = StoreAutomaticUpdates, .enabled = enabled}); },
            };
        }

    public:
        Calls take() { return std::exchange(calls, {}); }
        Calls calls;
        std::vector<double> progress;
        Service service;
    };
    using P = FakeUpdate;
    template<Action action>
    Calls all(const Calls& calls) {
        Calls found;
        for (const auto& call : calls) {
            if (call.action == action)
                found.push_back(call);
        }
        return found;
    }
    template<Action action>
    Invocation one(const Calls& calls) {
        const auto found = all<action>(calls);
        EXPECT_EQ(found.size(), 1u);
        return found.empty() ? Invocation{} : found.front();
    }
    Invocation fetch_at(const Calls& calls, const std::string& url) {
        Calls found;
        for (const auto& call : calls) {
            if (call.action == P::Fetch && call.url == url) {
                found.push_back(call);
            }
        }
        return one<P::Fetch>(found);
    }
    P::Fetched failure(std::string reason) { return P::Fetched(std::unexpect, std::move(reason)); }

    P::Outcome failed(std::string reason) { return P::Outcome(std::unexpect, std::move(reason)); }

    class UpdateServiceTest : public ::testing::Test {
    protected:
        P::Config base_config() const {
            P::Config config;
            config.base_url = std::string(kBase);
            config.channel = "stable";
            config.beta_channel = "beta";
            config.target = {"linux-amd64", "linux/amd64", ".tar.gz", Artifact::Archive};
            config.current_version = "1.0.0";
            config.current_display = "1.0.0-dev";
            const auto trusted = update::minisign::parse_public_key(key.public_key_line());
            EXPECT_TRUE(trusted.has_value());
            config.trusted_keys = {trusted.value_or(update::minisign::PublicKey{})};
            config.automatic_checks = true;
            config.layout = {
                .kind = InstallLayout::Kind::WindowsFlat,
                .root_dir = kRoot,
                .relaunch_path = kRoot / "driscord_client",
                .appimage_path = {},
            };
            config.install_dir_writable = true;
            config.fallback_staging_dir = kFallback;
            return config;
        }

        Calls serve(P& policy, const Calls& asked, const Build& build) const {
            const auto manifest = one<P::Fetch>(asked);
            policy.service.fetched(manifest.request, build.manifest, now);
            const auto after_manifest = policy.take();
            const auto signature = one<P::Fetch>(after_manifest);
            EXPECT_EQ(signature.url, manifest.url + ".minisig");
            EXPECT_EQ(signature.max_bytes, 4u * 1024u);
            policy.service.fetched(signature.request, build.signature, now);
            return policy.take();
        }

        Build with_notes(Build build, const std::string& notes) const {
            build.manifest.insert(1, "\"notes\":\"" + notes + "\",");
            build.signature = key.sign_content(build.manifest);
            return build;
        }

        Calls load_release_list(P& policy, std::string_view stable, std::string_view beta = {}) const {
            policy.service.load_releases();
            const auto asked = policy.take();
            policy.service.fetched(fetch_at(asked, std::string(kStableDir)).request, std::string(stable), now);
            if (policy.service.view().track == Track::Beta) {
                EXPECT_TRUE(policy.take().empty());
                policy.service.fetched(fetch_at(asked, std::string(kBetaDir)).request, std::string(beta), now);
            }
            return policy.take();
        }

        Calls refuse(P& policy, const Calls& asked, std::string reason) const {
            policy.service.fetched(one<P::Fetch>(asked).request, failure(std::move(reason)), now);
            return policy.take();
        }

        void offer(P& policy, const Build& build) const {
            policy.service.check(CheckKind::Manual);
            serve(policy, policy.take(), build);
            ASSERT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        }

        Calls download_whole(P& policy, const Build& build, Invocation* download = nullptr) const {
            policy.service.download(now);
            const auto started = policy.take();
            const auto asked = one<P::Download>(started);
            if (download != nullptr) {
                *download = asked;
            }
            return finish_download(policy, build, asked);
        }

        Calls finish_download(P& policy, const Build& build, const Invocation& asked) const {
            policy.service.download_data(asked.request, test_support::bytes_of(build.archive), now);
            std::ignore = policy.take();
            policy.service.download_finished(asked.request, {});
            return policy.take();
        }

        MinisignKeyPair key = MinisignKeyPair::generate();
        P::Clock::time_point now = P::Clock::time_point{} + 1h;
    };

    TEST_F(UpdateServiceTest, StartupCoalescesChecksAndInstallsTheVerifiedNewerBuild) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "1.1.0");
        policy.service.begin_startup(now);
        const auto requests = policy.take();
        const auto deadline = one<P::Wake>(requests);
        EXPECT_EQ(deadline.timer, P::Timer::Startup);
        EXPECT_TRUE(policy.service.view().startup_pending);
        policy.service.begin_startup(now);
        EXPECT_TRUE(policy.take().empty());

        const auto requested = serve(policy, requests, build);
        const auto download = one<P::Download>(requested);
        EXPECT_EQ(policy.service.view().state, UpdateState::Downloading);
        EXPECT_EQ(policy.service.view().latest_channel, "stable");
        EXPECT_EQ(policy.service.view().manual_download_url, download.url);
        policy.service.timer(deadline.timer, deadline.serial, deadline.at);
        EXPECT_TRUE(policy.take().empty());

        const auto extracted = one<P::Extract>(finish_download(policy, build, download));
        policy.service.unpack_finished(extracted.request, {});
        EXPECT_EQ(one<P::Apply>(policy.take()).staged, extracted.payload);
        EXPECT_TRUE(policy.service.view().startup_pending);
        EXPECT_EQ(policy.service.view().state, UpdateState::Applying);
        policy.service.continue_startup();
        EXPECT_TRUE(policy.service.view().startup_pending);
    }

    TEST_F(UpdateServiceTest, StartupCanContinueAndNeverAppliesAnOptionalDeferredUpdate) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "1.1.0");
        policy.service.begin_startup(now);
        const auto requested = serve(policy, policy.take(), build);
        const auto download = one<P::Download>(requested);
        policy.service.continue_startup();
        EXPECT_FALSE(policy.service.view().startup_pending);
        const auto extracted = one<P::Extract>(finish_download(policy, build, download));
        policy.service.unpack_finished(extracted.request, {});
        EXPECT_TRUE(all<P::Apply>(policy.take()).empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
    }

    TEST_F(UpdateServiceTest, ACallAtTheMinimumVersionKeepsTheNoticeAndAllowsManualUpdates) {
        P policy(base_config(), {});
        policy.service.set_minimum_version("1.0.0", now);
        policy.service.defer_until_restart();
        std::ignore = policy.take();
        policy.service.begin_startup(now);
        EXPECT_TRUE(policy.take().empty());
        EXPECT_TRUE(policy.service.view().automatic_updates);

        const auto build = signed_build(key, "1.1.0");
        policy.service.check(CheckKind::Background);
        EXPECT_TRUE(all<P::Download>(serve(policy, policy.take(), build)).empty());
        EXPECT_TRUE(policy.service.view().notice_visible);
        EXPECT_TRUE(policy.service.view().install_on_restart);
        const auto extract = one<P::Extract>(download_whole(policy, build));
        policy.service.unpack_finished(extract.request, {});
        EXPECT_TRUE(all<P::Apply>(policy.take()).empty());
        policy.service.apply();
        EXPECT_EQ(one<P::Apply>(policy.take()).staged, extract.payload);
    }

    TEST_F(UpdateServiceTest, ACallStopsAnAutomaticDownloadEvenAfterContinuingStartup) {
        P policy(base_config(), {});
        policy.service.begin_startup(now);
        const auto download = one<P::Download>(serve(policy, policy.take(), signed_build(key, "1.1.0")));
        policy.service.continue_startup();
        policy.service.defer_until_restart();
        EXPECT_EQ(one<P::Cancel>(policy.take()).request, download.request);
        policy.service.download_finished(download.request, {});
        EXPECT_TRUE(policy.take().empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_TRUE(policy.service.view().notice_visible);
        EXPECT_TRUE(policy.service.view().install_on_restart);
        policy.service.begin_startup(now);
        EXPECT_TRUE(policy.take().empty());
        P next_launch(base_config(), {});
        next_launch.service.begin_startup(now);
        const auto started = serve(next_launch, next_launch.take(), signed_build(key, "1.1.0"));
        EXPECT_EQ(all<P::Download>(started).size(), 1u);
    }

    TEST_F(UpdateServiceTest, AStartupCheckThatFinishesDuringACallOnlyAnnouncesTheRelease) {
        P policy(base_config(), {});
        policy.service.begin_startup(now);
        const auto requests = policy.take();
        policy.service.defer_until_restart();
        const auto offered = serve(policy, requests, signed_build(key, "1.1.0"));
        EXPECT_TRUE(all<P::Download>(offered).empty());
        EXPECT_TRUE(policy.service.view().notice_visible);
        EXPECT_TRUE(policy.service.view().install_on_restart);
        policy.service.set_automatic_updates(false);
        EXPECT_TRUE(policy.service.view().notice_visible);
        EXPECT_FALSE(policy.service.view().install_on_restart);
        policy.service.dismiss();
        EXPECT_FALSE(policy.service.view().notice_visible);
    }

    TEST_F(UpdateServiceTest, ALateAutomaticUnpackCannotRestartAfterACallBegins) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "1.1.0");
        policy.service.begin_startup(now);
        const auto download = one<P::Download>(serve(policy, policy.take(), build));
        const auto extract = one<P::Extract>(finish_download(policy, build, download));
        policy.service.defer_until_restart();
        EXPECT_FALSE(policy.service.view().startup_pending);
        policy.service.unpack_finished(extract.request, {});
        EXPECT_TRUE(all<P::Apply>(policy.take()).empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        EXPECT_TRUE(policy.service.view().notice_visible);
        EXPECT_TRUE(policy.service.view().install_on_restart);
    }

    TEST_F(UpdateServiceTest, AnActiveCallDoesNotBypassTheMinimumVersion) {
        P policy(base_config(), {});
        policy.service.defer_until_restart();
        policy.service.set_minimum_version("1.1.0", now);
        policy.service.begin_startup(now);
        const auto build = signed_build(key, "1.1.0");
        const auto download = one<P::Download>(serve(policy, policy.take(), build));
        const auto extract = one<P::Extract>(finish_download(policy, build, download));
        policy.service.unpack_finished(extract.request, {});
        EXPECT_EQ(one<P::Apply>(policy.take()).staged, extract.payload);
        EXPECT_TRUE(policy.service.confirm_apply());
    }

    TEST_F(UpdateServiceTest, ACallCannotInterruptAnAutomaticSwapAfterTheFirstAttempt) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "1.1.0");
        policy.service.begin_startup(now);
        const auto download = one<P::Download>(serve(policy, policy.take(), build));
        const auto extract = one<P::Extract>(finish_download(policy, build, download));
        policy.service.unpack_finished(extract.request, {});
        EXPECT_EQ(one<P::Apply>(policy.take()).staged, extract.payload);
        ASSERT_TRUE(policy.service.confirm_apply());
        policy.service.apply_finished(std::unexpected(update::SwapError{"busy", update::Rollback::Restored}), now);
        const auto retry = one<P::Wake>(policy.take());
        ASSERT_EQ(retry.timer, P::Timer::Apply);
        policy.service.defer_until_restart();
        policy.service.timer(retry.timer, retry.serial, retry.at);
        EXPECT_EQ(one<P::Apply>(policy.take()).staged, extract.payload);
        EXPECT_TRUE(policy.service.confirm_apply());
        EXPECT_EQ(policy.service.view().state, UpdateState::Applying);
    }

    TEST_F(UpdateServiceTest, LoweringTheMinimumDuringACallStopsTheNowOptionalUpdate) {
        P policy(base_config(), {});
        policy.service.set_minimum_version("1.1.0", now);
        policy.service.begin_startup(now);
        const auto download = one<P::Download>(serve(policy, policy.take(), signed_build(key, "1.1.0")));
        policy.service.defer_until_restart();
        EXPECT_TRUE(all<P::Cancel>(policy.take()).empty());
        policy.service.set_minimum_version("1.0.0", now);
        EXPECT_EQ(one<P::Cancel>(policy.take()).request, download.request);
        EXPECT_FALSE(policy.service.view().startup_pending);
    }

    TEST_F(UpdateServiceTest, TurningOffAutomaticUpdatesCancelsItsStartupDownloadAndPersistsPreference) {
        P policy(base_config(), {});
        policy.service.begin_startup(now);
        const auto download = one<P::Download>(serve(policy, policy.take(), signed_build(key, "1.1.0")));
        policy.service.set_automatic_updates(false);
        const auto canceled = policy.take();
        EXPECT_EQ(one<P::Cancel>(canceled).request, download.request);
        EXPECT_FALSE(one<P::StoreAutomaticUpdates>(canceled).enabled);
        EXPECT_FALSE(policy.service.view().automatic_updates);
        EXPECT_FALSE(policy.service.view().startup_pending);
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        policy.service.download_finished(download.request, {});
        EXPECT_TRUE(policy.take().empty());
    }

    TEST_F(UpdateServiceTest, ManualConsentDownloadsAndAppliesARequiredUpdateWithAutomaticUpdatesOff) {
        P policy(base_config(), {.track = {}, .dismissed = {}, .automatic_updates = false});
        policy.service.set_minimum_version("1.2.0", now);
        EXPECT_TRUE(policy.service.view().update_required);
        EXPECT_EQ(policy.service.view().minimum_version, "1.2.0");
        policy.service.install_version("1.1.0", "stable");
        EXPECT_TRUE(all<P::Fetch>(policy.take()).empty());

        policy.service.begin_startup(now);
        EXPECT_TRUE(all<P::Download>(serve(policy, policy.take(), signed_build(key, "1.1.0"))).empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_FALSE(policy.service.view().startup_pending);
        EXPECT_TRUE(policy.service.view().update_required);

        policy.service.download_required(now);
        policy.service.continue_startup();
        EXPECT_TRUE(policy.service.view().startup_pending);
        const auto build = signed_build(key, "1.2.0");
        const auto requested = one<P::Download>(serve(policy, policy.take(), build));
        const auto extracted = one<P::Extract>(finish_download(policy, build, requested));
        policy.service.unpack_finished(extracted.request, {});
        EXPECT_EQ(one<P::Apply>(policy.take()).staged, extracted.payload);
        EXPECT_FALSE(policy.service.view().automatic_updates);
    }

    TEST_F(UpdateServiceTest, RequiredUpdateNeverOffersAChannelBuildBelowTheMinimum) {
        for (const auto kind : {CheckKind::Manual, CheckKind::Background, CheckKind::Refresh}) {
            SCOPED_TRACE(static_cast<int>(kind));
            P policy(base_config(), {});
            policy.service.set_minimum_version("1.2.0", now);

            for (const auto version : {"0.9.0", "1.1.0"}) {
                SCOPED_TRACE(version);
                policy.service.check(kind);
                serve(policy, policy.take(), signed_build(key, version));
                const auto& view = policy.service.view();
                EXPECT_TRUE(view.update_required);
                EXPECT_EQ(view.state, UpdateState::Error);
                EXPECT_TRUE(view.latest_version.empty());
                EXPECT_TRUE(view.latest_channel.empty());
                EXPECT_TRUE(view.manual_download_url.empty());
            }
        }
    }

    TEST_F(UpdateServiceTest, RaisingTheMinimumInvalidatesAStandingOfferDuringItsRecheck) {
        P policy(base_config(), {});
        offer(policy, signed_build(key, "1.1.0"));
        policy.service.check(CheckKind::Background);
        const auto request = policy.take();
        policy.service.set_minimum_version("1.2.0", now);

        serve(policy, request, signed_build(key, "0.9.0"));
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_TRUE(policy.service.view().latest_version.empty());
    }

    TEST_F(UpdateServiceTest, AnOlderMirrorLeavesASupportedClientUpToDateUntilTheMinimumRises) {
        P policy(base_config(), {});
        policy.service.set_minimum_version("1.0.0", now);
        policy.service.begin_startup(now);
        serve(policy, policy.take(), signed_build(key, "0.9.0"));

        EXPECT_EQ(policy.service.view().state, UpdateState::UpToDate);
        EXPECT_FALSE(policy.service.view().update_required);
        EXPECT_TRUE(policy.service.view().latest_version.empty());

        policy.service.set_minimum_version("1.2.0", now);
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_TRUE(policy.service.view().update_required);
        EXPECT_TRUE(policy.service.view().latest_version.empty());
    }

    TEST_F(UpdateServiceTest, AStartupTimeoutReleasesACompatibleClientAndIgnoresTheLateResponse) {
        P policy(base_config(), {});
        policy.service.begin_startup(now);
        const auto requested = policy.take();
        const auto deadline = one<P::Wake>(requested);
        policy.service.timer(deadline.timer, deadline.serial, deadline.at);
        EXPECT_FALSE(policy.service.view().startup_pending);
        EXPECT_FALSE(policy.service.view().update_required);
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        std::ignore = policy.take();

        policy.service.fetched(one<P::Fetch>(requested).request, signed_build(key, "2.0.0").manifest, now + 1min);
        EXPECT_TRUE(policy.take().empty());
    }

    TEST_F(UpdateServiceTest, SwitchingTracksDuringStartupDiscardsTheEarlierOffer) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.begin_startup(now);
        const auto beta = serve(policy, policy.take(), signed_build(key, "1.1.0"));
        const auto stale = one<P::Fetch>(beta);
        EXPECT_EQ(stale.url, std::string(kBetaDir) + "latest.json");

        policy.service.choose_track("stable");
        const auto stable = policy.take();
        EXPECT_EQ(one<P::Fetch>(stable).url, std::string(kStableDir) + "latest.json");
        policy.service.fetched(stale.request, signed_build(key, "2.0.0-rc.1", "beta").manifest, now);
        EXPECT_TRUE(policy.take().empty());

        const auto result = serve(policy, stable, signed_build(key, "1.1.0"));
        EXPECT_EQ(one<P::Download>(result).url,
                  std::string(kStableDir) + "1.1.0/driscord-client-1.1.0-linux-x86_64.tar.gz");
        EXPECT_EQ(policy.service.view().latest_channel, "stable");
    }

    TEST_F(UpdateServiceTest, StableStartupIgnoresAPrereleaseFromItsSignedLatestManifest) {
        P policy(base_config(), {});
        policy.service.begin_startup(now);
        const auto result = serve(policy, policy.take(), signed_build(key, "1.1.0-rc.3", "stable"));

        EXPECT_TRUE(all<P::Download>(result).empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_FALSE(policy.service.view().startup_pending);
        EXPECT_FALSE(policy.service.view().notice_visible);
    }

    TEST_F(UpdateServiceTest, ExplicitStableTrackOnAnInstalledRcOnlyDownloadsTheFinalRelease) {
        auto config = base_config();
        config.current_version = "1.1.0-rc.3";
        P policy(config, {.track = "stable", .dismissed = {}});
        policy.service.begin_startup(now);
        const auto requested = policy.take();
        EXPECT_EQ(one<P::Fetch>(requested).url, std::string(kStableDir) + "latest.json");
        const auto result = serve(policy, requested, signed_build(key, "1.1.0"));
        EXPECT_TRUE(all<P::Fetch>(result).empty());
        EXPECT_EQ(one<P::Download>(result).url,
                  std::string(kStableDir) + "1.1.0/driscord-client-1.1.0-linux-x86_64.tar.gz");
    }

    TEST_F(UpdateServiceTest, SwitchingToStableDropsAPreparedBetaOffer) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.check(CheckKind::Manual);
        const auto beta = serve(policy, policy.take(), signed_build(key, "1.0.0"));
        const auto build = signed_build(key, "1.1.0-rc.3", "beta");
        serve(policy, beta, build);
        const auto extract = one<P::Extract>(download_whole(policy, build));
        policy.service.unpack_finished(extract.request, {});
        std::ignore = policy.take();
        ASSERT_TRUE(policy.service.view().can_apply);

        policy.service.choose_track("stable");
        const auto changed = policy.take();
        EXPECT_FALSE(policy.service.view().can_apply);
        EXPECT_EQ(one<P::Discard>(changed).path, extract.archive);
        EXPECT_EQ(one<P::Fetch>(changed).url, std::string(kStableDir) + "latest.json");
        serve(policy, changed, signed_build(key, "1.0.0"));
        EXPECT_EQ(policy.service.view().state, UpdateState::UpToDate);
    }

    TEST_F(UpdateServiceTest, SwitchingToStableCancelsAnInFlightAutomaticPrereleaseDownload) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.begin_startup(now);
        const auto beta = serve(policy, policy.take(), signed_build(key, "1.0.0"));
        const auto download = one<P::Download>(serve(policy, beta, signed_build(key, "1.1.0-rc.3", "beta")));

        policy.service.choose_track("stable");
        const auto changed = policy.take();
        EXPECT_EQ(one<P::Cancel>(changed).request, download.request);
        const auto stable_fetch = one<P::Fetch>(changed);
        EXPECT_EQ(stable_fetch.url, std::string(kStableDir) + "latest.json");

        policy.service.download_finished(download.request, {});
        EXPECT_TRUE(policy.take().empty());
        EXPECT_NE(policy.service.view().state, UpdateState::ReadyToApply);
    }

    TEST_F(UpdateServiceTest, SwitchingToStableRejectsALatePrereleaseUnpackCompletion) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.begin_startup(now);
        const auto build = signed_build(key, "1.1.0-rc.3", "beta");
        const auto beta = serve(policy, policy.take(), signed_build(key, "1.0.0"));
        const auto download = one<P::Download>(serve(policy, beta, build));
        const auto extract = one<P::Extract>(finish_download(policy, build, download));

        policy.service.choose_track("stable");
        const auto changed = policy.take();
        EXPECT_FALSE(policy.service.view().startup_pending);
        EXPECT_TRUE(all<P::Apply>(changed).empty());

        policy.service.unpack_finished(extract.request, {});
        const auto completed = policy.take();
        EXPECT_TRUE(all<P::Apply>(completed).empty());
        EXPECT_EQ(one<P::Fetch>(completed).url, std::string(kStableDir) + "latest.json");
        EXPECT_NE(policy.service.view().state, UpdateState::ReadyToApply);
    }

    TEST_F(UpdateServiceTest, SwitchingTracksAfterContinuingStartupDoesNotExposeTheOldOffer) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.begin_startup(now);
        const auto beta = serve(policy, policy.take(), signed_build(key, "1.1.0"));
        const auto stale = one<P::Fetch>(beta);
        policy.service.continue_startup();
        policy.service.choose_track("stable");
        const auto stable = policy.take();

        policy.service.fetched(stale.request, signed_build(key, "2.0.0-rc.1", "beta").manifest, now);
        EXPECT_TRUE(policy.take().empty());
        EXPECT_TRUE(all<P::Download>(serve(policy, stable, signed_build(key, "1.1.0"))).empty());
        EXPECT_EQ(policy.service.view().latest_channel, "stable");
        EXPECT_FALSE(policy.service.view().startup_pending);
    }

    TEST_F(UpdateServiceTest, AnUnwritableStartupInstallExposesTheVerifiedArchiveForManualInstall) {
        auto config = base_config();
        config.install_dir_writable = false;
        P policy(config, {});
        policy.service.begin_startup(now);
        const auto build = signed_build(key, "1.1.0");
        const auto download = one<P::Download>(serve(policy, policy.take(), build));
        const auto extracted = one<P::Extract>(finish_download(policy, build, download));
        policy.service.unpack_finished(extracted.request, {});
        EXPECT_TRUE(all<P::Apply>(policy.take()).empty());
        EXPECT_FALSE(policy.service.view().can_apply);
        EXPECT_EQ(policy.service.view().manual_install_path, update::display_path(extracted.archive));
        EXPECT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
    }

    TEST_F(UpdateServiceTest, StartupDoesNotReinstallAQuarantinedVersion) {
        P policy(base_config(), {.track = {}, .dismissed = {}, .failed_version = "1.1.0"});
        policy.service.begin_startup(now);
        EXPECT_TRUE(all<P::Download>(serve(policy, policy.take(), signed_build(key, "1.1.0"))).empty());
        EXPECT_FALSE(policy.service.view().startup_pending);
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
    }

    TEST_F(UpdateServiceTest, ThePickerRespectsAnActiveMinimumWithoutDroppingHistoryRequests) {
        P policy(base_config(), {});
        policy.service.set_minimum_version("1.1.0", now);
        std::ignore = policy.take();
        const auto requests = load_release_list(policy, R"(<a href="1.0.0/">1.0.0</a><a href="1.1.0/">1.1.0</a>)");
        EXPECT_EQ(fetch_at(requests, std::string(kStableDir) + "1.0.0/manifest.json").url,
                  std::string(kStableDir) + "1.0.0/manifest.json");
        ASSERT_EQ(policy.service.view().releases.size(), 1u);
        EXPECT_EQ(policy.service.view().releases.front().version.to_string(), "1.1.0");
        policy.service.set_minimum_version("", now);
        EXPECT_FALSE(policy.service.view().update_required);
        EXPECT_EQ(policy.service.view().releases.size(), 2u);
    }

    TEST_F(UpdateServiceTest, ACompatibilityDocumentRequiresAValidSignatureScopeAndFreshness) {
        using namespace std::chrono;
        const auto clock = system_clock::time_point{} + 100s;
        const auto trusted = update::minisign::parse_public_key(key.public_key_line());
        ASSERT_TRUE(trusted.has_value());
        const std::array keys{*trusted};
        const auto policy = [&](std::string_view document, const std::string& signature) {
            return update::verified_compatibility_policy(document,
                                                         signature,
                                                         keys,
                                                         "driscord",
                                                         "https://api.test",
                                                         clock);
        };
        const std::string valid = R"({"schema":1,"project":"driscord","api_origin":"https://api.test",
                                      "revision":8,"expires_at":101,"minimum_version":"1.2.0-rc.1"})";
        const auto result = policy(valid, key.sign_content(valid));
        ASSERT_TRUE(result.has_value());
        EXPECT_EQ(result->revision, 8u);
        EXPECT_EQ(result->expires_at, sys_seconds{101s});
        ASSERT_TRUE(result->minimum_version.has_value());
        EXPECT_EQ(result->minimum_version->to_string(), "1.2.0-rc.1");
        EXPECT_FALSE(policy(valid, "invalid signature"));

        const std::string foreign = R"({"schema":1,"project":"driscord","api_origin":"https://other.test",
                                        "revision":8,"expires_at":101,"minimum_version":"1.2.0"})";
        EXPECT_FALSE(policy(foreign, key.sign_content(foreign)));
        const std::string expired = R"({"schema":1,"project":"driscord","api_origin":"https://api.test",
                                        "revision":8,"expires_at":100,"minimum_version":"1.2.0"})";
        EXPECT_FALSE(policy(expired, key.sign_content(expired)));

        const std::string withdrawn = R"({"schema":1,"project":"driscord","api_origin":"https://api.test",
                                          "revision":9,"expires_at":101,"minimum_version":""})";
        const auto cleared = policy(withdrawn, key.sign_content(withdrawn));
        ASSERT_TRUE(cleared.has_value());
        EXPECT_FALSE(cleared->minimum_version);
    }

    TEST_F(UpdateServiceTest, WithoutAChannelOrAKeyNothingIsOffered) {
        auto config = base_config();
        config.base_url.clear();
        P without_channel(config, {});
        EXPECT_EQ(without_channel.service.view().state, UpdateState::Disabled);
        EXPECT_FALSE(without_channel.service.view().busy);
        without_channel.service.check(CheckKind::Manual);
        EXPECT_TRUE(without_channel.take().empty());
        without_channel.service.load_releases();
        EXPECT_TRUE(without_channel.take().empty());
        without_channel.service.install_version("1.0.0", "stable");
        EXPECT_TRUE(without_channel.take().empty());
        without_channel.service.show_release_notes("1.0.0", "stable");
        EXPECT_TRUE(without_channel.take().empty());
        without_channel.service.choose_track("beta");
        EXPECT_TRUE(all<P::Fetch>(without_channel.take()).empty());
        EXPECT_EQ(without_channel.service.view().state, UpdateState::Disabled);

        config = base_config();
        config.trusted_keys.clear();
        P without_key(config, {});
        EXPECT_EQ(without_key.service.view().state, UpdateState::Disabled);
        EXPECT_EQ(without_key.service.view().current_version, "1.0.0-dev");
    }

    TEST_F(UpdateServiceTest, ABackgroundCheckFindingNothingNewerIsUpToDate) {
        P policy(base_config(), {});
        EXPECT_EQ(policy.service.view().state, UpdateState::Idle);

        policy.service.check(CheckKind::Background);
        const auto asked = policy.take();
        ASSERT_EQ(asked.size(), 2u);
        EXPECT_EQ(asked[0].action, Action::Fetch);
        EXPECT_EQ(asked[1].action, Action::Publish);
        const auto fetch = one<P::Fetch>(asked);
        EXPECT_EQ(fetch.url, std::string(kStableDir) + "latest.json");
        EXPECT_EQ(fetch.max_bytes, 64u * 1024u);
        EXPECT_EQ(one<P::Publish>(asked).view.state, UpdateState::Checking);
        EXPECT_TRUE(policy.service.view().busy);

        const auto answered = serve(policy, asked, signed_build(key, "1.0.0"));
        EXPECT_EQ(one<P::Publish>(answered).view.state, UpdateState::UpToDate);
        EXPECT_EQ(policy.service.view().latest_version, "1.0.0");
        EXPECT_FALSE(policy.service.view().notice_visible);
        policy.service.download(now);
        EXPECT_TRUE(policy.take().empty());
    }

    TEST_F(UpdateServiceTest, AnUpToDateClientShowsItsReleaseNotes) {
        P policy(base_config(), {});
        EXPECT_TRUE(policy.service.view().latest_notes.empty());
        EXPECT_TRUE(policy.service.view().notes_version.empty());
        policy.service.check(CheckKind::Background);
        auto current = signed_build(key, "1.0.0");
        current.manifest.insert(1, R"("notes":"- what this build already has",)");
        current.signature = key.sign_content(current.manifest);
        serve(policy, policy.take(), current);
        EXPECT_EQ(policy.service.view().state, UpdateState::UpToDate);
        EXPECT_EQ(policy.service.view().latest_notes, "- what this build already has");
        EXPECT_EQ(policy.service.view().notes_version, "1.0.0");
        EXPECT_FALSE(policy.service.view().notice_visible);
        policy.service.download(now);
        EXPECT_TRUE(policy.take().empty());
    }

    TEST_F(UpdateServiceTest, ReleaseNotesSurviveRechecksAndTheirFailures) {
        P policy(base_config(), {});
        auto current = signed_build(key, "1.0.0");
        current.manifest.insert(1, R"("notes":"- trusted notes",)");
        current.signature = key.sign_content(current.manifest);
        policy.service.check(CheckKind::Manual);
        serve(policy, policy.take(), current);

        for (const auto kind : {CheckKind::Background, CheckKind::Manual}) {
            policy.service.check(kind);
            const auto fetch = one<P::Fetch>(policy.take());
            EXPECT_EQ(policy.service.view().state, UpdateState::Checking);
            EXPECT_EQ(policy.service.view().latest_notes, "- trusted notes");
            EXPECT_EQ(policy.service.view().notes_version, "1.0.0");
            EXPECT_TRUE(policy.service.view().latest_version.empty());

            policy.service.fetched(fetch.request, failure("timeout"), now);
            std::ignore = policy.take();
            EXPECT_EQ(policy.service.view().state, UpdateState::Error);
            EXPECT_EQ(policy.service.view().latest_notes, "- trusted notes");
            EXPECT_EQ(policy.service.view().notes_version, "1.0.0");

            auto untrusted = signed_build(key, "1.1.0");
            untrusted.manifest.insert(1, R"("notes":"- untrusted notes",)");
            policy.service.check(kind);
            const auto manifest_fetch = one<P::Fetch>(policy.take());
            policy.service.fetched(manifest_fetch.request, untrusted.manifest, now);
            const auto signature_fetch = one<P::Fetch>(policy.take());
            EXPECT_EQ(policy.service.view().state, UpdateState::Checking);
            EXPECT_EQ(policy.service.view().latest_notes, "- trusted notes");
            EXPECT_EQ(policy.service.view().notes_version, "1.0.0");

            policy.service.fetched(signature_fetch.request, untrusted.signature, now);
            std::ignore = policy.take();
            EXPECT_EQ(policy.service.view().state, UpdateState::Error);
            EXPECT_EQ(policy.service.view().latest_notes, "- trusted notes");
            EXPECT_EQ(policy.service.view().notes_version, "1.0.0");
        }
    }

    TEST_F(UpdateServiceTest, ReleaseNotesSurviveAFailedDownload) {
        P policy(base_config(), {});
        auto newer = signed_build(key, "1.1.0");
        newer.manifest.insert(1, R"("notes":"- faster calls",)");
        newer.signature = key.sign_content(newer.manifest);
        offer(policy, newer);

        policy.service.download(now);
        const auto download = one<P::Download>(policy.take());
        EXPECT_EQ(policy.service.view().latest_notes, "- faster calls");
        EXPECT_EQ(policy.service.view().notes_version, "1.1.0");
        policy.service.download_finished(download.request, std::unexpected(std::string("connection closed")));
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().latest_notes, "- faster calls");
        EXPECT_EQ(policy.service.view().notes_version, "1.1.0");
    }

    TEST_F(UpdateServiceTest, AnOfferedUpdateShowsItsReleaseNotes) {
        P policy(base_config(), {});
        policy.service.check(CheckKind::Background);
        auto newer = signed_build(key, "1.1.0");
        newer.manifest.insert(1, R"("notes":"- faster calls\n- fewer bugs",)");
        newer.signature = key.sign_content(newer.manifest);
        serve(policy, policy.take(), newer);
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_EQ(policy.service.view().latest_notes, "- faster calls\n- fewer bugs");
        EXPECT_EQ(policy.service.view().notes_version, "1.1.0");

        policy.service.check(CheckKind::Manual);
        auto same = signed_build(key, "1.0.0");
        same.manifest.insert(1, R"("notes":"- what this build already has",)");
        same.signature = key.sign_content(same.manifest);
        serve(policy, policy.take(), same);
        EXPECT_EQ(policy.service.view().state, UpdateState::UpToDate);
        EXPECT_EQ(policy.service.view().latest_notes, "- what this build already has");
        EXPECT_EQ(policy.service.view().notes_version, "1.0.0");

        policy.service.check(CheckKind::Manual);
        serve(policy, policy.take(), signed_build(key, "1.0.0"));
        EXPECT_TRUE(policy.service.view().latest_notes.empty());
        EXPECT_TRUE(policy.service.view().notes_version.empty());
    }

    TEST_F(UpdateServiceTest, ABackgroundCheckFindingANewerVersionRaisesTheNotice) {
        P policy(base_config(), {});
        policy.service.check(CheckKind::Background);
        serve(policy, policy.take(), signed_build(key, "1.1.0"));
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_EQ(policy.service.view().latest_version, "1.1.0");
        EXPECT_TRUE(policy.service.view().notice_visible);
        EXPECT_FALSE(policy.service.view().busy);

        policy.service.dismiss();
        const auto dismissed = policy.take();
        EXPECT_EQ(one<P::StoreDismissed>(dismissed).version, "1.1.0");
        EXPECT_FALSE(one<P::Publish>(dismissed).view.notice_visible);
        policy.service.check(CheckKind::Background);
        serve(policy, policy.take(), signed_build(key, "1.1.0"));
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_FALSE(policy.service.view().notice_visible);

        policy.service.check(CheckKind::Background);
        serve(policy, policy.take(), signed_build(key, "1.2.0"));
        EXPECT_TRUE(policy.service.view().notice_visible);
    }

    TEST_F(UpdateServiceTest, ABackgroundCheckFindingTheStoredDismissedVersionStaysQuiet) {
        P policy(base_config(), {.track = {}, .dismissed = "1.1.0"});
        policy.service.check(CheckKind::Background);
        serve(policy, policy.take(), signed_build(key, "1.1.0"));
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_FALSE(policy.service.view().notice_visible);
    }

    TEST_F(UpdateServiceTest, AManualCheckRaisesNoNotice) {
        P policy(base_config(), {});
        policy.service.check(CheckKind::Manual);
        serve(policy, policy.take(), signed_build(key, "1.1.0"));
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_FALSE(policy.service.view().notice_visible);
    }

    TEST_F(UpdateServiceTest, ASecondCheckWhileCheckingDoesNothing) {
        P policy(base_config(), {});
        policy.service.check(CheckKind::Manual);
        std::ignore = policy.take();
        policy.service.check(CheckKind::Manual);
        EXPECT_TRUE(policy.take().empty());
        policy.service.check(CheckKind::Background);
        EXPECT_TRUE(policy.take().empty());
    }

    TEST_F(UpdateServiceTest, TheBetaTrackTakesTheHigherOfTwoChannels) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        EXPECT_EQ(policy.service.view().track, Track::Beta);

        policy.service.check(CheckKind::Manual);
        auto asked = policy.take();
        auto next = serve(policy, asked, signed_build(key, "1.1.0"));
        EXPECT_EQ(one<P::Fetch>(next).url, std::string(kBetaDir) + "latest.json");
        serve(policy, next, signed_build(key, "1.2.0-rc.1", "beta"));
        EXPECT_EQ(policy.service.view().latest_version, "1.2.0-rc.1");

        policy.service.check(CheckKind::Manual);
        next = serve(policy, policy.take(), signed_build(key, "1.3.0"));
        serve(policy, next, signed_build(key, "1.2.0-rc.1", "beta"));
        EXPECT_EQ(policy.service.view().latest_version, "1.3.0");
    }

    TEST_F(UpdateServiceTest, AMissingBetaChannelLeavesTheStableOneToDecide) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.check(CheckKind::Manual);
        const auto next = serve(policy, policy.take(), signed_build(key, "1.1.0"));
        refuse(policy, next, "404");
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_EQ(policy.service.view().latest_version, "1.1.0");
    }

    TEST_F(UpdateServiceTest, AMissingStableChannelFailsTheCheck) {
        P policy(base_config(), {});
        policy.service.check(CheckKind::Manual);
        refuse(policy, policy.take(), "oversized response");
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error, "update check failed: oversized response");
        EXPECT_FALSE(policy.service.view().busy);
    }

    TEST_F(UpdateServiceTest, ABetaBuildStartsOnTheBetaTrack) {
        auto config = base_config();
        config.current_version = "1.2.0-rc.1";
        EXPECT_EQ(P(config, {}).service.view().track, Track::Beta);
        EXPECT_EQ(P(config, {.track = "stable", .dismissed = {}}).service.view().track, Track::Stable);
    }

    TEST_F(UpdateServiceTest, AnAnswerToAnEarlierCheckDoesNothing) {
        P policy(base_config(), {});
        policy.service.check(CheckKind::Manual);
        const auto first = one<P::Fetch>(policy.take());
        policy.service.fetched(first.request, failure("timeout"), now);
        std::ignore = policy.take();
        ASSERT_EQ(policy.service.view().state, UpdateState::Error);

        policy.service.check(CheckKind::Manual);
        const auto second = policy.take();
        EXPECT_NE(one<P::Fetch>(second).request, first.request);
        const auto build = signed_build(key, "1.1.0");
        policy.service.fetched(first.request, build.manifest, now);
        EXPECT_TRUE(policy.take().empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::Checking);
        serve(policy, second, build);
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
    }

    TEST_F(UpdateServiceTest, ATamperedSignatureStopsTheCheck) {
        P policy(base_config(), {});
        auto build = signed_build(key, "1.1.0");
        build.signature = signed_build(key, "1.2.0").signature;
        policy.service.check(CheckKind::Manual);
        const auto answered = serve(policy, policy.take(), build);
        EXPECT_TRUE(all<P::Fetch>(answered).empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_TRUE(policy.service.view().error.starts_with("manifest signature rejected: "))
            << policy.service.view().error;
        EXPECT_TRUE(policy.service.view().latest_version.empty());
    }

    TEST_F(UpdateServiceTest, ASignedManifestForAnotherTargetIsRejected) {
        auto config = base_config();
        config.target.manifest_target = "windows/amd64";
        P policy(config, {});
        policy.service.check(CheckKind::Manual);
        serve(policy, policy.take(), signed_build(key, "1.1.0"));
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_TRUE(policy.service.view().error.starts_with("manifest rejected: ")) << policy.service.view().error;
    }

    TEST_F(UpdateServiceTest, TheDownloadStreamsIntoTheUpdateDirectoryAndPublishesItsProgress) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);

        policy.service.download(now);
        const auto started = policy.take();
        ASSERT_EQ(started.size(), 3u);
        EXPECT_EQ(started[0].action, Action::Download);
        EXPECT_EQ(started[1].action, Action::Wake);
        EXPECT_EQ(started[2].action, Action::Publish);
        const auto download = one<P::Download>(started);
        EXPECT_EQ(download.url, std::string(kStableDir) + "1.1.0/" + build.name);
        EXPECT_EQ(download.part, kRoot / ".update" / "download" / (build.name + ".part"));
        EXPECT_EQ(download.size, std::int64_t(build.archive.size()));
        EXPECT_EQ(one<P::Wake>(started).timer, P::Timer::Stall);
        EXPECT_EQ(one<P::Wake>(started).at, now + 60s);
        EXPECT_EQ(policy.service.view().state, UpdateState::Downloading);
        EXPECT_TRUE(policy.service.view().busy);
        EXPECT_EQ(policy.service.view().progress, 0.0);

        const auto bytes = test_support::bytes_of(build.archive);
        policy.service.download_data(download.request, bytes.subspan(0, 3), now);
        const auto first = policy.take();
        EXPECT_TRUE(all<P::Publish>(first).empty());
        ASSERT_EQ(policy.progress.size(), 1u);
        EXPECT_GT(policy.progress.back(), 0.0);
        policy.service.download_data(download.request, bytes.subspan(3), now);
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view().progress, 1.0);

        policy.service.download_finished(download.request, {});
        const auto finished = policy.take();
        const auto extract = one<P::Extract>(finished);
        EXPECT_EQ(extract.part, download.part);
        EXPECT_EQ(extract.archive, kRoot / ".update" / "download" / build.name);
        EXPECT_EQ(extract.payload, kRoot / ".update" / "payload");
        EXPECT_EQ(policy.service.view().state, UpdateState::Extracting);

        policy.service.unpack_finished(extract.request, {});
        const auto unpacked = policy.take();
        EXPECT_EQ(one<P::Publish>(unpacked).view.state, UpdateState::ReadyToApply);
        EXPECT_TRUE(policy.service.view().can_apply);
        EXPECT_TRUE(policy.service.view().apply_hint.empty());
        EXPECT_EQ(policy.service.view().latest_version, "1.1.0");
    }

    TEST_F(UpdateServiceTest, ProgressIsPublishedInStepsOfAPercent) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "1.1.0", "stable", false, std::string(1000, 'x'));
        offer(policy, build);

        policy.service.download(now);
        const auto download = one<P::Download>(policy.take());
        const auto bytes = test_support::bytes_of(build.archive);
        std::size_t published = 0;
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            policy.service.download_data(download.request, bytes.subspan(i, 1), now);
            published += all<P::Publish>(policy.take()).size();
        }
        EXPECT_EQ(published, 0u);
        EXPECT_GE(policy.progress.size(), 90u);
        EXPECT_LE(policy.progress.size(), 100u);
        ASSERT_FALSE(policy.progress.empty());
        EXPECT_EQ(policy.progress.back(), 1.0);
        EXPECT_EQ(policy.service.view().progress, 1.0);
    }

    TEST_F(UpdateServiceTest, AStalledDownloadIsGivenUp) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        policy.service.download(now);
        const auto started = policy.take();
        const auto download = one<P::Download>(started);
        const auto stall = one<P::Wake>(started);

        policy.service.download_data(download.request, test_support::bytes_of(build.archive).subspan(0, 1), now + 30s);
        std::ignore = policy.take();
        policy.service.timer(P::Timer::Stall, stall.serial, now + 60s);
        const auto again = policy.take();
        const auto next = one<P::Wake>(again);
        EXPECT_EQ(next.at, now + 90s);
        EXPECT_TRUE(all<P::Cancel>(again).empty());
        policy.service.timer(P::Timer::Stall, stall.serial, now + 90s);
        EXPECT_TRUE(policy.take().empty());

        policy.service.timer(P::Timer::Stall, next.serial, now + 90s);
        const auto given_up = policy.take();
        EXPECT_EQ(one<P::Cancel>(given_up).request, download.request);
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error, "download failed: no data for 60 s");
        EXPECT_EQ(policy.service.view().latest_version, "1.1.0");

        policy.service.download_finished(download.request, failed("Operation canceled"));
        EXPECT_TRUE(policy.take().empty());
    }

    TEST_F(UpdateServiceTest, ADownloadLargerThanItsManifestIsCancelled) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        policy.service.download(now);
        const auto download = one<P::Download>(policy.take());
        policy.service.download_data(download.request, test_support::bytes_of(build.archive + "!"), now);
        const auto oversized = policy.take();
        EXPECT_EQ(one<P::Cancel>(oversized).request, download.request);
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error, "download size mismatch");
    }

    TEST_F(UpdateServiceTest, ADownloadThatFailsIsReported) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        policy.service.download(now);
        const auto download = one<P::Download>(policy.take());
        policy.service.download_finished(download.request,
                                         failed("not enough disk space in /opt/driscord/.update/download"));
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error,
                  "download failed: not enough disk space in /opt/driscord/.update/download");
    }

    TEST_F(UpdateServiceTest, ADownloadWithTheWrongHashIsDiscarded) {
        P policy(base_config(), {});
        auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        build.archive[0] = 'X';
        Invocation download;
        const auto finished = download_whole(policy, build, &download);
        EXPECT_EQ(one<P::Discard>(finished).path, download.part);
        EXPECT_TRUE(all<P::Extract>(finished).empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error, "download sha256 mismatch");
    }

    TEST_F(UpdateServiceTest, ApkUsesVerifiedDownloadAndSystemInstallerWithoutSwappingOrRestarting) {
        auto config = base_config();
        config.target.artifact = Artifact::Apk;
        config.layout = {};
        config.install_dir_writable = false;
        P policy(config, {});
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        const auto finished = download_whole(policy, build);
        const auto stage = one<Action::StageApk>(finished);
        EXPECT_EQ(stage.path, kFallback / "download" / build.name);
        EXPECT_TRUE(all<P::Extract>(finished).empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::Verifying);
        policy.service.unpack_finished(stage.request, {});
        ASSERT_TRUE(policy.service.view().can_apply);
        std::ignore = policy.take();
        policy.service.apply();
        const auto installation = policy.take();
        EXPECT_EQ(one<Action::InstallApk>(installation).path, stage.path);
        EXPECT_TRUE(all<P::Apply>(installation).empty());
        policy.service.apk_install_finished(failed("Allow installation in Android settings"));
        EXPECT_TRUE(policy.service.view().can_apply);
        EXPECT_EQ(policy.service.view().apply_hint, "Allow installation in Android settings");
        policy.service.apply();
        std::ignore = policy.take();
        policy.service.apk_install_finished({});
        EXPECT_TRUE(all<P::Restart>(policy.take()).empty());
        EXPECT_TRUE(policy.service.view().can_apply);
        EXPECT_FALSE(policy.service.view().busy);
    }

    TEST_F(UpdateServiceTest, ApkWithWrongHashNeverReachesInstallerOrStaging) {
        auto config = base_config();
        config.target.artifact = Artifact::Apk;
        P policy(config, {});
        auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        build.archive[0] = 'X';
        const auto finished = download_whole(policy, build);
        EXPECT_TRUE(all<Action::StageApk>(finished).empty());
        policy.service.apply();
        EXPECT_TRUE(all<Action::InstallApk>(policy.take()).empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
    }

    TEST_F(UpdateServiceTest, AnImageIsStagedWhereItWasDownloaded) {
        auto config = base_config();
        config.target.artifact = Artifact::Image;
        config.layout = {
            .kind = InstallLayout::Kind::AppImage,
            .root_dir = "/home/user/Applications",
            .relaunch_path = "/home/user/Applications/Driscord.AppImage",
            .appimage_path = "/home/user/Applications/Driscord.AppImage",
        };
        P policy(config, {});
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        const auto finished = download_whole(policy, build);
        const auto stage = one<P::StageImage>(finished);
        EXPECT_EQ(stage.image, std::filesystem::path("/home/user/Applications/.update/download") / build.name);
        EXPECT_EQ(policy.service.view().state, UpdateState::Verifying);

        policy.service.unpack_finished(stage.request, failed("downloaded file is not an AppImage"));
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error, "downloaded file is not an AppImage");
    }

    TEST_F(UpdateServiceTest, WindowsInstallerIsVerifiedAndLaunchedInPlace) {
        auto config = base_config();
        config.target = {"windows-amd64", "windows/amd64", "-setup.exe", Artifact::Installer};
        config.project = "driscord-windows-setup";
        config.base_url = "https://updates.test/driscord-windows-setup";
        config.layout = {
            .kind = InstallLayout::Kind::WindowsFlat,
            .root_dir = "C:/Users/tester/AppData/Local/Programs/Driscord",
            .relaunch_path = "C:/Users/tester/AppData/Local/Programs/Driscord/driscord_client.exe",
            .appimage_path = {},
        };
        P policy(config, {});
        Build build;
        build.version = "1.2.0";
        build.name = "driscord-client-1.2.0-windows-x86_64-setup.exe";
        build.archive = "MZfake-windows-installer";
        build.manifest = test_support::update_manifest(build.version,
                                                       build.name,
                                                       build.archive,
                                                       "stable",
                                                       false,
                                                       "windows/amd64",
                                                       "driscord-windows-setup");
        build.signature = key.sign_content(build.manifest);

        policy.service.check(CheckKind::Manual);
        serve(policy, policy.take(), build);
        ASSERT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);

        const auto finished = download_whole(policy, build);
        const auto stage = one<Action::StageInstaller>(finished);
        EXPECT_EQ(stage.path, config.layout.root_dir / ".update" / "download" / build.name);
        EXPECT_EQ(policy.service.view().state, UpdateState::Verifying);

        policy.service.unpack_finished(stage.request, {});
        std::ignore = policy.take();
        ASSERT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        EXPECT_TRUE(policy.service.view().can_apply);
        EXPECT_TRUE(policy.service.view().apply_hint.empty());

        policy.service.apply();
        const auto launched = one<Action::RunInstaller>(policy.take());
        EXPECT_EQ(launched.path, stage.path);
        EXPECT_EQ(launched.root_dir, config.layout.root_dir);
        EXPECT_EQ(policy.service.view().state, UpdateState::Applying);

        policy.service.installer_failed("could not start the installer; run it manually");
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error, "could not start the installer; run it manually");
    }

    TEST(UpdateStagingHelpers, FormatsWindowsInstallerArgumentsAndSetupBaseUrl) {
        EXPECT_EQ(update::windows_installer_arguments(4242, "C:/Users/Alice/AppData/Local/Programs/Driscord/"),
                  "/S /WAITPID=4242 /RELAUNCH /D=C:\\Users\\Alice\\AppData\\Local\\Programs\\Driscord");
        EXPECT_EQ(update::windows_installer_arguments(0, "C:/Program Files/Driscord"),
                  "/S /RELAUNCH /D=C:\\Program Files\\Driscord");
        EXPECT_EQ(update::windows_setup_base_url("https://updates.test/driscord", "driscord", "driscord-windows-setup"),
                  "https://updates.test/driscord-windows-setup");
        EXPECT_EQ(update::windows_setup_base_url("https://updates.test/driscord-testing/",
                                                 "driscord-testing",
                                                 "driscord-testing-windows-setup"),
                  "https://updates.test/driscord-testing-windows-setup");
        EXPECT_EQ(update::windows_setup_base_url("http://127.0.0.1:8080/custom", "driscord", "driscord-windows-setup"),
                  "http://127.0.0.1:8080/custom");
    }

    TEST_F(UpdateServiceTest, TwoStageWindowsBridgeUpgradeFromLegacyBetaZipToModernSetupExe) {
        const auto install_root = std::filesystem::path("C:/Users/tester/AppData/Local/Programs/Driscord");
        const auto install_exe = install_root / "driscord_client.exe";
        const auto make_win_build = [&](std::string version,
                                        std::string channel,
                                        std::string suffix,
                                        std::string project,
                                        std::string payload) {
            Build build;
            build.version = std::move(version);
            build.name = "driscord-client-" + build.version + "-windows-x86_64" + suffix;
            build.archive = std::move(payload);
            build.manifest = test_support::update_manifest(build.version,
                                                           build.name,
                                                           build.archive,
                                                           channel,
                                                           false,
                                                           "windows/amd64",
                                                           project);
            build.signature = key.sign_content(build.manifest);
            return build;
        };

        // Stage 0 (regression check): legacy rc.3 (.zip-only on project "driscord") stays
        // UpToDate if /driscord/beta/windows-amd64/latest.json was left at rc.3 while only
        // driscord-windows-setup moved to rc.5 -setup.exe.
        auto legacy_cfg = base_config();
        legacy_cfg.current_version = "0.1.50-rc.3";
        legacy_cfg.current_display = "0.1.50-rc.3";
        legacy_cfg.target = {"windows-amd64", "windows/amd64", ".zip", Artifact::Archive};
        legacy_cfg.project = "driscord";
        legacy_cfg.base_url = "https://updates.test/driscord";
        legacy_cfg.layout = {
            .kind = InstallLayout::Kind::WindowsFlat,
            .root_dir = install_root,
            .relaunch_path = install_exe,
            .appimage_path = {},
        };
        const auto stable_old = make_win_build("0.1.49", "stable", ".zip", "driscord", "PK-stable-0.1.49");
        const auto beta_rc3 = make_win_build("0.1.50-rc.3", "beta", ".zip", "driscord", "PK-beta-rc3");
        {
            P stuck_legacy(legacy_cfg, {});
            stuck_legacy.service.check(CheckKind::Manual);
            const auto beta_req = serve(stuck_legacy, stuck_legacy.take(), stable_old);
            EXPECT_EQ(one<P::Fetch>(beta_req).url, "https://updates.test/driscord/beta/windows-amd64/latest.json");
            serve(stuck_legacy, beta_req, beta_rc3);
            EXPECT_EQ(stuck_legacy.service.view().state, UpdateState::UpToDate);
        }

        // Stage 1 (Hop 1): bridge release 0.1.50-rc.6 publishes a legacy .zip on project
        // "driscord", so legacy rc.3 detects, downloads, extracts, and swaps into rc.6.
        const auto bridge_zip = make_win_build("0.1.50-rc.6", "beta", ".zip", "driscord", "PK-bridge-rc6-zip");
        {
            P legacy(legacy_cfg, {});
            legacy.service.check(CheckKind::Manual);
            const auto beta_req = serve(legacy, legacy.take(), stable_old);
            EXPECT_EQ(one<P::Fetch>(beta_req).url, "https://updates.test/driscord/beta/windows-amd64/latest.json");
            serve(legacy, beta_req, bridge_zip);
            ASSERT_EQ(legacy.service.view().state, UpdateState::UpdateAvailable);
            EXPECT_EQ(legacy.service.view().latest_version, "0.1.50-rc.6");
            const auto extract = one<P::Extract>(download_whole(legacy, bridge_zip));
            legacy.service.unpack_finished(extract.request, {});
            std::ignore = legacy.take();
            ASSERT_EQ(legacy.service.view().state, UpdateState::ReadyToApply);
            legacy.service.apply();
            EXPECT_EQ(one<P::Apply>(legacy.take()).layout.root_dir, install_root);
        }

        // Stage 2 (Hop 2): upgraded 0.1.50-rc.6 runs the modern .exe updater on project
        // "driscord-windows-setup" and upgrades silently via -setup.exe to 0.1.50-rc.7.
        auto modern_cfg = legacy_cfg;
        modern_cfg.current_version = "0.1.50-rc.6";
        modern_cfg.current_display = "0.1.50-rc.6";
        modern_cfg.target = {"windows-amd64", "windows/amd64", "-setup.exe", Artifact::Installer};
        modern_cfg.project = "driscord-windows-setup";
        modern_cfg.base_url = "https://updates.test/driscord-windows-setup";
        modern_cfg.compatibility_project = "driscord";
        modern_cfg.compatibility_base_url = "https://updates.test/driscord";
        const auto stable_setup =
            make_win_build("0.1.49", "stable", "-setup.exe", "driscord-windows-setup", "MZ-stable-0.1.49");
        const auto next_setup =
            make_win_build("0.1.50-rc.7", "beta", "-setup.exe", "driscord-windows-setup", "MZ-next-rc7");
        {
            P modern(modern_cfg, {});
            modern.service.check(CheckKind::Manual);
            const auto beta_req = serve(modern, modern.take(), stable_setup);
            EXPECT_EQ(one<P::Fetch>(beta_req).url,
                      "https://updates.test/driscord-windows-setup/beta/windows-amd64/latest.json");
            serve(modern, beta_req, next_setup);
            ASSERT_EQ(modern.service.view().state, UpdateState::UpdateAvailable);
            EXPECT_EQ(modern.service.view().latest_version, "0.1.50-rc.7");
            const auto stage = one<Action::StageInstaller>(download_whole(modern, next_setup));
            modern.service.unpack_finished(stage.request, {});
            std::ignore = modern.take();
            ASSERT_EQ(modern.service.view().state, UpdateState::ReadyToApply);
            modern.service.apply();
            const auto launched = one<Action::RunInstaller>(modern.take());
            EXPECT_EQ(launched.path, stage.path);
            EXPECT_EQ(launched.root_dir, install_root);
        }
    }

    TEST_F(UpdateServiceTest, AListedVersionInstallsFromItsOwnManifest) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "0.9.0", "stable", true);
        policy.service.install_version("0.9.0", "stable");
        const auto asked = policy.take();
        EXPECT_EQ(one<P::Fetch>(asked).url, std::string(kStableDir) + "0.9.0/manifest.json");
        EXPECT_EQ(policy.service.view().state, UpdateState::Checking);

        const auto answered = serve(policy, asked, build);
        const auto download = one<P::Download>(answered);
        EXPECT_EQ(download.url, std::string(kStableDir) + "0.9.0/" + build.name);
        EXPECT_EQ(policy.service.view().state, UpdateState::Downloading);
        EXPECT_EQ(policy.service.view().latest_version, "0.9.0");
        EXPECT_FALSE(policy.service.view().notice_visible);
    }

    TEST_F(UpdateServiceTest, AListedVersionMustBeTheOneItsManifestDescribes) {
        P policy(base_config(), {});
        policy.service.install_version("0.9.0", "stable");
        serve(policy, policy.take(), signed_build(key, "0.8.0", "stable", true));
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error, "manifest rejected: it describes 0.8.0");
    }

    TEST_F(UpdateServiceTest, AListedVersionWithoutASignatureIsRefused) {
        P policy(base_config(), {});
        const auto build = signed_build(key, "0.9.0", "stable", true);
        policy.service.install_version("0.9.0", "stable");
        const auto asked = policy.take();
        policy.service.fetched(one<P::Fetch>(asked).request, build.manifest, now);
        const auto signature = policy.take();
        refuse(policy, signature, "404");
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error,
                  "build 0.9.0 cannot be installed: its signed manifest is missing (update check failed: 404)");
    }

    TEST_F(UpdateServiceTest, OnlyAListedChannelAndAVersionAreInstalled) {
        P policy(base_config(), {});
        policy.service.install_version("0.9.0", "nightly");
        EXPECT_TRUE(policy.take().empty());
        policy.service.install_version("not a version", "stable");
        EXPECT_TRUE(policy.take().empty());
        policy.service.install_version("1.1.0-rc.1", "beta");
        EXPECT_EQ(one<P::Fetch>(policy.take()).url, std::string(kBetaDir) + "1.1.0-rc.1/manifest.json");
        policy.service.install_version("0.9.0", "stable");
        EXPECT_TRUE(policy.take().empty());
    }

    struct ApplyCase {
        Artifact artifact;
        InstallLayout::Kind kind;
        bool writable;
        bool can_apply;
        std::string_view hint;
    };

    class UpdateServiceApplyTest
        : public UpdateServiceTest
        , public ::testing::WithParamInterface<ApplyCase> {};

    TEST_P(UpdateServiceApplyTest, OnlyAPortableInstallItCanWriteIsReplacedInPlace) {
        const auto& param = GetParam();
        auto config = base_config();
        config.target.artifact = param.artifact;
        config.layout.kind = param.kind;
        config.install_dir_writable = param.writable;
        P policy(config, {});
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        const auto finished = download_whole(policy, build);
        const auto request = param.artifact == Artifact::Image       ? one<P::StageImage>(finished).request
                             : param.artifact == Artifact::Installer ? one<Action::StageInstaller>(finished).request
                                                                     : one<P::Extract>(finished).request;
        policy.service.unpack_finished(request, {});
        std::ignore = policy.take();
        ASSERT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        EXPECT_EQ(policy.service.view().can_apply, param.can_apply);
        EXPECT_EQ(policy.service.view().apply_hint, std::string(param.hint));
        if (!param.can_apply) {
            policy.service.apply();
            EXPECT_TRUE(policy.take().empty());
            EXPECT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        }
    }

    constexpr std::string_view kNoImage = "This build does not run from an AppImage; the update was saved to "
                                          "/home/user/.local/share/driscord/updates.";
    constexpr std::string_view kNoPackage = "This build does not run from a portable package; the update was saved to "
                                            "/home/user/.local/share/driscord/updates.";
    constexpr std::string_view kReadOnlyImage = "The install directory is not writable; replace the AppImage in "
                                                "/home/user/.local/share/driscord/updates manually.";
    constexpr std::string_view kReadOnlyArchive = "The install directory is not writable; apply the archive in "
                                                  "/home/user/.local/share/driscord/updates manually.";
    constexpr std::string_view kReadOnlyInstaller = "The install directory is not writable; run the installer in "
                                                    "/home/user/.local/share/driscord/updates manually.";
    constexpr std::string_view kNoWindowsInstall =
        "This build does not run from a Windows installation; run the installer in "
        "/home/user/.local/share/driscord/updates manually.";

    INSTANTIATE_TEST_SUITE_P(
        LayoutKinds,
        UpdateServiceApplyTest,
        ::testing::Values(
            ApplyCase{Artifact::Image, InstallLayout::Kind::AppImage, true, true, ""},
            ApplyCase{Artifact::Image, InstallLayout::Kind::AppImage, false, false, kReadOnlyImage},
            ApplyCase{Artifact::Image, InstallLayout::Kind::None, true, false, kNoImage},
            ApplyCase{Artifact::Archive, InstallLayout::Kind::WindowsFlat, true, true, ""},
            ApplyCase{Artifact::Archive, InstallLayout::Kind::MacBundle, true, true, ""},
            ApplyCase{Artifact::Archive, InstallLayout::Kind::WindowsFlat, false, false, kReadOnlyArchive},
            ApplyCase{Artifact::Archive, InstallLayout::Kind::MacBundle, false, false, kReadOnlyArchive},
            ApplyCase{Artifact::Archive, InstallLayout::Kind::None, true, false, kNoPackage},
            ApplyCase{Artifact::Installer, InstallLayout::Kind::WindowsFlat, true, true, ""},
            ApplyCase{Artifact::Installer, InstallLayout::Kind::WindowsFlat, false, false, kReadOnlyInstaller},
            ApplyCase{Artifact::Installer, InstallLayout::Kind::None, true, false, kNoWindowsInstall}));

    TEST_F(UpdateServiceTest, ApplyingRestartsIntoTheNewVersion) {
        const auto config = base_config();
        P policy(config, {});
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        policy.service.unpack_finished(one<P::Extract>(download_whole(policy, build)).request, {});
        std::ignore = policy.take();

        policy.service.apply();
        const auto applying = policy.take();
        const auto apply = one<P::Apply>(applying);
        EXPECT_EQ(apply.layout, config.layout);
        EXPECT_EQ(apply.staged, kRoot / ".update" / "payload");
        EXPECT_EQ(policy.service.view().state, UpdateState::Applying);
        EXPECT_TRUE(policy.service.view().busy);

        policy.service.apply_finished({}, now);
        const auto restart = one<P::Restart>(policy.take());
        EXPECT_EQ(restart.program, config.layout.relaunch_path);
        EXPECT_EQ(restart.working_dir, kRoot);

        policy.service.restart_failed();
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error,
                  "the new version is installed but could not be started; restart manually");
    }

    TEST_F(UpdateServiceTest, AFailedApplySaysWhatWasRestored) {
        const auto config = base_config();
        P policy(config, {});
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        policy.service.unpack_finished(one<P::Extract>(download_whole(policy, build)).request, {});
        std::ignore = policy.take();
        policy.service.apply();
        std::ignore = policy.take();
        // A restored install is tried again; the last attempt reports.
        for (int attempt = 1; attempt < P::Service::kApplyAttempts; ++attempt) {
            policy.service.apply_finished(std::unexpected(update::SwapError{"disk full", update::Rollback::Restored}),
                                          now);
            const auto retry = one<P::Wake>(policy.take());
            EXPECT_EQ(retry.timer, P::Timer::Apply);
            EXPECT_EQ(retry.at, now + 500ms);
            EXPECT_EQ(policy.service.view().state, UpdateState::Applying);
            policy.service.timer(P::Timer::Apply, retry.serial, now + 500ms);
            EXPECT_EQ(one<P::Apply>(policy.take()).staged, kRoot / ".update" / "payload");
        }
        policy.service.apply_finished(std::unexpected(update::SwapError{"disk full", update::Rollback::Restored}), now);
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view().state, UpdateState::Error);
        EXPECT_EQ(policy.service.view().error,
                  "applying the update failed: disk full - the previous files were restored");

        offer(policy, build);
        policy.service.unpack_finished(one<P::Extract>(download_whole(policy, build)).request, {});
        std::ignore = policy.take();
        policy.service.apply();
        std::ignore = policy.take();
        // Files left half moved are not touched again.
        policy.service.apply_finished(std::unexpected(update::SwapError{"disk full", update::Rollback::Incomplete}),
                                      now);
        EXPECT_TRUE(all<P::Wake>(policy.take()).empty());
        EXPECT_EQ(policy.service.view().error,
                  "applying the update failed and the previous files could not all be restored: disk full - reinstall "
                  "Driscord; the old files are in " +
                      update::display_path(update::backup_dir(config.layout)));
    }

    TEST_F(UpdateServiceTest, ChangingTheTrackStoresItAndChecksAgain) {
        P policy(base_config(), {});
        policy.service.choose_track("beta");
        const auto changed = policy.take();
        EXPECT_EQ(one<P::StoreTrack>(changed).track, Track::Beta);
        EXPECT_EQ(one<P::Fetch>(changed).url, std::string(kStableDir) + "latest.json");
        EXPECT_EQ(policy.service.view().track, Track::Beta);
        EXPECT_EQ(policy.service.view().state, UpdateState::Checking);

        policy.service.choose_track("beta");
        EXPECT_TRUE(policy.take().empty());
        policy.service.choose_track("nightly");
        EXPECT_TRUE(policy.take().empty());
    }

    TEST_F(UpdateServiceTest, AReleasedBuildChecksSoonAfterItStartsAndThenPeriodically) {
        P policy(base_config(), {});
        policy.service.start(now);
        const auto started = policy.take();
        const auto wakes = all<P::Wake>(started);
        ASSERT_EQ(wakes.size(), 2u);
        EXPECT_EQ(wakes[0].timer, P::Timer::Cleanup);
        EXPECT_EQ(wakes[0].at, now + 3s);
        EXPECT_EQ(wakes[1].timer, P::Timer::Check);
        EXPECT_EQ(wakes[1].at, now + 15s);

        policy.service.timer(P::Timer::Cleanup, wakes[0].serial, now + 3s);
        const auto cleaned = policy.take();
        EXPECT_EQ(one<P::CleanUp>(cleaned).root_dir, kRoot);
        policy.service.timer(P::Timer::Cleanup, wakes[0].serial, now + 3s);
        EXPECT_TRUE(policy.take().empty());

        policy.service.timer(P::Timer::Check, wakes[1].serial, now + 15s);
        const auto first = policy.take();
        const auto period = one<P::Wake>(first);
        EXPECT_EQ(period.at, now + 15s + 6h);
        EXPECT_EQ(one<P::Fetch>(first).url, std::string(kStableDir) + "latest.json");
        serve(policy, first, signed_build(key, "1.1.0"));
        EXPECT_TRUE(policy.service.view().notice_visible);

        // A standing offer is asked about again: the channel may have
        // published past the build this check found.
        policy.service.timer(P::Timer::Check, period.serial, now + 15s + 6h);
        const auto later = policy.take();
        EXPECT_EQ(all<P::Wake>(later).size(), 1u);
        EXPECT_EQ(one<P::Fetch>(later).url, std::string(kStableDir) + "latest.json");
        policy.service.timer(P::Timer::Check, period.serial, now + 15s + 6h);
        EXPECT_TRUE(policy.take().empty());
    }

    TEST_F(UpdateServiceTest, ADevelopmentBuildOnlyCleansUp) {
        auto config = base_config();
        config.automatic_checks = false;
        P policy(config, {});
        policy.service.start(now);
        const auto wakes = all<P::Wake>(policy.take());
        ASSERT_EQ(wakes.size(), 1u);
        EXPECT_EQ(wakes[0].timer, P::Timer::Cleanup);

        config.layout = {};
        P not_portable(config, {});
        not_portable.service.start(now);
        EXPECT_TRUE(not_portable.take().empty());
    }

    TEST_F(UpdateServiceTest, TheUpdateDirectoryIsNotCleanedUnderADownload) {
        P policy(base_config(), {});
        policy.service.start(now);
        const auto cleanup = all<P::Wake>(policy.take()).front();
        const auto build = signed_build(key, "1.1.0");
        offer(policy, build);
        policy.service.download(now);
        std::ignore = policy.take();
        policy.service.timer(P::Timer::Cleanup, cleanup.serial, now + 3s);
        EXPECT_TRUE(policy.take().empty());
    }

    TEST_F(UpdateServiceTest, StableHistoryNeverFetchesBetaOrPrereleaseNotes) {
        P policy(base_config(), {});
        policy.service.load_releases();
        const auto initial = policy.take();
        ASSERT_EQ(all<P::Fetch>(initial).size(), 2u);
        EXPECT_EQ(fetch_at(initial, std::string(kStableDir) + "latest.json").url,
                  std::string(kStableDir) + "latest.json");
        std::string index = R"(<a href="1.0.0/">)";
        for (std::size_t n = 1; n <= update::kMaxListedReleases; ++n)
            index += "<a href=\"1.1.0-rc." + std::to_string(n) + "/\">";
        policy.service.fetched(fetch_at(initial, std::string(kStableDir)).request, index, now);
        EXPECT_EQ(one<P::Fetch>(policy.take()).url, std::string(kStableDir) + "1.0.0/manifest.json");
        ASSERT_EQ(policy.service.view().releases.size(), 1u);
        EXPECT_FALSE(policy.service.view().releases.front().version.is_prerelease());
    }

    TEST_F(UpdateServiceTest, StableHistoryIgnoresPendingBetaIndexAndNotes) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.load_releases();
        const auto initial = policy.take();
        policy.service.fetched(fetch_at(initial, std::string(kStableDir)).request, std::string{}, now);
        policy.service.fetched(fetch_at(initial, std::string(kBetaDir)).request, R"(<a href="1.1.0-rc.1/">)", now);
        const auto notes = one<P::Fetch>(policy.take());
        policy.service.load_releases();
        const auto old = policy.take();
        policy.service.choose_track("stable");
        const auto stable = policy.take();
        EXPECT_TRUE(policy.service.view().releases.empty());
        policy.service.fetched(notes.request, signed_build(key, "1.1.0-rc.1", "beta").manifest, now);
        policy.service.fetched(fetch_at(old, std::string(kStableDir)).request, std::string{}, now);
        policy.service.fetched(fetch_at(old, std::string(kBetaDir)).request, R"(<a href="1.1.0-rc.2/">)", now);
        EXPECT_TRUE(policy.take().empty());
        policy.service.fetched(fetch_at(stable, std::string(kStableDir)).request, R"(<a href="1.0.0/">)", now);
        EXPECT_EQ(one<P::Fetch>(policy.take()).url, std::string(kStableDir) + "1.0.0/manifest.json");
    }

    TEST_F(UpdateServiceTest, LoadingReleasesAlsoFetchesTheirNotes) {
        auto config = base_config();
        config.automatic_checks = false;
        P policy(config, {.track = "beta", .dismissed = {}});
        policy.service.load_releases();
        const auto asked = policy.take();
        const auto fetches = all<P::Fetch>(asked);
        ASSERT_EQ(fetches.size(), 3u);
        EXPECT_EQ(fetches[0].url, std::string(kStableDir));
        EXPECT_EQ(fetches[1].url, std::string(kBetaDir));
        EXPECT_EQ(fetches[2].url, std::string(kStableDir) + "latest.json");
        EXPECT_EQ(fetches[0].max_bytes, 512u * 1024u);
        EXPECT_EQ(policy.service.view().state, UpdateState::Checking);

        policy.service.load_releases();
        const auto again = all<P::Fetch>(policy.take());
        ASSERT_EQ(again.size(), 2u);
        policy.service.fetched(fetches[0].request, R"(<a href="9.0.0/">)", now);
        EXPECT_TRUE(policy.take().empty());
        policy.service.fetched(fetches[1].request, failure("404"), now);
        EXPECT_TRUE(policy.take().empty());

        policy.service.fetched(again[1].request, R"(<a href="1.1.0-rc.1/">x</a><a href="evil/">)", now);
        EXPECT_TRUE(policy.take().empty());
        policy.service.fetched(
            again[0].request,
            R"(<a href="../">../</a><a href="0.9.0/">0.9.0/</a><a href="1.0.0/">1.0.0/</a><a href="1.1.0/">x</a>)",
            now);
        const auto listed = policy.take();
        const auto releases = one<P::Publish>(listed).view.releases;
        ASSERT_EQ(releases.size(), 4u);
        EXPECT_EQ(releases[0].version.to_string(), "1.1.0");
        EXPECT_EQ(releases[1].version.to_string(), "1.1.0-rc.1");
        EXPECT_EQ(releases[1].channel, "beta");
        EXPECT_TRUE(releases[2].installed);
        EXPECT_EQ(releases[3].version.to_string(), "0.9.0");
        auto latest = signed_build(key, "1.1.0");
        latest.manifest.insert(1, R"("notes":"- changes from the version list",)");
        latest.signature = key.sign_content(latest.manifest);
        const auto beta_request = serve(policy, Calls{fetches[2]}, latest);
        policy.service.fetched(one<P::Fetch>(beta_request).request, failure("404"), now);
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_EQ(policy.service.view().latest_notes, "- changes from the version list");
        EXPECT_FALSE(policy.service.view().notice_visible);
        EXPECT_EQ(policy.service.view().releases.size(), 4u);
    }

    TEST_F(UpdateServiceTest, LoadingReleasesRefreshesNotesAndPreservesAStagedUpdate) {
        P policy(base_config(), {});
        const auto build = with_notes(signed_build(key, "1.1.0"), "- ready to install");
        offer(policy, build);
        const auto unpack = one<P::Extract>(download_whole(policy, build));
        policy.service.unpack_finished(unpack.request, {});
        std::ignore = policy.take();
        ASSERT_EQ(policy.service.view().state, UpdateState::ReadyToApply);

        policy.service.load_releases();
        const auto fetches = all<P::Fetch>(policy.take());
        EXPECT_EQ(fetches.size(), 2u);
        EXPECT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        EXPECT_TRUE(policy.service.view().can_apply);
        EXPECT_EQ(policy.service.view().latest_notes, "- ready to install");
        const auto before = policy.service.view();
        const auto latest = with_notes(signed_build(key, "1.2.0"), "- just released");
        const auto refreshed = serve(policy, Calls{fetch_at(fetches, std::string(kStableDir) + "latest.json")}, latest);
        EXPECT_TRUE(all<P::Download>(refreshed).empty());
        EXPECT_TRUE(all<P::Cancel>(refreshed).empty());
        auto expected = before;
        expected.latest_notes = "- just released";
        expected.notes_version = "1.2.0";
        EXPECT_EQ(policy.service.view(), expected);

        policy.service.apply();
        EXPECT_EQ(one<P::Apply>(policy.take()).staged, kRoot / ".update" / "payload");
    }

    TEST_F(UpdateServiceTest, LoadingLatestNotesDoesNotInterruptADownload) {
        P policy(base_config(), {});
        const auto build = with_notes(signed_build(key, "1.1.0"), "- offered update");
        offer(policy, build);
        policy.service.download(now);
        const auto download = one<P::Download>(policy.take());
        const auto archive = std::string_view(build.archive);
        const auto first_size = archive.size() / 2;
        policy.service.download_data(download.request, test_support::bytes_of(archive.substr(0, first_size)), now);
        std::ignore = policy.take();
        const auto before = policy.service.view();
        ASSERT_GT(before.progress, 0.0);
        ASSERT_LT(before.progress, 1.0);

        policy.service.load_releases();
        const auto asked = policy.take();
        ASSERT_EQ(all<P::Fetch>(asked).size(), 2u);
        EXPECT_EQ(policy.service.view(), before);
        const auto latest = with_notes(signed_build(key, "1.2.0"), "- latest release");
        const auto refreshed = serve(policy, Calls{fetch_at(asked, std::string(kStableDir) + "latest.json")}, latest);
        EXPECT_TRUE(all<P::Download>(refreshed).empty());
        EXPECT_TRUE(all<P::Cancel>(refreshed).empty());
        auto expected = before;
        expected.latest_notes = "- latest release";
        expected.notes_version = "1.2.0";
        EXPECT_EQ(policy.service.view(), expected);

        policy.service.download_data(download.request, test_support::bytes_of(archive.substr(first_size)), now + 1s);
        std::ignore = policy.take();
        policy.service.download_finished(download.request, {});
        const auto finished = policy.take();
        EXPECT_TRUE(all<P::Discard>(finished).empty());
        const auto extract = one<P::Extract>(finished);
        EXPECT_EQ(extract.part, download.part);
        EXPECT_EQ(extract.archive, download.part.parent_path() / build.name);
        policy.service.unpack_finished(extract.request, {});
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        EXPECT_EQ(policy.service.view().latest_version, "1.1.0");
        EXPECT_EQ(policy.service.view().latest_notes, "- latest release");
        EXPECT_EQ(policy.service.view().notes_version, "1.2.0");
    }

    TEST_F(UpdateServiceTest, InstallingAnOlderVersionPreservesAndRefreshesLatestNotes) {
        P policy(base_config(), {});
        offer(policy, with_notes(signed_build(key, "1.1.0"), "- latest release"));
        policy.service.install_version("0.9.0", "stable");
        const auto historical_request = policy.take();
        ASSERT_EQ(policy.service.view().state, UpdateState::Checking);
        EXPECT_EQ(policy.service.view().latest_notes, "- latest release");
        EXPECT_EQ(policy.service.view().notes_version, "1.1.0");
        const auto before = policy.service.view();

        policy.service.load_releases();
        const auto asked = policy.take();
        ASSERT_EQ(all<P::Fetch>(asked).size(), 2u);
        const auto latest = with_notes(signed_build(key, "1.2.0"), "- refreshed latest release");
        serve(policy, Calls{fetch_at(asked, std::string(kStableDir) + "latest.json")}, latest);
        auto expected = before;
        expected.latest_notes = "- refreshed latest release";
        expected.notes_version = "1.2.0";
        EXPECT_EQ(policy.service.view(), expected);

        const auto older = with_notes(signed_build(key, "0.9.0", "stable", true), "- historical release");
        const auto downloaded = serve(policy, historical_request, older);
        EXPECT_EQ(one<P::Download>(downloaded).url, std::string(kStableDir) + "0.9.0/" + older.name);
        EXPECT_EQ(policy.service.view().state, UpdateState::Downloading);
        EXPECT_EQ(policy.service.view().latest_version, "0.9.0");
        EXPECT_EQ(policy.service.view().latest_notes, "- refreshed latest release");
        EXPECT_EQ(policy.service.view().notes_version, "1.2.0");
    }

    TEST_F(UpdateServiceTest, LoadingLatestBetaNotesChoosesTheNewestSignedChannel) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.check(CheckKind::Manual);
        const auto initial_beta = serve(policy, policy.take(), signed_build(key, "1.1.0"));
        serve(policy, initial_beta, with_notes(signed_build(key, "1.2.0-rc.1", "beta"), "- offered beta"));
        const auto before = policy.service.view();

        policy.service.load_releases();
        auto asked = policy.take();
        const auto stable = with_notes(signed_build(key, "1.3.0"), "- newest stable");
        auto beta_request = serve(policy, Calls{fetch_at(asked, std::string(kStableDir) + "latest.json")}, stable);
        EXPECT_EQ(one<P::Fetch>(beta_request).url, std::string(kBetaDir) + "latest.json");
        serve(policy, beta_request, with_notes(signed_build(key, "1.2.0-rc.1", "beta"), "- older beta"));
        auto expected = before;
        expected.latest_notes = "- newest stable";
        expected.notes_version = "1.3.0";
        expected.latest_version = "1.3.0";
        expected.latest_channel = "stable";
        expected.manual_download_url = std::string(kStableDir) + stable.version + "/" + stable.name;
        EXPECT_EQ(policy.service.view(), expected);

        policy.service.load_releases();
        asked = policy.take();
        beta_request = serve(policy, Calls{fetch_at(asked, std::string(kStableDir) + "latest.json")}, stable);
        const auto beta = with_notes(signed_build(key, "1.4.0-rc.1", "beta"), "- newest beta");
        serve(policy, beta_request, beta);
        expected.latest_notes = "- newest beta";
        expected.notes_version = "1.4.0-rc.1";
        expected.latest_version = "1.4.0-rc.1";
        expected.latest_channel = "beta";
        expected.manual_download_url = std::string(kBetaDir) + beta.version + "/" + beta.name;
        EXPECT_EQ(policy.service.view(), expected);
    }

    TEST_F(UpdateServiceTest, AFailedRecheckKeepsTheStandingOffer) {
        P policy(base_config(), {});
        offer(policy, with_notes(signed_build(key, "1.1.0"), "- verified release"));
        const auto before = policy.service.view();

        policy.service.load_releases();
        const auto unavailable = fetch_at(policy.take(), std::string(kStableDir) + "latest.json");
        EXPECT_EQ(policy.service.view().state, UpdateState::Checking);
        policy.service.fetched(unavailable.request, failure("timeout"), now);
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view(), before);

        auto tampered = with_notes(signed_build(key, "1.2.0"), "- untrusted release");
        tampered.signature = signed_build(key, "1.3.0").signature;
        policy.service.load_releases();
        const auto manifest = fetch_at(policy.take(), std::string(kStableDir) + "latest.json");
        serve(policy, Calls{manifest}, tampered);
        EXPECT_EQ(policy.service.view(), before);

        policy.service.load_releases();
        const auto unsigned_manifest = fetch_at(policy.take(), std::string(kStableDir) + "latest.json");
        policy.service.fetched(unsigned_manifest.request, tampered.manifest, now);
        const auto missing_signature = one<P::Fetch>(policy.take());
        policy.service.fetched(missing_signature.request, failure("404"), now);
        std::ignore = policy.take();
        EXPECT_EQ(policy.service.view(), before);

        // The download still gets the build the offer names.
        const auto offered = signed_build(key, "1.1.0");
        policy.service.download(now);
        EXPECT_EQ(one<P::Download>(policy.take()).url, std::string(kStableDir) + "1.1.0/" + offered.name);
    }

    TEST_F(UpdateServiceTest, AStandingOfferFollowsTheTrackToTheBuildPublishedSince) {
        P policy(base_config(), {});
        offer(policy, with_notes(signed_build(key, "1.1.0"), "- offered earlier"));
        EXPECT_EQ(policy.service.view().latest_version, "1.1.0");

        policy.service.load_releases();
        const auto asked = policy.take();
        const auto newer = with_notes(signed_build(key, "1.2.0"), "- published since");
        serve(policy, Calls{fetch_at(asked, std::string(kStableDir) + "latest.json")}, newer);
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_EQ(policy.service.view().latest_version, "1.2.0");
        EXPECT_EQ(policy.service.view().latest_notes, "- published since");
        EXPECT_FALSE(policy.service.view().notice_visible);

        policy.service.download(now);
        EXPECT_EQ(one<P::Download>(policy.take()).url, std::string(kStableDir) + "1.2.0/" + newer.name);
    }

    TEST_F(UpdateServiceTest, AStandingOfferWithdrawnFromTheTrackLeavesTheClientUpToDate) {
        P policy(base_config(), {});
        offer(policy, signed_build(key, "1.1.0"));

        policy.service.load_releases();
        const auto asked = policy.take();
        serve(policy, Calls{fetch_at(asked, std::string(kStableDir) + "latest.json")}, signed_build(key, "1.0.0"));
        EXPECT_EQ(policy.service.view().state, UpdateState::UpToDate);
        EXPECT_EQ(policy.service.view().latest_version, "1.0.0");

        policy.service.download(now);
        EXPECT_TRUE(all<P::Download>(policy.take()).empty());
    }

    TEST_F(UpdateServiceTest, ARepeatedReleaseLoadIgnoresEarlierNotesResponses) {
        // A staged update refreshes its notes without rechecking, so the
        // notes requests are the only ones in flight here.
        P policy(base_config(), {});
        const auto staged = with_notes(signed_build(key, "1.1.0"), "- verified release");
        offer(policy, staged);
        const auto unpack = one<P::Extract>(download_whole(policy, staged));
        policy.service.unpack_finished(unpack.request, {});
        std::ignore = policy.take();
        ASSERT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        const auto before = policy.service.view();
        const auto earlier = with_notes(signed_build(key, "1.2.0"), "- superseded notes");

        policy.service.load_releases();
        const auto first_manifest = fetch_at(policy.take(), std::string(kStableDir) + "latest.json");
        policy.service.load_releases();
        const auto second_manifest = fetch_at(policy.take(), std::string(kStableDir) + "latest.json");
        policy.service.fetched(first_manifest.request, earlier.manifest, now);
        EXPECT_TRUE(policy.take().empty());
        policy.service.fetched(second_manifest.request, earlier.manifest, now);
        const auto stale_signature = one<P::Fetch>(policy.take());

        policy.service.load_releases();
        const auto current_manifest = fetch_at(policy.take(), std::string(kStableDir) + "latest.json");
        policy.service.fetched(stale_signature.request, earlier.signature, now);
        EXPECT_TRUE(policy.take().empty());
        EXPECT_EQ(policy.service.view(), before);
        serve(policy, Calls{current_manifest}, with_notes(signed_build(key, "1.3.0"), "- current notes"));
        EXPECT_EQ(policy.service.view().latest_version, "1.1.0");
        EXPECT_EQ(policy.service.view().latest_notes, "- current notes");
        EXPECT_EQ(policy.service.view().notes_version, "1.3.0");
    }

    TEST_F(UpdateServiceTest, ACheckIgnoresAPendingNotesResponse) {
        P policy(base_config(), {});
        const auto staged = with_notes(signed_build(key, "1.1.0"), "- verified release");
        offer(policy, staged);
        const auto unpack = one<P::Extract>(download_whole(policy, staged));
        policy.service.unpack_finished(unpack.request, {});
        std::ignore = policy.take();
        ASSERT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        const auto stale = with_notes(signed_build(key, "9.0.0"), "- stale notes");

        policy.service.load_releases();
        const auto manifest = fetch_at(policy.take(), std::string(kStableDir) + "latest.json");
        policy.service.fetched(manifest.request, stale.manifest, now);
        const auto signature = one<P::Fetch>(policy.take());
        policy.service.check(CheckKind::Manual);
        const auto check_request = policy.take();
        policy.service.fetched(signature.request, stale.signature, now);
        EXPECT_TRUE(policy.take().empty());
        EXPECT_EQ(policy.service.view().state, UpdateState::Checking);
        EXPECT_EQ(policy.service.view().latest_notes, "- verified release");
        serve(policy, check_request, with_notes(signed_build(key, "1.2.0"), "- normal check"));
        EXPECT_EQ(policy.service.view().latest_notes, "- normal check");
        EXPECT_EQ(policy.service.view().notes_version, "1.2.0");
    }

    TEST_F(UpdateServiceTest, ATrackChangeIgnoresAPendingNotesResponse) {
        P policy(base_config(), {});
        const auto staged = with_notes(signed_build(key, "1.1.0"), "- verified release");
        offer(policy, staged);
        const auto unpack = one<P::Extract>(download_whole(policy, staged));
        policy.service.unpack_finished(unpack.request, {});
        std::ignore = policy.take();
        ASSERT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        const auto stale = with_notes(signed_build(key, "9.0.0"), "- stale notes");

        policy.service.load_releases();
        const auto manifest = fetch_at(policy.take(), std::string(kStableDir) + "latest.json");
        policy.service.fetched(manifest.request, stale.manifest, now);
        const auto signature = one<P::Fetch>(policy.take());
        policy.service.choose_track("beta");
        const auto chosen_track = policy.take();
        policy.service.fetched(signature.request, stale.signature, now);
        EXPECT_TRUE(policy.take().empty());
        const auto beta_request = serve(policy,
                                        Calls{fetch_at(chosen_track, std::string(kStableDir) + "latest.json")},
                                        signed_build(key, "1.3.0"));
        serve(policy, beta_request, with_notes(signed_build(key, "1.4.0-rc.1", "beta"), "- chosen track"));
        EXPECT_EQ(policy.service.view().track, Track::Beta);
        EXPECT_EQ(policy.service.view().state, UpdateState::ReadyToApply);
        EXPECT_EQ(policy.service.view().latest_version, "1.1.0");
        EXPECT_EQ(policy.service.view().latest_notes, "- chosen track");
        EXPECT_EQ(policy.service.view().notes_version, "1.4.0-rc.1");
    }

    TEST_F(UpdateServiceTest, AnEarlierStableCheckCannotOverwriteNotesFromTheChosenBetaTrack) {
        P policy(base_config(), {});
        policy.service.check(CheckKind::Manual);
        const auto earlier_check = policy.take();
        ASSERT_EQ(policy.service.view().state, UpdateState::Checking);

        policy.service.choose_track("beta");
        const auto chosen_track = policy.take();
        EXPECT_EQ(one<P::StoreTrack>(chosen_track).track, Track::Beta);
        const auto latest_stable = with_notes(signed_build(key, "1.2.0"), "- latest stable");
        const auto beta_request =
            serve(policy, Calls{fetch_at(chosen_track, std::string(kStableDir) + "latest.json")}, latest_stable);
        serve(policy, beta_request, with_notes(signed_build(key, "1.3.0-rc.1", "beta"), "- chosen beta"));
        EXPECT_EQ(policy.service.view().state, UpdateState::Checking);
        EXPECT_EQ(policy.service.view().latest_notes, "- chosen beta");
        EXPECT_EQ(policy.service.view().notes_version, "1.3.0-rc.1");

        serve(policy, earlier_check, with_notes(signed_build(key, "1.1.0"), "- earlier stable check"));
        EXPECT_EQ(policy.service.view().state, UpdateState::UpdateAvailable);
        EXPECT_EQ(policy.service.view().track, Track::Beta);
        EXPECT_EQ(policy.service.view().latest_notes, "- chosen beta");
        EXPECT_EQ(policy.service.view().notes_version, "1.3.0-rc.1");
    }

    TEST_F(UpdateServiceTest, HistoricalReleaseNotesLoadWithoutInstallingTheVersion) {
        P policy(base_config(), {});
        offer(policy, with_notes(signed_build(key, "1.1.0"), "- latest release"));
        const auto before = policy.service.view();
        policy.service.show_release_notes("0.9.0", "stable");
        const auto asked = policy.take();
        EXPECT_EQ(one<P::Fetch>(asked).url, std::string(kStableDir) + "0.9.0/manifest.json");
        EXPECT_EQ(policy.service.view().state, before.state);
        EXPECT_EQ(policy.service.view().latest_version, before.latest_version);
        const auto historical = with_notes(signed_build(key, "0.9.0", "stable", true), "- historical release");
        const auto answered = serve(policy, asked, historical);
        EXPECT_TRUE(all<P::Download>(answered).empty());
        // The chosen version fills its own entry of the list; the notes shown
        // at the top keep belonging to the build the track offers.
        ASSERT_EQ(policy.service.view().release_notes.size(), 1u);
        EXPECT_EQ(policy.service.view().release_notes[0].version.to_string(), "0.9.0");
        EXPECT_EQ(policy.service.view().release_notes[0].notes, "- historical release");
        EXPECT_EQ(policy.service.view().latest_notes, before.latest_notes);
        EXPECT_EQ(policy.service.view().notes_version, before.notes_version);

        policy.service.check(CheckKind::Manual);
        serve(policy, policy.take(), with_notes(signed_build(key, "1.2.0"), "- newer release"));
        EXPECT_EQ(policy.service.view().latest_notes, "- newer release");
        EXPECT_EQ(policy.service.view().notes_version, "1.2.0");
        EXPECT_EQ(policy.service.view().latest_version, "1.2.0");

        policy.service.load_releases();
        const auto latest_request = fetch_at(policy.take(), std::string(kStableDir) + "latest.json");
        const auto latest_answer =
            serve(policy, Calls{latest_request}, with_notes(signed_build(key, "1.3.0"), "- latest notes"));
        EXPECT_TRUE(all<P::Download>(latest_answer).empty());
        EXPECT_EQ(policy.service.view().latest_version, "1.3.0");
        EXPECT_EQ(policy.service.view().latest_notes, "- latest notes");
        EXPECT_EQ(policy.service.view().notes_version, "1.3.0");
    }

    TEST_F(UpdateServiceTest, HistoricalNotesMustDescribeTheRequestedVersionAndHaveATrustedSignature) {
        P policy(base_config(), {});
        offer(policy, with_notes(signed_build(key, "1.1.0"), "- verified release"));
        const auto before = policy.service.view();
        policy.service.show_release_notes("not a version", "stable");
        EXPECT_TRUE(policy.take().empty());
        policy.service.show_release_notes("0.9.0", "nightly");
        EXPECT_TRUE(policy.take().empty());

        policy.service.show_release_notes("0.9.0", "stable");
        const auto wrong_version = with_notes(signed_build(key, "0.8.0", "stable", true), "- another release");
        const auto rejected = serve(policy, policy.take(), wrong_version);
        EXPECT_TRUE(all<P::Download>(rejected).empty());
        EXPECT_EQ(policy.service.view(), before);

        policy.service.show_release_notes("0.9.0", "stable");
        auto untrusted = with_notes(signed_build(key, "0.9.0", "stable", true), "- untrusted release");
        untrusted.signature = wrong_version.signature;
        const auto unsigned_answer = serve(policy, policy.take(), untrusted);
        EXPECT_TRUE(all<P::Download>(unsigned_answer).empty());
        EXPECT_EQ(policy.service.view(), before);

        policy.service.show_release_notes("0.9.0", "stable");
        refuse(policy, policy.take(), "404");
        EXPECT_EQ(policy.service.view(), before);
    }

    TEST_F(UpdateServiceTest, AChannelIndexThatFailsListsNothing) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.load_releases();
        const auto fetches = all<P::Fetch>(policy.take());
        policy.service.fetched(fetches[0].request, failure("404"), now);
        EXPECT_TRUE(policy.take().empty());
        policy.service.fetched(fetches[1].request, R"(<a href="1.1.0-rc.1/">)", now);
        const auto listed = policy.take();
        ASSERT_EQ(one<P::Publish>(listed).view.releases.size(), 1u);
    }

    TEST_F(UpdateServiceTest, AllListedSignedNotesPublishProgressivelyInVersionOrder) {
        P policy(base_config(), {.track = "beta", .dismissed = {}});
        policy.service.check(CheckKind::Manual);
        const auto beta = serve(policy, policy.take(), with_notes(signed_build(key, "1.2.0"), "- offered update"));
        policy.service.fetched(one<P::Fetch>(beta).request, failure("404"), now);
        std::ignore = policy.take();
        const auto requests = load_release_list(policy,
                                                R"(<a href="1.2.0/"><a href="1.0.0/"><a href="0.9.0/">)",
                                                R"(<a href="1.3.0-rc.1/">)");
        ASSERT_EQ(all<P::Fetch>(requests).size(), 4u);
        const auto before = policy.service.view();
        EXPECT_EQ(before.releases.size(), 4u);
        EXPECT_TRUE(before.release_notes.empty());
        EXPECT_EQ(before.track, Track::Beta);

        serve(policy,
              Calls{fetch_at(requests, std::string(kStableDir) + "0.9.0/manifest.json")},
              with_notes(signed_build(key, "0.9.0", "stable", true), "- older stable"));
        ASSERT_EQ(policy.service.view().release_notes.size(), 1u);
        EXPECT_EQ(policy.service.view().release_notes[0].notes, "- older stable");
        const auto beta_answer = serve(policy,
                                       Calls{fetch_at(requests, std::string(kBetaDir) + "1.3.0-rc.1/manifest.json")},
                                       with_notes(signed_build(key, "1.3.0-rc.1", "beta", true), "- beta changes"));
        EXPECT_EQ(one<P::Publish>(beta_answer).view.release_notes.size(), 2u);
        serve(policy,
              Calls{fetch_at(requests, std::string(kStableDir) + "1.2.0/manifest.json")},
              with_notes(signed_build(key, "1.2.0", "stable", true), "- stable changes"));
        serve(policy,
              Calls{fetch_at(requests, std::string(kStableDir) + "1.0.0/manifest.json")},
              with_notes(signed_build(key, "1.0.0", "stable", true), "- installed changes"));
        auto expected = before;
        expected.release_notes = {
            {*update::Version::parse("1.3.0-rc.1"), "beta", "- beta changes"},
            {*update::Version::parse("1.2.0"), "stable", "- stable changes"},
            {*update::Version::parse("1.0.0"), "stable", "- installed changes"},
            {*update::Version::parse("0.9.0"), "stable", "- older stable"},
        };
        EXPECT_EQ(policy.service.view(), expected);

        // Asking for one version's notes refreshes that same entry.
        policy.service.show_release_notes("1.0.0", "stable");
        serve(policy, policy.take(), with_notes(signed_build(key, "1.0.0", "stable", true), "- selected installed"));
        ASSERT_EQ(policy.service.view().release_notes.size(), 4u);
        EXPECT_EQ(policy.service.view().release_notes[2].version.to_string(), "1.0.0");
        EXPECT_EQ(policy.service.view().release_notes[2].notes, "- selected installed");
    }

    TEST_F(UpdateServiceTest, HistorySkipsUntrustedMismatchedMissingAndEmptyNotesWithoutLosingVerifiedEntries) {
        P policy(base_config(), {});
        offer(policy, with_notes(signed_build(key, "1.9.0"), "- offered update"));
        const auto requests = load_release_list(
            policy,
            R"(<a href="1.9.0/"><a href="1.8.0/"><a href="1.7.0/"><a href="1.6.0/"><a href="1.5.0/"><a href="1.4.0/"><a href="1.3.0/">)");
        const auto request_for = [&requests](std::string_view version) {
            return Calls{fetch_at(requests, std::string(kStableDir) + std::string(version) + "/manifest.json")};
        };
        serve(policy, request_for("1.9.0"), with_notes(signed_build(key, "1.9.0", "stable", true), "- trusted notes"));
        const auto verified = policy.service.view();
        ASSERT_EQ(verified.release_notes.size(), 1u);

        EXPECT_TRUE(serve(policy,
                          request_for("1.8.0"),
                          with_notes(signed_build(key, "1.0.0", "stable", true), "- another version"))
                        .empty());
        EXPECT_TRUE(serve(policy,
                          request_for("1.7.0"),
                          with_notes(signed_build(key, "1.7.0", "beta", true), "- another channel"))
                        .empty());
        auto tampered = with_notes(signed_build(key, "1.6.0", "stable", true), "- tampered notes");
        tampered.signature = signed_build(key, "1.0.0").signature;
        EXPECT_TRUE(serve(policy, request_for("1.6.0"), tampered).empty());
        EXPECT_TRUE(refuse(policy, request_for("1.5.0"), "404").empty());
        const auto unsigned_build = with_notes(signed_build(key, "1.4.0", "stable", true), "- unsigned notes");
        policy.service.fetched(one<P::Fetch>(request_for("1.4.0")).request, unsigned_build.manifest, now);
        const auto signature = one<P::Fetch>(policy.take());
        policy.service.fetched(signature.request, failure("timeout"), now);
        EXPECT_TRUE(policy.take().empty());
        EXPECT_TRUE(serve(policy, request_for("1.3.0"), signed_build(key, "1.3.0", "stable", true)).empty());
        EXPECT_EQ(policy.service.view(), verified);
    }

    TEST_F(UpdateServiceTest, RepeatedHistoryLoadsIgnoreOldManifestAndSignatureResponses) {
        P policy(base_config(), {});
        offer(policy, with_notes(signed_build(key, "1.3.0"), "- offered update"));
        const auto stale = with_notes(signed_build(key, "1.1.0", "stable", true), "- superseded notes");
        const auto first = load_release_list(policy, R"(<a href="1.1.0/">)");
        const auto stale_manifest = fetch_at(first, std::string(kStableDir) + "1.1.0/manifest.json");
        const auto second = load_release_list(policy, R"(<a href="1.1.0/">)");
        policy.service.fetched(stale_manifest.request, stale.manifest, now);
        EXPECT_TRUE(policy.take().empty());
        const auto second_manifest = fetch_at(second, stale_manifest.url);
        policy.service.fetched(second_manifest.request, stale.manifest, now);
        const auto stale_signature = one<P::Fetch>(policy.take());

        const auto current = load_release_list(policy, R"(<a href="1.2.0/">)");
        const auto before = policy.service.view();
        policy.service.fetched(stale_signature.request, stale.signature, now);
        EXPECT_TRUE(policy.take().empty());
        EXPECT_EQ(policy.service.view(), before);
        serve(policy,
              Calls{fetch_at(current, std::string(kStableDir) + "1.2.0/manifest.json")},
              with_notes(signed_build(key, "1.2.0", "stable", true), "- current history"));
        ASSERT_EQ(policy.service.view().release_notes.size(), 1u);
        EXPECT_EQ(policy.service.view().release_notes[0].version.to_string(), "1.2.0");
        EXPECT_EQ(policy.service.view().release_notes[0].notes, "- current history");
    }

    TEST_F(UpdateServiceTest, HistoryLoadsDuringDownloadAndWithAStagedUpdateWithoutChangingInstallState) {
        P policy(base_config(), {});
        const auto build = with_notes(signed_build(key, "1.1.0"), "- offered update");
        offer(policy, build);
        policy.service.download(now);
        const auto download = one<P::Download>(policy.take());
        const auto archive = std::string_view(build.archive);
        const auto first_size = archive.size() / 2;
        policy.service.download_data(download.request, test_support::bytes_of(archive.substr(0, first_size)), now);
        std::ignore = policy.take();
        const auto downloading = policy.service.view();
        const auto requests = load_release_list(policy, R"(<a href="1.0.0/">)");
        const auto historical = with_notes(signed_build(key, "1.0.0", "stable", true), "- installed notes");
        const auto published =
            serve(policy, Calls{fetch_at(requests, std::string(kStableDir) + "1.0.0/manifest.json")}, historical);
        EXPECT_TRUE(all<P::Download>(published).empty());
        EXPECT_TRUE(all<P::Cancel>(published).empty());
        auto expected = downloading;
        expected.releases = policy.service.view().releases;
        expected.release_notes = policy.service.view().release_notes;
        EXPECT_EQ(policy.service.view(), expected);
        ASSERT_EQ(expected.release_notes.size(), 1u);

        policy.service.download_data(download.request, test_support::bytes_of(archive.substr(first_size)), now + 1s);
        std::ignore = policy.take();
        policy.service.download_finished(download.request, {});
        const auto unpack = one<P::Extract>(policy.take());
        policy.service.unpack_finished(unpack.request, {});
        std::ignore = policy.take();
        const auto staged = policy.service.view();
        ASSERT_TRUE(staged.can_apply);
        const auto refreshed = load_release_list(policy, R"(<a href="1.0.0/">)");
        EXPECT_EQ(policy.service.view(), staged);
        serve(policy,
              Calls{fetch_at(refreshed, std::string(kStableDir) + "1.0.0/manifest.json")},
              with_notes(signed_build(key, "1.0.0", "stable", true), "- refreshed installed notes"));
        expected = staged;
        expected.release_notes[0].notes = "- refreshed installed notes";
        EXPECT_EQ(policy.service.view(), expected);
        policy.service.apply();
        EXPECT_EQ(one<P::Apply>(policy.take()).staged, kRoot / ".update" / "payload");
    }

    TEST_F(UpdateServiceTest, HistorySurvivesFailedRefreshesAndPrunesRemovedReleasesAfterASuccessfulIndex) {
        P policy(base_config(), {});
        offer(policy, signed_build(key, "1.3.0"));
        const auto first = load_release_list(policy, R"(<a href="1.1.0/"><a href="1.2.0/">)");
        for (const auto& version : {"1.1.0", "1.2.0"}) {
            serve(policy,
                  Calls{fetch_at(first, std::string(kStableDir) + version + "/manifest.json")},
                  with_notes(signed_build(key, version, "stable", true), "- trusted notes"));
        }
        const auto verified = policy.service.view();
        ASSERT_EQ(verified.release_notes.size(), 2u);

        policy.service.load_releases();
        const auto unavailable = policy.take();
        policy.service.fetched(fetch_at(unavailable, std::string(kStableDir)).request, failure("timeout"), now);
        EXPECT_TRUE(policy.take().empty());
        EXPECT_EQ(policy.service.view(), verified);

        const auto repeated = load_release_list(policy, R"(<a href="1.1.0/"><a href="1.2.0/">)");
        for (const auto& fetch : all<P::Fetch>(repeated)) {
            policy.service.fetched(fetch.request, failure("404"), now);
        }
        EXPECT_TRUE(policy.take().empty());
        EXPECT_EQ(policy.service.view(), verified);

        const auto remaining = load_release_list(policy, R"(<a href="1.2.0/">)");
        ASSERT_EQ(policy.service.view().release_notes.size(), 1u);
        EXPECT_EQ(policy.service.view().release_notes[0].version.to_string(), "1.2.0");
        serve(policy,
              Calls{fetch_at(remaining, std::string(kStableDir) + "1.2.0/manifest.json")},
              signed_build(key, "1.2.0", "stable", true));
        EXPECT_TRUE(policy.service.view().release_notes.empty());
    }

} // namespace
