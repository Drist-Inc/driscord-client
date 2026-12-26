#include "update/install_layout.hpp"
#include "update/install_swap.hpp"
#include "update/platform.hpp"
#include "update/recovery.hpp"

#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {

    namespace fs = std::filesystem;
    using driscord::update::FileOps;
    using driscord::update::InstallLayout;
    using driscord::update::Rollback;
    using test_util::read_file;
    using test_util::TempDir;
    using test_util::write_file;

    bool build_install_tree(const fs::path& root, const std::string& stamp) {
        if (!write_file(root / "driscord", "launcher " + stamp) ||
            !write_file(root / "bin/driscord_client", "client " + stamp) ||
            !write_file(root / "lib/libcore.so", "core " + stamp)) {
            return false;
        }
        std::error_code error;
        fs::permissions(root / "driscord", fs::perms::owner_all, fs::perm_options::replace, error);
        return !error;
    }

    bool build_payload(const fs::path& dir, const std::string& stamp) {
        return build_install_tree(dir, stamp) && write_file(dir / "lib/plugins/extra.so", "extra " + stamp) &&
               write_file(dir / "README.txt", "readme " + stamp);
    }

    std::string generic(const fs::path& path) {
        const auto utf8 = path.generic_u8string();
        return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
    }

    FileOps failing_renames(std::vector<std::pair<std::string, std::string>> failures) {
        return {
            .rename =
                [failures](const fs::path& from, const fs::path& to) {
                    for (const auto& [from_suffix, to_part] : failures) {
                        if (generic(from).ends_with(from_suffix) && generic(to).find(to_part) != std::string::npos) {
                            return false;
                        }
                    }
                    return driscord::update::rename_file(from, to);
                },
            .retries = 0,
        };
    }

    struct SwapFixture {
        TempDir temp;
        fs::path root = temp / "install";
        fs::path payload = temp / "install/.update/payload";
        fs::path backup = temp / "install/.update/old";

        bool build() { return build_payload(root, "old") && build_payload(payload, "new"); }

        static bool tree_is(const fs::path& dir, const std::string& stamp) {
            return read_file(dir / "driscord") == "launcher " + stamp &&
                   read_file(dir / "bin/driscord_client") == "client " + stamp &&
                   read_file(dir / "lib/libcore.so") == "core " + stamp &&
                   read_file(dir / "lib/plugins/extra.so") == "extra " + stamp &&
                   read_file(dir / "README.txt") == "readme " + stamp;
        }
    };

    TEST(InstallSwap, AppliesAPayloadAndPreservesUserFiles) {
        TempDir temp;
        const auto root = temp / "install";
        ASSERT_TRUE(build_payload(root, "old"));
        ASSERT_TRUE(write_file(root / "config.json", "user settings"));
        const auto payload = temp / "install/.update/payload";
        ASSERT_TRUE(build_payload(payload, "new"));

        const auto result = driscord::update::apply_payload(root, payload, root / ".update/old");
        ASSERT_TRUE(result.has_value()) << result.error().message;

        EXPECT_EQ(read_file(root / "bin/driscord_client"), "client new");
        EXPECT_EQ(read_file(root / "lib/plugins/extra.so"), "extra new");
        EXPECT_EQ(read_file(root / "driscord"), "launcher new");
        EXPECT_EQ(read_file(root / "config.json"), "user settings");
        EXPECT_EQ(read_file(root / ".update/old/bin/driscord_client"), "client old");
        EXPECT_EQ(read_file(root / ".update/old/lib/libcore.so"), "core old");
    }

    TEST(InstallSwap, InstallsIntoARootMissingSomeEntries) {
        TempDir temp;
        const auto root = temp / "install";
        ASSERT_TRUE(write_file(root / "config.json", "user settings"));
        const auto payload = temp / "payload";
        ASSERT_TRUE(build_payload(payload, "new"));

        const auto result = driscord::update::apply_payload(root, payload, temp / "old");
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(read_file(root / "bin/driscord_client"), "client new");
    }

    TEST(InstallSwap, MoveTreeRefusesCollisions) {
        TempDir temp;
        ASSERT_TRUE(write_file(temp / "from/a.txt", "from"));
        ASSERT_TRUE(write_file(temp / "to/a.txt", "to"));

        const auto result = driscord::update::move_tree_per_file(temp / "from", temp / "to");
        EXPECT_FALSE(result.has_value());
        EXPECT_EQ(read_file(temp / "to/a.txt"), "to");
    }

    TEST(InstallSwap, CleanupRemovesTheUpdateDir) {
        TempDir temp;
        ASSERT_TRUE(write_file(temp / ".update/old/bin/driscord_client", "x"));
        ASSERT_TRUE(write_file(temp / ".update/download.part", "y"));

        driscord::update::cleanup_update_dir(temp.path());
        EXPECT_FALSE(fs::exists(temp / ".update"));
    }

    TEST(InstallSwap, DetectsAnAppImageInstall) {
        TempDir temp;
        const auto image = temp / "Driscord.AppImage";
        ASSERT_TRUE(write_file(image, "fake image"));

        const auto layout = driscord::update::detect_install_layout(temp / "mount/bin/driscord_client", image);
        EXPECT_EQ(layout.kind, InstallLayout::Kind::AppImage);
        EXPECT_TRUE(layout.portable());
        EXPECT_EQ(layout.root_dir, image.parent_path());
        EXPECT_EQ(layout.relaunch_path, image);
        EXPECT_EQ(layout.appimage_path, image);
    }

    TEST(InstallSwap, RejectsABogusAppImagePath) {
        TempDir temp;
        const auto exe = temp / "bin/driscord_client";
        EXPECT_EQ(driscord::update::detect_install_layout(exe, temp / "missing.AppImage").kind,
                  InstallLayout::Kind::None);
        EXPECT_EQ(driscord::update::detect_install_layout(exe, "relative.AppImage").kind, InstallLayout::Kind::None);
        EXPECT_EQ(driscord::update::detect_install_layout(exe, temp.path()).kind, InstallLayout::Kind::None);
    }

    TEST(InstallSwap, SwapsAnImageFileAndKeepsABackup) {
        TempDir temp;
        const auto image = temp / "Driscord.AppImage";
        const auto downloaded = temp / ".update/download/new.AppImage";
        ASSERT_TRUE(write_file(image, "old image"));
        ASSERT_TRUE(write_file(downloaded, "new image"));

        const auto result = driscord::update::apply_image_file(image, downloaded, temp / ".update/old");
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(read_file(image), "new image");
        EXPECT_EQ(read_file(temp / ".update/old/Driscord.AppImage"), "old image");
        EXPECT_NE(fs::status(image).permissions() & fs::perms::owner_exec, fs::perms::none);
        EXPECT_FALSE(fs::exists(downloaded));
    }

    TEST(InstallSwap, ImageSwapRestoresTheOriginalOnFailure) {
        TempDir temp;
        const auto image = temp / "Driscord.AppImage";
        ASSERT_TRUE(write_file(image, "old image"));

        const auto result = driscord::update::apply_image_file(image, temp / "missing.AppImage", temp / ".update/old");
        EXPECT_FALSE(result.has_value());
        EXPECT_EQ(read_file(image), "old image");
    }

    TEST(InstallSwap, BackupFailureInsideADirectoryIsRolledBack) {
        SwapFixture f;
        ASSERT_TRUE(f.build());

        const auto result =
            driscord::update::apply_payload(f.root,
                                            f.payload,
                                            f.backup,
                                            failing_renames({{"/install/lib/plugins/extra.so", "/.update/old/"}}));
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().rollback, Rollback::Restored) << result.error().message;
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "old"));
        EXPECT_TRUE(SwapFixture::tree_is(f.payload, "new"));
    }

    TEST(InstallSwap, InstallFailureInsideADirectoryIsRolledBack) {
        SwapFixture f;
        ASSERT_TRUE(f.build());

        const auto result =
            driscord::update::apply_payload(f.root,
                                            f.payload,
                                            f.backup,
                                            failing_renames({{"/payload/lib/plugins/extra.so", "/install/lib/"}}));
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().rollback, Rollback::Restored) << result.error().message;
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "old"));
        EXPECT_TRUE(SwapFixture::tree_is(f.payload, "new"));
    }

    TEST(InstallSwap, FailedRollbackIsReported) {
        SwapFixture f;
        ASSERT_TRUE(f.build());

        const auto result =
            driscord::update::apply_payload(f.root,
                                            f.payload,
                                            f.backup,
                                            failing_renames({{"/payload/lib/plugins/extra.so", "/install/lib/"},
                                                             {"/.update/old/lib/libcore.so", "/install/lib/"}}));
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().rollback, Rollback::Incomplete);
        EXPECT_NE(result.error().message.find("restoring failed"), std::string::npos) << result.error().message;
        EXPECT_EQ(read_file(f.backup / "lib/libcore.so"), "core old");
    }

    TEST(InstallSwap, ImageSwapReportsAFailedRestore) {
        TempDir temp;
        const auto image = temp / "Driscord.AppImage";
        const auto downloaded = temp / ".update/download/new.AppImage";
        ASSERT_TRUE(write_file(image, "old image"));
        ASSERT_TRUE(write_file(downloaded, "new image"));

        const auto result = driscord::update::apply_image_file(
            image,
            downloaded,
            temp / ".update/old",
            failing_renames(
                {{"/new.AppImage", "/Driscord.AppImage"}, {"/.update/old/Driscord.AppImage", "/Driscord.AppImage"}}));
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().rollback, Rollback::Incomplete);
        EXPECT_EQ(read_file(temp / ".update/old/Driscord.AppImage"), "old image");
    }

    TEST(InstallSwap, ALeftoverBackupDoesNotBlockTheNextUpdate) {
        SwapFixture f;
        ASSERT_TRUE(f.build());
        ASSERT_TRUE(build_payload(f.backup, "older"));
        ASSERT_TRUE(write_file(f.backup / "gone.dll", "dropped since"));

        const auto result = driscord::update::apply_payload(f.root, f.payload, f.backup);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "new"));
        EXPECT_TRUE(SwapFixture::tree_is(f.backup, "old"));
        EXPECT_FALSE(fs::exists(f.backup / "gone.dll"));
    }

    TEST(InstallSwap, PayloadCannotContainTheUpdateDir) {
        SwapFixture f;
        ASSERT_TRUE(f.build());
        ASSERT_TRUE(write_file(f.payload / ".update/stray", "x"));

        const auto result = driscord::update::apply_payload(f.root, f.payload, f.backup);
        EXPECT_FALSE(result.has_value());
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "old"));
    }

    TEST(InstallSwap, AnUpdateGoesWhereTheLayoutKeepsIt) {
        TempDir temp;
        const auto image = temp / "Driscord.AppImage";
        const auto downloaded = temp / ".update/download/new.AppImage";
        ASSERT_TRUE(write_file(image, "old image"));
        ASSERT_TRUE(write_file(downloaded, "new image"));
        const auto appimage = driscord::update::detect_install_layout(temp / "mount/bin/driscord_client", image);
        EXPECT_EQ(driscord::update::backup_dir(appimage), temp / ".update/old");

        const auto result = driscord::update::apply_update(appimage, downloaded);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(read_file(image), "new image");
        EXPECT_EQ(read_file(temp / ".update/old/Driscord.AppImage"), "old image");

        SwapFixture f;
        ASSERT_TRUE(f.build());
        const InstallLayout flat{
            .kind = InstallLayout::Kind::WindowsFlat,
            .root_dir = f.root,
            .relaunch_path = f.root / "driscord_client.exe",
            .appimage_path = {},
        };
        const auto applied = driscord::update::apply_update(flat, f.payload);
        ASSERT_TRUE(applied.has_value()) << applied.error().message;
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "new"));
        EXPECT_TRUE(SwapFixture::tree_is(f.backup, "old"));

        EXPECT_FALSE(driscord::update::apply_update(InstallLayout{}, f.payload).has_value());
    }

    InstallLayout flat_install(const fs::path& root) {
        return {.kind = InstallLayout::Kind::WindowsFlat,
                .root_dir = root,
                .relaunch_path = root / "driscord_client.exe",
                .appimage_path = {}};
    }

    bool dead(std::int64_t) { return false; }
    bool running(std::int64_t) { return true; }

    TEST(UpdateRecovery, AnUpdateRecordsItsSwapAndHowItEnded) {
        using driscord::update::Pending;
        using driscord::update::PendingUpdate;
        using driscord::update::read_pending;
        SwapFixture f;
        ASSERT_TRUE(f.build());
        ASSERT_TRUE(driscord::update::apply_update(flat_install(f.root), f.payload).has_value());
        EXPECT_EQ(read_pending(f.root), (PendingUpdate{.state = Pending::Installed, .processes = {}}));

        SwapFixture restored;
        ASSERT_TRUE(restored.build());
        const auto refused = driscord::update::apply_update(flat_install(restored.root),
                                                            restored.payload,
                                                            failing_renames({{"/payload/README.txt", "/install/"}}));
        ASSERT_FALSE(refused.has_value());
        EXPECT_FALSE(read_pending(restored.root).has_value());

        SwapFixture broken;
        ASSERT_TRUE(broken.build());
        const auto incomplete =
            driscord::update::apply_update(flat_install(broken.root),
                                           broken.payload,
                                           failing_renames({{"/payload/lib/plugins/extra.so", "/install/lib/"},
                                                            {"/.update/old/lib/libcore.so", "/install/lib/"}}));
        ASSERT_FALSE(incomplete.has_value());
        EXPECT_EQ(read_pending(broken.root),
                  (PendingUpdate{.state = Pending::Swapping, .processes = {driscord::update::current_process()}}));
    }

    void cut_swap_short(const SwapFixture& f) {
        ASSERT_TRUE(
            driscord::update::write_pending(f.root, {.state = driscord::update::Pending::Swapping, .processes = {42}}));
        fs::create_directories(f.backup);
        fs::rename(f.root / "README.txt", f.backup / "README.txt");
        fs::rename(f.payload / "README.txt", f.root / "README.txt");
        fs::rename(f.root / "bin", f.backup / "bin");
    }

    TEST(UpdateRecovery, ASecondUpdatePreservesAnInterruptedSwap) {
        SwapFixture f;
        ASSERT_TRUE(f.build());
        cut_swap_short(f);
        const auto marker = driscord::update::read_pending(f.root);

        const auto refused = driscord::update::apply_update(flat_install(f.root), f.payload);

        ASSERT_FALSE(refused.has_value());
        EXPECT_EQ(refused.error().rollback, Rollback::Untouched);
        EXPECT_EQ(driscord::update::read_pending(f.root), marker);
        EXPECT_EQ(read_file(f.backup / "README.txt"), "readme old");
        EXPECT_EQ(read_file(f.root / "README.txt"), "readme new");
    }

    TEST(UpdateRecovery, ASecondUpdatePreservesThePreviousVersionUntilTrialEnds) {
        SwapFixture f;
        ASSERT_TRUE(f.build());
        const auto layout = flat_install(f.root);
        ASSERT_TRUE(driscord::update::apply_update(layout, f.payload));
        ASSERT_EQ(driscord::update::begin_launch(layout, running), driscord::update::Launch::OnTrial);
        ASSERT_TRUE(build_payload(f.payload, "newer"));
        const auto marker = driscord::update::read_pending(f.root);

        const auto refused = driscord::update::apply_update(layout, f.payload);

        ASSERT_FALSE(refused.has_value());
        EXPECT_EQ(refused.error().rollback, Rollback::Untouched);
        EXPECT_EQ(driscord::update::read_pending(f.root), marker);
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "new"));
        EXPECT_TRUE(SwapFixture::tree_is(f.backup, "old"));
        EXPECT_TRUE(SwapFixture::tree_is(f.payload, "newer"));

        driscord::update::end_trial(layout);
        ASSERT_TRUE(driscord::update::apply_update(layout, f.payload));
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "newer"));
        EXPECT_TRUE(SwapFixture::tree_is(f.backup, "new"));
    }

    TEST(UpdateRecovery, ASwapCutShortIsUndoneAtTheNextStart) {
        SwapFixture f;
        ASSERT_TRUE(f.build());
        cut_swap_short(f);
        EXPECT_EQ(driscord::update::begin_launch(flat_install(f.root), dead), driscord::update::Launch::RolledBack);
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "old"));
        EXPECT_FALSE(driscord::update::read_pending(f.root).has_value());
    }

    TEST(UpdateRecovery, ASwapStillUnderWayIsLeftAlone) {
        SwapFixture f;
        ASSERT_TRUE(f.build());
        cut_swap_short(f);
        EXPECT_EQ(driscord::update::begin_launch(flat_install(f.root), running), driscord::update::Launch::Settled);
        EXPECT_EQ(read_file(f.root / "README.txt"), "readme new");
        EXPECT_FALSE(fs::exists(f.root / "bin"));
        EXPECT_EQ(driscord::update::read_pending(f.root)->state, driscord::update::Pending::Swapping);
    }

    TEST(UpdateRecovery, AnUpdateWhoseLaunchesKeepDyingGoesBack) {
        using driscord::update::Launch;
        SwapFixture f;
        ASSERT_TRUE(f.build());
        const auto layout = flat_install(f.root);
        ASSERT_TRUE(driscord::update::apply_update(layout, f.payload).has_value());

        EXPECT_EQ(driscord::update::begin_launch(layout, dead), Launch::OnTrial);
        driscord::update::cleanup_update_dir(f.root);
        EXPECT_TRUE(SwapFixture::tree_is(f.backup, "old"));
        // One launch that died is not enough: the session may simply have ended.
        EXPECT_EQ(driscord::update::begin_launch(layout, dead), Launch::OnTrial);
        EXPECT_EQ(driscord::update::begin_launch(layout, dead), Launch::RolledBack);
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "old"));
        EXPECT_EQ(driscord::update::begin_launch(layout, dead), Launch::Settled);
    }

    TEST(UpdateRecovery, LaunchesStillRunningNeverCountAsFailed) {
        using driscord::update::Launch;
        SwapFixture f;
        ASSERT_TRUE(f.build());
        const auto layout = flat_install(f.root);
        ASSERT_TRUE(driscord::update::apply_update(layout, f.payload).has_value());
        ASSERT_TRUE(driscord::update::write_pending(
            f.root,
            {.state = driscord::update::Pending::Installed, .processes = {11, 12, 13}}));

        // Two died, but one is still running and settles the update in time.
        EXPECT_EQ(driscord::update::begin_launch(layout, [](std::int64_t process) { return process == 13; }),
                  Launch::OnTrial);
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "new"));
        for (int launch = 0; launch < 3; ++launch) {
            EXPECT_EQ(driscord::update::begin_launch(layout, running), Launch::OnTrial);
        }
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "new"));
    }

    TEST(UpdateRecovery, ALaunchThatLastsKeepsTheUpdate) {
        using driscord::update::Launch;
        SwapFixture f;
        ASSERT_TRUE(f.build());
        const auto layout = flat_install(f.root);
        ASSERT_TRUE(driscord::update::apply_update(layout, f.payload).has_value());

        // The process that installed it exits cleanly before any launch of it.
        driscord::update::end_trial(layout);
        ASSERT_TRUE(driscord::update::read_pending(f.root).has_value());

        EXPECT_EQ(driscord::update::begin_launch(layout, dead), Launch::OnTrial);
        driscord::update::end_trial(layout);
        EXPECT_FALSE(driscord::update::read_pending(f.root).has_value());
        driscord::update::cleanup_update_dir(f.root);
        EXPECT_FALSE(fs::exists(f.root / ".update"));
        EXPECT_EQ(driscord::update::begin_launch(layout, dead), Launch::Settled);
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "new"));
    }

    TEST(UpdateRecovery, ANewUpdateIsNotSettledByTheLaunchThatInstalledIt) {
        SwapFixture f;
        ASSERT_TRUE(f.build());
        const auto layout = flat_install(f.root);
        ASSERT_TRUE(driscord::update::write_pending(
            f.root,
            {.state = driscord::update::Pending::Installed, .processes = {driscord::update::current_process()}}));
        driscord::update::end_trial(layout);
        ASSERT_FALSE(driscord::update::read_pending(f.root).has_value());
        ASSERT_TRUE(driscord::update::apply_update(layout, f.payload).has_value());
        driscord::update::end_trial(layout);
        EXPECT_TRUE(driscord::update::read_pending(f.root).has_value());
    }

    TEST(UpdateRecovery, AnUnreadableRecordNeverRollsBack) {
        SwapFixture f;
        ASSERT_TRUE(f.build());
        ASSERT_TRUE(write_file(f.root / ".update/pending", "installed 12 x 34\n"));
        EXPECT_FALSE(driscord::update::read_pending(f.root).has_value());
        EXPECT_EQ(driscord::update::begin_launch(flat_install(f.root), dead), driscord::update::Launch::Settled);
        EXPECT_TRUE(SwapFixture::tree_is(f.root, "old"));
    }

    TEST(UpdateRecovery, TheRunningProcessIsAlive) {
        EXPECT_TRUE(driscord::update::process_alive(driscord::update::current_process()));
    }

    TEST(UpdateRecovery, AnAppImageThatKeepsDyingGoesBack) {
        TempDir temp;
        const auto image = temp / "Driscord.AppImage";
        const auto downloaded = temp / ".update/download/new.AppImage";
        ASSERT_TRUE(write_file(image, "old image"));
        ASSERT_TRUE(write_file(downloaded, "new image"));
        const auto layout = driscord::update::detect_install_layout(temp / "mount/bin/driscord_client", image);
        ASSERT_TRUE(driscord::update::apply_update(layout, downloaded).has_value());

        EXPECT_EQ(driscord::update::begin_launch(layout, dead), driscord::update::Launch::OnTrial);
        EXPECT_EQ(driscord::update::begin_launch(layout, dead), driscord::update::Launch::OnTrial);
        EXPECT_EQ(driscord::update::begin_launch(layout, dead), driscord::update::Launch::RolledBack);
        EXPECT_EQ(read_file(image), "old image");
    }

    TEST(InstallSwap, RenameNeverReplaces) {
        TempDir temp;
        ASSERT_TRUE(write_file(temp / "a", "a"));
        ASSERT_TRUE(write_file(temp / "b", "b"));
        EXPECT_FALSE(driscord::update::rename_file(temp / "a", temp / "b"));
        EXPECT_EQ(read_file(temp / "b"), "b");
        EXPECT_FALSE(driscord::update::rename_file(temp / "missing", temp / "c"));
        EXPECT_TRUE(driscord::update::rename_file(temp / "a", temp / "c"));
        EXPECT_EQ(read_file(temp / "c"), "a");
        EXPECT_FALSE(fs::exists(temp / "a"));
    }

    TEST(InstallSwap, AnAppImageIsAnElfWithTheTypeTwoMagic) {
        TempDir temp;
        std::string image("\x7f"
                          "ELF\x02\x01\x01\x00"
                          "AI\x02\x00",
                          12);
        image.append(2048, 'x');
        ASSERT_TRUE(write_file(temp / "good.AppImage", image));
        ASSERT_TRUE(write_file(temp / "bad.AppImage", std::string("definitely not an ELF") + std::string(2048, 'x')));
        ASSERT_TRUE(write_file(temp / "short.AppImage",
                               "\x7f"
                               "ELF"));
        EXPECT_TRUE(driscord::update::is_appimage(temp / "good.AppImage"));
        EXPECT_FALSE(driscord::update::is_appimage(temp / "bad.AppImage"));
        EXPECT_FALSE(driscord::update::is_appimage(temp / "short.AppImage"));
        EXPECT_FALSE(driscord::update::is_appimage(temp / "missing.AppImage"));
    }

} // namespace
