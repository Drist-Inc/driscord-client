#include "update/install_layout.hpp"
#include "update/platform.hpp"
#include "update/staging.hpp"

#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <string_view>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

    namespace fs = std::filesystem;
    using test_util::read_file;
    using test_util::TempDir;
    using test_util::write_file;
    namespace update = driscord::update;

    TEST(UpdateStaging, TheDownloadDirectoryIsMadeFirst) {
        TempDir temp;
        const auto part = temp / "staging/download/client.zip.part";
        ASSERT_TRUE(update::prepare_download(part, 1024).has_value());
        EXPECT_TRUE(fs::is_directory(part.parent_path()));
    }

    TEST(UpdateStaging, ADownloadDirectoryThatCannotBeMadeIsNamed) {
        TempDir temp;
        ASSERT_TRUE(write_file(temp / "staging", "a file where the directory goes"));
        const auto prepared = update::prepare_download(temp / "staging/download/client.zip.part", 1024);
        ASSERT_FALSE(prepared.has_value());
        EXPECT_EQ(prepared.error(), "cannot create " + update::display_path(temp / "staging/download"));
    }

    TEST(UpdateStaging, AFinishedDownloadTakesItsNameOverAnEarlierOne) {
        TempDir temp;
        ASSERT_TRUE(write_file(temp / "client.zip.part", "new"));
        ASSERT_TRUE(write_file(temp / "client.zip", "old"));
        ASSERT_TRUE(update::finalize_download(temp / "client.zip.part", temp / "client.zip").has_value());
        EXPECT_EQ(read_file(temp / "client.zip"), "new");
        EXPECT_FALSE(fs::exists(temp / "client.zip.part"));
    }

    TEST(UpdateStaging, ADownloadThatCannotTakeItsNameIsNamed) {
        TempDir temp;
        const auto finalized = update::finalize_download(temp / "missing.part", temp / "client.zip");
        ASSERT_FALSE(finalized.has_value());
        EXPECT_EQ(finalized.error(), "cannot finalize " + update::display_path(temp / "client.zip"));
    }

    TEST(UpdateStaging, OnlyAnAppImageIsStaged) {
        TempDir temp;
        ASSERT_TRUE(write_file(temp / "not.AppImage", "definitely not an ELF"));
        const auto refused = update::stage_image(temp / "not.AppImage");
        ASSERT_FALSE(refused.has_value());
        EXPECT_EQ(refused.error(), "downloaded file is not an AppImage");
        EXPECT_FALSE(fs::exists(temp / "not.AppImage"));

        const std::string header{'\x7f', 'E', 'L', 'F', '\x02', '\x01', '\x01', '\x00', 'A', 'I', '\x02', '\x00'};
        ASSERT_TRUE(write_file(temp / "Driscord.AppImage", header));
        ASSERT_TRUE(update::stage_image(temp / "Driscord.AppImage").has_value());
#if !defined(_WIN32)
        EXPECT_NE(fs::status(temp / "Driscord.AppImage").permissions() & fs::perms::owner_exec, fs::perms::none);
#endif
    }

    TEST(UpdateStaging, ThePayloadDirectoryStartsEmpty) {
        TempDir temp;
        ASSERT_TRUE(write_file(temp / "payload/leftover/file", "from an earlier extraction"));
        ASSERT_TRUE(update::prepare_payload(temp / "payload").has_value());
        EXPECT_TRUE(fs::is_directory(temp / "payload"));
        EXPECT_TRUE(fs::is_empty(temp / "payload"));
    }

    TEST(UpdateStaging, APayloadMustHoldTheClient) {
        TempDir temp;
        const auto empty = update::check_payload(temp / "payload");
        ASSERT_FALSE(empty.has_value());
        EXPECT_EQ(empty.error(), "extracted archive is not a client package");

        ASSERT_TRUE(write_file(temp / "payload" / fs::path(update::kClientExecutable), "client"));
        EXPECT_TRUE(update::check_payload(temp / "payload").has_value());
    }

    TEST(UpdateStaging, AnInstallDirectoryIsWritableOnlyIfAFileCanBeMadeThere) {
        TempDir temp;
        EXPECT_TRUE(update::can_write_in(temp.path()));
        EXPECT_TRUE(fs::is_empty(temp.path()));
        EXPECT_FALSE(update::can_write_in(temp / "missing"));
        ASSERT_TRUE(write_file(temp / "file", "not a directory"));
        EXPECT_FALSE(update::can_write_in(temp / "file"));

#if !defined(_WIN32)
        const auto locked = temp / "locked";
        fs::create_directories(locked);
        fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
        const bool honoured = !update::can_write_in(locked);
        fs::permissions(locked, fs::perms::owner_all, fs::perm_options::replace);
        if (::geteuid() != 0) {
            EXPECT_TRUE(honoured);
        }
#endif
    }

} // namespace
