#include "soak_runner.hpp"

#include <gtest/gtest.h>

namespace {

    TEST(LiveKitSoak, PublisherAndSubscribersForTheConfiguredDuration) {
        test_util::SoakTransport transport;
        transport.supports_tls = false;
        transport.default_report_dir = DRISCORD_SOAK_REPORT_DIR;

        const auto outcome = test_util::run_livekit_soak(transport);
        switch (outcome.status) {
            case test_util::SoakStatus::Passed:
                break;
            case test_util::SoakStatus::Skipped:
                GTEST_SKIP() << outcome.message;
            case test_util::SoakStatus::Failed:
                if (!outcome.message.empty()) {
                    ADD_FAILURE() << outcome.message;
                }
                for (const auto& failure : outcome.failures) {
                    ADD_FAILURE() << failure;
                }
                break;
        }
    }

} // namespace
