#include "utils/timestamp.hpp"

#include <cstdint>

namespace utils {

    std::optional<std::chrono::system_clock::time_point> parse_rfc3339(std::string_view text) {
        using namespace std::chrono;
        if (text.size() < 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' ||
            text[16] != ':') {
            return std::nullopt;
        }
        const auto number = [text](std::size_t at, std::size_t count) -> int {
            int value = 0;
            for (std::size_t i = at; i < at + count; ++i) {
                if (text[i] < '0' || text[i] > '9') {
                    return -1;
                }
                value = value * 10 + text[i] - '0';
            }
            return value;
        };
        const auto y = number(0, 4), m = number(5, 2), d = number(8, 2);
        const auto h = number(11, 2), min = number(14, 2), sec = number(17, 2);
        const year_month_day date{year{y}, month{static_cast<unsigned>(m)}, day{static_cast<unsigned>(d)}};
        if (y < 1 || !date.ok() || h < 0 || h > 23 || min < 0 || min > 59 || sec < 0 || sec > 59) {
            return std::nullopt;
        }

        std::size_t at = 19;
        nanoseconds fraction{};
        if (text[at] == '.') {
            const auto start = ++at;
            int digits = 0;
            std::int64_t value = 0;
            while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
                if (++digits > 9) {
                    return std::nullopt;
                }
                value = value * 10 + text[at++] - '0';
            }
            if (at == start) {
                return std::nullopt;
            }
            for (; digits < 9; ++digits) {
                value *= 10;
            }
            fraction = nanoseconds{value};
        }

        seconds offset{};
        if (at + 1 == text.size() && text[at] == 'Z') {
            ++at;
        } else if (at + 6 == text.size() && (text[at] == '+' || text[at] == '-') && text[at + 3] == ':') {
            const auto oh = number(at + 1, 2), om = number(at + 4, 2);
            if (oh < 0 || oh > 23 || om < 0 || om > 59) {
                return std::nullopt;
            }
            offset = duration_cast<seconds>(hours{oh} + minutes{om}) * (text[at] == '+' ? 1 : -1);
            at += 6;
        } else {
            return std::nullopt;
        }

        const auto whole = sys_days{date} + hours{h} + minutes{min} + seconds{sec} - offset;
        using Clock = system_clock;
        if (at != text.size() || whole <= floor<seconds>(Clock::time_point::min()) ||
            whole >= floor<seconds>(Clock::time_point::max())) {
            return std::nullopt;
        }
        return time_point_cast<Clock::duration>(whole) + duration_cast<Clock::duration>(fraction);
    }

} // namespace utils
