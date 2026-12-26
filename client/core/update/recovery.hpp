#pragma once

#include "update/install_layout.hpp"
#include "update/install_swap.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace driscord::update {

    inline constexpr std::chrono::seconds kUpdateTrial{60};

    enum class Pending
    {
        Swapping,
        Installed,
    };

    struct PendingUpdate {
        Pending state = Pending::Swapping;
        std::vector<std::int64_t> processes;

        bool operator==(const PendingUpdate&) const = default;
    };

    [[nodiscard]] std::optional<PendingUpdate> read_pending(const std::filesystem::path& root_dir);
    [[nodiscard]] bool write_pending(const std::filesystem::path& root_dir, const PendingUpdate& pending);
    void clear_pending(const std::filesystem::path& root_dir);

    [[nodiscard]] std::int64_t current_process();
    [[nodiscard]] bool process_alive(std::int64_t process);

    [[nodiscard]] SwapResult roll_back(const InstallLayout& layout);

    enum class Launch
    {
        Settled,
        OnTrial,
        RolledBack,
    };

    [[nodiscard]] Launch begin_launch(const InstallLayout& layout, bool (*alive)(std::int64_t) = process_alive);
    void end_trial(const InstallLayout& layout);

} // namespace driscord::update
