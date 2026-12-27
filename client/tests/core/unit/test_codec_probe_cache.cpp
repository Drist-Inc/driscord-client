#include "media/video/codecs/codec_probe_cache.hpp"
#include "media/video/codecs/hardware_encoding.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#if defined(_WIN32)
#include <stdlib.h>
#endif

namespace {

    using namespace driscord::media;
    using namespace driscord::media::detail;

    void set_env_var(const char* name, const char* value) {
#if defined(_WIN32)
        _putenv_s(name, value ? value : "");
#else
        if (value)
            setenv(name, value, 1);
        else
            unsetenv(name);
#endif
    }

    struct ScopedEnvVar {
        std::string name;
        std::optional<std::string> previous;

        ScopedEnvVar(std::string key, const char* value)
            : name(std::move(key)) {
            if (const char* old = std::getenv(name.c_str()))
                previous = old;
            set_env_var(name.c_str(), value);
        }

        ~ScopedEnvVar() { set_env_var(name.c_str(), previous ? previous->c_str() : nullptr); }
    };

    class TempDir {
    public:
        TempDir() {
            static std::atomic<uint64_t> counter{0};
            const auto unique = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                                std::to_string(++counter);
            path_ = std::filesystem::temp_directory_path() / ("driscord-codec-probe-test-" + unique);
            std::filesystem::create_directories(path_);
        }

        ~TempDir() {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }

        [[nodiscard]] const std::filesystem::path& path() const { return path_; }

    private:
        std::filesystem::path path_;
    };

    int count_lines(const std::filesystem::path& file) {
        std::ifstream in(file);
        int lines = 0;
        std::string line;
        while (std::getline(in, line)) ++lines;
        return lines;
    }

    std::filesystem::path mock_helper_path() { return std::filesystem::path(DRISCORD_CODEC_PROBE_MOCK_BIN); }

    std::filesystem::path real_helper_path() { return std::filesystem::path(DRISCORD_CODEC_PROBE_TEST_BIN); }

    TEST(CodecProbeCacheTest, MissThenDiskAndMemoryHit) {
        TempDir dir;
        const auto cache_file = dir.path() / "cache.json";
        const auto counter_file = dir.path() / "count.txt";
        ScopedEnvVar env_mode("DRISCORD_MOCK_PROBE_MODE", "ok");
        ScopedEnvVar env_counter("DRISCORD_MOCK_PROBE_COUNTER_FILE", counter_file.string().c_str());

        CodecProbeConfig cfg;
        cfg.helper_path = mock_helper_path();
        cfg.cache_file = cache_file;
        cfg.environment_fingerprint = [] { return std::string("test-env-v1"); };

        {
            CodecProbeCache cache(cfg);
            const auto enc = cache.probe_encoders(true, 0);
            ASSERT_EQ(enc.status, CodecProbeStatus::Ok);
            EXPECT_FALSE(enc.from_cache);
            ASSERT_EQ(enc.encoders.size(), 3U);
            EXPECT_EQ(enc.encoders[2].id, "vaapi:/dev/dri/renderD128");
            EXPECT_EQ(count_lines(counter_file), 1);

            // Second call for decode support on same (h264, luid) hits in-memory cache.
            const auto dec = cache.probe_decode_support(0, true);
            ASSERT_EQ(dec.status, CodecProbeStatus::Ok);
            EXPECT_TRUE(dec.from_cache);
            EXPECT_TRUE(dec.support.av1);
            EXPECT_TRUE(dec.support.h264);
            EXPECT_EQ(count_lines(counter_file), 1);
        }

        // Fresh instance reads the on-disk cache without spawning the helper.
        {
            CodecProbeCache warm_cache(cfg);
            const auto enc = warm_cache.probe_encoders(true, 0);
            ASSERT_EQ(enc.status, CodecProbeStatus::Ok);
            EXPECT_TRUE(enc.from_cache);
            ASSERT_EQ(enc.encoders.size(), 3U);
            EXPECT_EQ(count_lines(counter_file), 1);
        }
    }

    TEST(CodecProbeCacheTest, InvalidatesWhenEnvironmentOrBinaryChanges) {
        TempDir dir;
        const auto cache_file = dir.path() / "cache.json";
        const auto counter_file = dir.path() / "count.txt";
        const auto helper_copy = dir.path() / mock_helper_path().filename();
        std::filesystem::copy_file(mock_helper_path(), helper_copy);
        ScopedEnvVar env_mode("DRISCORD_MOCK_PROBE_MODE", "ok");
        ScopedEnvVar env_counter("DRISCORD_MOCK_PROBE_COUNTER_FILE", counter_file.string().c_str());

        std::string env_fp = "driver-1.0";
        CodecProbeConfig cfg;
        cfg.helper_path = helper_copy;
        cfg.cache_file = cache_file;
        cfg.environment_fingerprint = [&env_fp] { return env_fp; };

        {
            CodecProbeCache cache(cfg);
            const auto first = cache.probe_encoders(true, 0);
            ASSERT_EQ(first.status, CodecProbeStatus::Ok);
            EXPECT_FALSE(first.from_cache);
            EXPECT_EQ(count_lines(counter_file), 1);
        }

        // Environment fingerprint change invalidates cache.
        env_fp = "driver-2.0";
        {
            CodecProbeCache cache(cfg);
            const auto second = cache.probe_encoders(true, 0);
            ASSERT_EQ(second.status, CodecProbeStatus::Ok);
            EXPECT_FALSE(second.from_cache);
            EXPECT_EQ(count_lines(counter_file), 2);
        }

        // Helper binary mtime change invalidates cache.
        const auto new_mtime = std::filesystem::last_write_time(helper_copy) + std::chrono::seconds(10);
        std::filesystem::last_write_time(helper_copy, new_mtime);
        {
            CodecProbeCache cache(cfg);
            const auto third = cache.probe_encoders(true, 0);
            ASSERT_EQ(third.status, CodecProbeStatus::Ok);
            EXPECT_FALSE(third.from_cache);
            EXPECT_EQ(count_lines(counter_file), 3);
        }
    }

    TEST(CodecProbeCacheTest, RecoversFromCorruptedCacheJson) {
        TempDir dir;
        const auto cache_file = dir.path() / "cache.json";
        const auto counter_file = dir.path() / "count.txt";
        {
            std::ofstream out(cache_file, std::ios::binary);
            out << "{this is totally corrupted json!!!";
        }
        ScopedEnvVar env_mode("DRISCORD_MOCK_PROBE_MODE", "ok");
        ScopedEnvVar env_counter("DRISCORD_MOCK_PROBE_COUNTER_FILE", counter_file.string().c_str());

        CodecProbeConfig cfg;
        cfg.helper_path = mock_helper_path();
        cfg.cache_file = cache_file;
        cfg.environment_fingerprint = [] { return std::string("corrupt-test"); };

        {
            CodecProbeCache cache(cfg);
            const auto result = cache.probe_encoders(true, 0);
            ASSERT_EQ(result.status, CodecProbeStatus::Ok);
            EXPECT_FALSE(result.from_cache);
            EXPECT_EQ(count_lines(counter_file), 1);
        }

        // Cache file was atomically replaced with valid JSON.
        {
            CodecProbeCache warm(cfg);
            const auto result = warm.probe_encoders(true, 0);
            ASSERT_EQ(result.status, CodecProbeStatus::Ok);
            EXPECT_TRUE(result.from_cache);
            EXPECT_EQ(count_lines(counter_file), 1);
        }
    }

    TEST(CodecProbeCacheTest, IsolatesHelperSegfaultAndNegativeCachesWithTtl) {
        TempDir dir;
        const auto cache_file = dir.path() / "cache.json";
        const auto counter_file = dir.path() / "count.txt";
        ScopedEnvVar env_mode("DRISCORD_MOCK_PROBE_MODE", "segfault");
        ScopedEnvVar env_counter("DRISCORD_MOCK_PROBE_COUNTER_FILE", counter_file.string().c_str());

        int64_t now_ms = 1'000'000;
        CodecProbeConfig cfg;
        cfg.helper_path = mock_helper_path();
        cfg.cache_file = cache_file;
        cfg.negative_ttl = std::chrono::seconds(60);
        cfg.environment_fingerprint = [] { return std::string("crash-test"); };
        cfg.now_epoch_ms = [&now_ms] { return now_ms; };

        {
            CodecProbeCache cache(cfg);
            const auto first = cache.probe_encoders(true, 0);
            EXPECT_EQ(first.status, CodecProbeStatus::IsolatedFailure);
            EXPECT_FALSE(first.from_cache);
            EXPECT_FALSE(first.error.empty());
            EXPECT_EQ(count_lines(counter_file), 1);

            // Within negative TTL: cached failure without re-spawning crashing helper.
            now_ms += 30'000;
            const auto second = cache.probe_decode_support(0, true);
            EXPECT_EQ(second.status, CodecProbeStatus::IsolatedFailure);
            EXPECT_TRUE(second.from_cache);
            EXPECT_EQ(second.support, DecodeSupport{});
            EXPECT_EQ(count_lines(counter_file), 1);
        }

        // After TTL expires and driver is fixed, probe succeeds.
        set_env_var("DRISCORD_MOCK_PROBE_MODE", "ok");
        now_ms += 60'000;
        {
            CodecProbeCache cache(cfg);
            const auto recovered = cache.probe_encoders(true, 0);
            ASSERT_EQ(recovered.status, CodecProbeStatus::Ok);
            EXPECT_FALSE(recovered.from_cache);
            EXPECT_EQ(count_lines(counter_file), 2);
        }
    }

    TEST(CodecProbeCacheTest, IsolatesNonZeroExitAndInvalidJson) {
        TempDir dir;
        const auto counter_file = dir.path() / "count.txt";
        ScopedEnvVar env_counter("DRISCORD_MOCK_PROBE_COUNTER_FILE", counter_file.string().c_str());

        for (const char* mode : {"exit1", "bad_json", "wrong_schema"}) {
            ScopedEnvVar env_mode("DRISCORD_MOCK_PROBE_MODE", mode);
            CodecProbeConfig cfg;
            cfg.helper_path = mock_helper_path();
            cfg.cache_file = dir.path() / (std::string("cache-") + mode + ".json");
            cfg.environment_fingerprint = [mode] { return std::string(mode); };

            CodecProbeCache cache(cfg);
            const auto result = cache.probe_encoders(true, 0);
            EXPECT_EQ(result.status, CodecProbeStatus::IsolatedFailure) << "mode=" << mode;
            EXPECT_FALSE(result.error.empty()) << "mode=" << mode;
        }
    }

    TEST(CodecProbeCacheTest, KillsHungHelperOnTimeout) {
        TempDir dir;
        const auto cache_file = dir.path() / "cache.json";
        ScopedEnvVar env_mode("DRISCORD_MOCK_PROBE_MODE", "hang");

        CodecProbeConfig cfg;
        cfg.helper_path = mock_helper_path();
        cfg.cache_file = cache_file;
        cfg.timeout = std::chrono::milliseconds(250);
        cfg.environment_fingerprint = [] { return std::string("timeout-test"); };

        CodecProbeCache cache(cfg);
        const auto start = std::chrono::steady_clock::now();
        const auto result = cache.probe_encoders(true, 0);
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);

        EXPECT_EQ(result.status, CodecProbeStatus::IsolatedFailure);
        EXPECT_NE(result.error.find("timed out"), std::string::npos) << result.error;
        EXPECT_LT(elapsed.count(), 4000) << "Hung helper should be killed promptly";
    }

    TEST(CodecProbeCacheTest, MissingHelperFallsBackToInProcessDiscovery) {
        TempDir dir;
        CodecProbeConfig cfg;
        cfg.helper_path = dir.path() / "does-not-exist-helper";
        cfg.cache_file = dir.path() / "cache.json";

        auto probe_cache = std::make_shared<CodecProbeCache>(cfg);
        int decode_calls = 0;
        auto hardware = std::make_shared<HardwareEncoding>(
            []() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                return std::unexpected("mock nvenc unavailable");
            },
            true,
            [&decode_calls](int64_t) {
                ++decode_calls;
                return DecodeSupport{.av1 = false, .h264 = true};
            },
            probe_cache);
        hardware->set_encoder("auto");

        const auto support = hardware->decode_support();
        EXPECT_EQ(decode_calls, 1);
        EXPECT_EQ(support, (DecodeSupport{.av1 = false, .h264 = true}));
    }

    TEST(CodecProbeCacheTest, HardwareEncodingFallsBackToSoftwareWhenHelperCrashes) {
        TempDir dir;
        ScopedEnvVar env_mode("DRISCORD_MOCK_PROBE_MODE", "segfault");

        CodecProbeConfig cfg;
        cfg.helper_path = mock_helper_path();
        cfg.cache_file = dir.path() / "cache.json";
        cfg.environment_fingerprint = [] { return std::string("hw-enc-crash"); };

        auto probe_cache = std::make_shared<CodecProbeCache>(cfg);
        int in_process_encoder_calls = 0;
        int in_process_decode_calls = 0;
        auto hardware = std::make_shared<HardwareEncoding>(
            [&in_process_encoder_calls]() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                ++in_process_encoder_calls;
                return std::unexpected("should not be called");
            },
            true,
            [&in_process_decode_calls](int64_t) {
                ++in_process_decode_calls;
                return DecodeSupport{.av1 = true, .h264 = true};
            },
            probe_cache);
        hardware->set_encoder("auto");

        const auto encoders = hardware->available_encoders();
        ASSERT_FALSE(encoders.empty());
        EXPECT_EQ(hardware->decode_support(), DecodeSupport{});
        EXPECT_EQ(hardware->device(), std::nullopt);
        EXPECT_EQ(in_process_encoder_calls, 0);
        EXPECT_EQ(in_process_decode_calls, 0);
    }

    TEST(CodecProbeCacheTest, RealCodecProbeBinaryEndToEndAndWarmCache) {
        ASSERT_TRUE(std::filesystem::is_regular_file(real_helper_path()))
            << "Missing real helper binary at " << real_helper_path();

        TempDir dir;
        CodecProbeConfig cfg;
        cfg.helper_path = real_helper_path();
        cfg.cache_file = dir.path() / "real-cache.json";

        CodecProbeEncodersResult cold_enc;
        CodecProbeDecodeResult cold_dec;
        std::chrono::microseconds cold_us{0};
        {
            CodecProbeCache cold(cfg);
            const auto t0 = std::chrono::steady_clock::now();
            cold_enc = cold.probe_encoders(true, 0);
            cold_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0);
            ASSERT_EQ(cold_enc.status, CodecProbeStatus::Ok) << cold_enc.error;
            EXPECT_FALSE(cold_enc.from_cache);
            ASSERT_FALSE(cold_enc.encoders.empty());
            EXPECT_TRUE(std::ranges::any_of(cold_enc.encoders,
                                            [](const VideoEncoderInfo& info) { return info.id == "software"; }));
            cold_dec = cold.probe_decode_support(0, true);
            ASSERT_EQ(cold_dec.status, CodecProbeStatus::Ok);
            EXPECT_TRUE(cold_dec.from_cache);
        }

        std::chrono::microseconds warm_disk_us{0};
        std::chrono::microseconds warm_mem_us{0};
        {
            CodecProbeCache warm(cfg);
            const auto t0 = std::chrono::steady_clock::now();
            const auto warm_enc = warm.probe_encoders(true, 0);
            warm_disk_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0);
            ASSERT_EQ(warm_enc.status, CodecProbeStatus::Ok) << warm_enc.error;
            EXPECT_TRUE(warm_enc.from_cache);
            ASSERT_EQ(warm_enc.encoders.size(), cold_enc.encoders.size());
            for (size_t i = 0; i < warm_enc.encoders.size(); ++i) {
                EXPECT_EQ(warm_enc.encoders[i].id, cold_enc.encoders[i].id);
                EXPECT_EQ(warm_enc.encoders[i].available, cold_enc.encoders[i].available);
            }
            const auto t1 = std::chrono::steady_clock::now();
            const auto warm_dec = warm.probe_decode_support(0, true);
            warm_mem_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t1);
            ASSERT_EQ(warm_dec.status, CodecProbeStatus::Ok);
            EXPECT_TRUE(warm_dec.from_cache);
            EXPECT_EQ(warm_dec.support, cold_dec.support);
        }
        std::cout << "[BENCH] Real driscord_codec_probe: cold=" << (cold_us.count() / 1000.0)
                  << " ms, warm_disk=" << (warm_disk_us.count() / 1000.0)
                  << " ms, warm_mem=" << (warm_mem_us.count() / 1000.0) << " ms\n";
    }

} // namespace
