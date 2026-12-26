#pragma once

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <system_error>

namespace test_util {

    class TempDir {
    public:
        TempDir() {
            static std::atomic<int> counter{0};
            path_ = std::filesystem::temp_directory_path() /
                    ("driscord_test_" + std::to_string(std::random_device{}()) + "_" + std::to_string(counter++));
            std::filesystem::create_directories(path_);
        }
        ~TempDir() {
            std::error_code error;
            std::filesystem::remove_all(path_, error);
        }
        TempDir(const TempDir&) = delete;
        TempDir& operator=(const TempDir&) = delete;

        const std::filesystem::path& path() const { return path_; }
        std::filesystem::path operator/(std::string_view relative) const {
            return path_ / std::filesystem::path(relative);
        }

    private:
        std::filesystem::path path_;
    };

    inline bool write_file(const std::filesystem::path& path, std::string_view content) {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
        return file.good();
    }

    inline std::string read_file(const std::filesystem::path& path) {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

} // namespace test_util
