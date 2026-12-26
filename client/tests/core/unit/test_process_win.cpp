#include "media/audio/system/process_win.hpp"

#include <windows.h>

#include <gtest/gtest.h>

#include <string>

using namespace driscord::media;

namespace {

    TEST(ProcessWin, SuspendedChildClimbsToItsParent) {
        std::wstring image(MAX_PATH, L'\0');
        image.resize(GetModuleFileNameW(nullptr, image.data(), static_cast<DWORD>(image.size())));
        ASSERT_FALSE(image.empty());
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        ASSERT_TRUE(CreateProcessW(image.c_str(),
                                   nullptr,
                                   nullptr,
                                   nullptr,
                                   FALSE,
                                   CREATE_SUSPENDED,
                                   nullptr,
                                   nullptr,
                                   &startup,
                                   &child));
        const uint32_t self = GetCurrentProcessId();
        const auto ancestors = process_ancestors(child.dwProcessId);
        const uint32_t root = app_root_process(child.dwProcessId);
        const auto name = process_name(child.dwProcessId);
        const bool frame_host = application_frame_host(child.dwProcessId);
        TerminateProcess(child.hProcess, 0);
        WaitForSingleObject(child.hProcess, INFINITE);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);

        ASSERT_FALSE(ancestors.empty());
        EXPECT_EQ(ancestors.front(), self);
        EXPECT_EQ(root, app_root_process(self));
        EXPECT_EQ(name, "test_process_win");
        EXPECT_FALSE(frame_host);
    }

    TEST(ProcessWin, MissingProcessStaysItself) {
        constexpr uint32_t missing = 0xFFFFFFF0u;
        EXPECT_TRUE(process_ancestors(missing).empty());
        EXPECT_EQ(app_root_process(missing), missing);
        EXPECT_TRUE(process_name(missing).empty());
        EXPECT_FALSE(application_frame_host(missing));
    }

} // namespace
