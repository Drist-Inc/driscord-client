#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace driscord::update {

    inline constexpr std::size_t kBlake2b512Bytes = 64;

    [[nodiscard]] std::array<std::uint8_t, kBlake2b512Bytes> blake2b_512(std::span<const std::uint8_t> bytes);

    class Sha256 {
    public:
        Sha256();
        ~Sha256();
        Sha256(Sha256&& other) noexcept;
        Sha256& operator=(Sha256&& other) noexcept;
        Sha256(const Sha256&) = delete;
        Sha256& operator=(const Sha256&) = delete;

        void update(std::span<const std::uint8_t> bytes);
        [[nodiscard]] std::string hex_digest();

    private:
        struct State;
        std::unique_ptr<State> state_;
    };

    [[nodiscard]] std::string to_hex(std::span<const std::uint8_t> bytes);

} // namespace driscord::update
