#pragma once

#include <QTest>
#include <algorithm>
#include <initializer_list>
#include <string_view>

namespace test_support {
    struct Suite {
        std::string_view name;
        int (*run)(int, char**);
    };

    template<class Test>
    int runSuite(int argc, char** argv) {
        Test test;
        return QTest::qExec(&test, argc, argv);
    }

    inline int runSuites(int argc, char** argv, std::initializer_list<Suite> suites) {
        int selector = 0;
        for (int i = 1; i < argc; ++i) {
            if (std::string_view(argv[i]) != "--suite")
                continue;
            if (selector || i + 1 == argc) {
                qWarning("Expected one --suite <name>");
                return 1;
            }
            selector = i;
        }
        if (selector) {
            const char* name = argv[selector + 1];
            for (const auto& suite : suites) {
                if (suite.name == name) {
                    std::move(argv + selector + 2, argv + argc + 1, argv + selector);
                    return suite.run(argc - 2, argv);
                }
            }
            qWarning("Unknown test suite '%s'", name);
            return 1;
        }
        int result = 0;
        for (const auto& suite : suites) result |= suite.run(argc, argv);
        return result;
    }
} // namespace test_support
