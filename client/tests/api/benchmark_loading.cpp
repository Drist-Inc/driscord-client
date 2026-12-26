#include "api/gen/schemas.hpp"
#include "api/gen_support.hpp"
#include "support/api_fixtures.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {
    using Clock = std::chrono::steady_clock;

    template<class T>
    bool measure(const char* label, const T& fixture, std::size_t expected, int iterations) {
        const driscord::api::Reply reply{.status = 200, .body = driscord::api::write(fixture)};
        for (int i = 0; i < 10; ++i)
            if (!driscord::api::read<T>(reply))
                return false;

        std::vector<double> samples;
        for (int sample = 0; sample < 7; ++sample) {
            const auto start = Clock::now();
            for (int i = 0; i < iterations; ++i) {
                auto decoded = driscord::api::read<T>(reply);
                if (!decoded)
                    return false;
                if constexpr (requires { decoded->members; }) {
                    if (decoded->members.size() != expected)
                        return false;
                } else if (decoded->size() != expected) {
                    return false;
                }
            }
            samples.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count() / iterations);
        }
        std::sort(samples.begin(), samples.end());
        std::cout << label << ": " << reply.body.size() << " bytes, " << iterations
                  << " iterations/sample, 7 samples, median " << samples[3] << " us/decode, range " << samples.front()
                  << ".." << samples.back() << " us\n";
        return true;
    }
} // namespace

int main(int argc, char** argv) {
    const int iterations = argc > 1 ? std::max(1, std::atoi(argv[1])) : 500;
    std::vector<handlers::User> users;
    for (int i = 0; i < 1000; ++i) users.push_back(test_support::user(i + 1, "member-" + std::to_string(i + 1)));
    const auto server = test_support::server(1,
                                             "Large server",
                                             handlers::Role::Member,
                                             {test_support::channel(10, "General")},
                                             std::move(users));
    std::vector<handlers::Message> messages;
    for (int i = 0; i < 200; ++i)
        messages.push_back(test_support::channel_message(i + 1, i % 1000 + 1, std::string(256, 'x')));
    return measure("server/1000 members", server, 1000, iterations) &&
                   measure("history/200 messages", messages, 200, iterations)
               ? 0
               : 1;
}
