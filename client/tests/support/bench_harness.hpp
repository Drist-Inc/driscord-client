#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string_view>
#include <vector>

#if defined(__GLIBC__)
extern "C" {
void* __libc_malloc(size_t size);
void* __libc_calloc(size_t nmemb, size_t size);
void* __libc_realloc(void* ptr, size_t size);
void* __libc_memalign(size_t alignment, size_t size);
void __libc_free(void* ptr);
}

namespace driscord_bench {
    inline std::atomic<bool> g_track_allocs{false};
    inline std::atomic<uint64_t> g_alloc_count{0};
    inline std::atomic<uint64_t> g_alloc_bytes{0};

    inline void record_alloc(size_t bytes) noexcept {
        if (g_track_allocs.load(std::memory_order_relaxed)) {
            g_alloc_count.fetch_add(1, std::memory_order_relaxed);
            g_alloc_bytes.fetch_add(bytes, std::memory_order_relaxed);
        }
    }
} // namespace driscord_bench

#define DRISCORD_BENCH_INSTALL_MALLOC_HOOKS()                                                                          \
    extern "C" {                                                                                                       \
    __attribute__((visibility("default"))) void* malloc(size_t size) {                                                 \
        driscord_bench::record_alloc(size);                                                                            \
        return __libc_malloc(size);                                                                                    \
    }                                                                                                                  \
    __attribute__((visibility("default"))) void* calloc(size_t nmemb, size_t size) {                                   \
        driscord_bench::record_alloc(nmemb * size);                                                                    \
        return __libc_calloc(nmemb, size);                                                                             \
    }                                                                                                                  \
    __attribute__((visibility("default"))) void* realloc(void* ptr, size_t size) {                                     \
        driscord_bench::record_alloc(size);                                                                            \
        return __libc_realloc(ptr, size);                                                                              \
    }                                                                                                                  \
    __attribute__((visibility("default"))) int posix_memalign(void** memptr, size_t alignment, size_t size) {          \
        driscord_bench::record_alloc(size);                                                                            \
        void* p = __libc_memalign(alignment, size);                                                                    \
        if (!p)                                                                                                        \
            return 12;                                                                                                 \
        *memptr = p;                                                                                                   \
        return 0;                                                                                                      \
    }                                                                                                                  \
    __attribute__((visibility("default"))) void* aligned_alloc(size_t alignment, size_t size) {                        \
        driscord_bench::record_alloc(size);                                                                            \
        return __libc_memalign(alignment, size);                                                                       \
    }                                                                                                                  \
    __attribute__((visibility("default"))) void* memalign(size_t alignment, size_t size) {                             \
        driscord_bench::record_alloc(size);                                                                            \
        return __libc_memalign(alignment, size);                                                                       \
    }                                                                                                                  \
    __attribute__((visibility("default"))) void free(void* ptr) { __libc_free(ptr); }                                  \
    }
#else
namespace driscord_bench {
    inline std::atomic<bool> g_track_allocs{false};
    inline std::atomic<uint64_t> g_alloc_count{0};
    inline std::atomic<uint64_t> g_alloc_bytes{0};
} // namespace driscord_bench
#define DRISCORD_BENCH_INSTALL_MALLOC_HOOKS()
#endif

namespace driscord_bench {

    using Clock = std::chrono::steady_clock;

    inline double process_cpu_us() noexcept {
#if defined(CLOCK_PROCESS_CPUTIME_ID)
        struct timespec ts{};
        if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) == 0) {
            return static_cast<double>(ts.tv_sec) * 1e6 + static_cast<double>(ts.tv_nsec) * 1e-3;
        }
#endif
        return 0.0;
    }

    struct BenchResult {
        double wall_median_us = 0.0;
        double wall_p95_us = 0.0;
        double wall_min_us = 0.0;
        double wall_max_us = 0.0;
        double cpu_median_us = 0.0;
        double allocs_per_iter = 0.0;
        double bytes_per_iter = 0.0;
    };

    inline double percentile(std::vector<double> v, double p) {
        if (v.empty())
            return 0.0;
        std::ranges::sort(v);
        const auto idx = static_cast<size_t>(std::ceil(p * static_cast<double>(v.size()))) - 1;
        return v[std::min(idx, v.size() - 1)];
    }

    template<typename Fn>
    BenchResult run(int warmup, int iters, int rounds, Fn&& fn) {
        for (int i = 0; i < warmup; ++i) fn(i);

        std::vector<double> wall_rounds;
        std::vector<double> cpu_rounds;
        std::vector<double> iter_samples;
        wall_rounds.reserve(static_cast<size_t>(rounds));
        cpu_rounds.reserve(static_cast<size_t>(rounds));
        iter_samples.reserve(static_cast<size_t>(rounds * iters));

        uint64_t total_allocs = 0;
        uint64_t total_bytes = 0;

        for (int r = 0; r < rounds; ++r) {
            g_alloc_count.store(0, std::memory_order_relaxed);
            g_alloc_bytes.store(0, std::memory_order_relaxed);
            g_track_allocs.store(true, std::memory_order_release);

            const double cpu0 = process_cpu_us();
            const auto t0 = Clock::now();
            for (int i = 0; i < iters; ++i) {
                const auto it0 = Clock::now();
                fn(warmup + r * iters + i);
                const auto it1 = Clock::now();
                iter_samples.push_back(std::chrono::duration<double, std::micro>(it1 - it0).count());
            }
            const auto t1 = Clock::now();
            const double cpu1 = process_cpu_us();

            g_track_allocs.store(false, std::memory_order_release);
            total_allocs += g_alloc_count.load(std::memory_order_relaxed);
            total_bytes += g_alloc_bytes.load(std::memory_order_relaxed);

            wall_rounds.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count() /
                                  static_cast<double>(iters));
            cpu_rounds.push_back((cpu1 - cpu0) / static_cast<double>(iters));
        }

        std::ranges::sort(wall_rounds);
        std::ranges::sort(cpu_rounds);
        const size_t mid = wall_rounds.size() / 2;
        const double denom = static_cast<double>(rounds) * static_cast<double>(iters);
        return BenchResult{
            .wall_median_us = wall_rounds[mid],
            .wall_p95_us = percentile(iter_samples, 0.95),
            .wall_min_us = wall_rounds.front(),
            .wall_max_us = wall_rounds.back(),
            .cpu_median_us = cpu_rounds[mid],
            .allocs_per_iter = static_cast<double>(total_allocs) / denom,
            .bytes_per_iter = static_cast<double>(total_bytes) / denom,
        };
    }

    inline void print(std::string_view suite, std::string_view name, const BenchResult& r) {
        std::printf(
            "BENCH|%.*s|%.*s|wall_us=%.2f|p95_us=%.2f|min_us=%.2f|max_us=%.2f|cpu_us=%.2f|allocs=%.2f|bytes=%.0f\n",
            static_cast<int>(suite.size()),
            suite.data(),
            static_cast<int>(name.size()),
            name.data(),
            r.wall_median_us,
            r.wall_p95_us,
            r.wall_min_us,
            r.wall_max_us,
            r.cpu_median_us,
            r.allocs_per_iter,
            r.bytes_per_iter);
        std::fflush(stdout);
    }

} // namespace driscord_bench
