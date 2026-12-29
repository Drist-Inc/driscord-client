#include "media/audio/devices/selection.hpp"
#include "media/audio/devices/diagnostics.hpp"
#include "media/audio/system/attenuation.hpp"

#include "api/audio/audio_device.h"
#include "api/audio/audio_device_defines.h"

#include "utils/log.hpp"
#if defined(__ANDROID__)
#include "media/audio/devices/android.hpp"
#endif

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;

    bool ensure_initialized(webrtc::AudioDeviceModule& adm) { return adm.Initialized() || adm.Init() == 0; }

#if !defined(__ANDROID__)
#if defined(WEBRTC_WIN)
    constexpr bool kDefaultIsIndexZero = false;
#else
    constexpr bool kDefaultIsIndexZero = true;
#endif
    struct EnumeratedAudioDevice {
        AudioDeviceInfo info;
        std::optional<uint16_t> index;
        size_t name_ordinal = 0;
    };

    bool uses_adm2(const webrtc::AudioDeviceModule& adm) {
        webrtc::AudioDeviceModule::AudioLayer layer{};
        return adm.ActiveAudioLayer(&layer) == 0 && layer == webrtc::AudioDeviceModule::kWindowsCoreAudio2;
    }

    std::optional<uint16_t> default_index(const webrtc::AudioDeviceModule& adm) {
        return kDefaultIsIndexZero && !uses_adm2(adm) ? std::optional<uint16_t>(0) : std::nullopt;
    }

    std::vector<EnumeratedAudioDevice> enumerate_audio_devices(webrtc::AudioDeviceModule& adm, bool recording) {
        std::vector<EnumeratedAudioDevice> result;
        const int16_t count = recording ? adm.RecordingDevices() : adm.PlayoutDevices();
        if (count <= 0) {
            return result;
        }

        result.reserve(static_cast<size_t>(count) + 1);
        const bool adm2 = uses_adm2(adm);
        const bool default_is_index_zero = kDefaultIsIndexZero && !adm2;
        if (!default_is_index_zero) {
            result.push_back({
                .info = {.id = std::string(kDefaultAudioDeviceId), .name = std::string(kDefaultAudioDeviceName)},
                .index = std::nullopt,
            });
        }
        std::unordered_map<std::string, size_t> name_ordinals;
        const int first_index = adm2 ? 2 : 0;
        for (int index = first_index; index < count + first_index; ++index) {
            std::array<char, webrtc::kAdmMaxDeviceNameSize> name{};
            std::array<char, webrtc::kAdmMaxGuidSize> guid{};
            const int error = recording
                                  ? adm.RecordingDeviceName(static_cast<uint16_t>(index), name.data(), guid.data())
                                  : adm.PlayoutDeviceName(static_cast<uint16_t>(index), name.data(), guid.data());
            if (error != 0) {
                continue;
            }

            const bool is_default = default_is_index_zero && index == 0;
            std::string display_name(name.data());
            if (display_name.empty()) {
                display_name = is_default ? "System default" : "Unnamed audio device";
            }
            if (is_default) {
                result.push_back({
                    .info =
                        {
                            .id = std::string(kDefaultAudioDeviceId),
                            .name = display_name == "System default" ? display_name
                                                                     : "System default (" + display_name + ")",
                        },
                    .index = 0,
                });
                continue;
            }

            const size_t ordinal = name_ordinals[display_name]++;
            result.push_back({
                .info =
                    {
                        .id = make_audio_device_id(guid.data(), display_name, ordinal),
                        .name = std::move(display_name),
                    },
                .index = static_cast<uint16_t>(index),
                .name_ordinal = ordinal,
            });
        }
        return result;
    }

    enum class StreamLevel
    {
        Idle,
        Initialized,
        Active,
    };

    enum class SwitchResult
    {
        Requested,
        Default,
        Unchanged,
        Failed,
    };

    SwitchResult switch_endpoint(webrtc::AudioDeviceModule& adm, bool recording, std::optional<uint16_t> index) {
        const StreamLevel level = (recording ? adm.Recording() : adm.Playing()) ? StreamLevel::Active
                                  : (recording ? adm.RecordingIsInitialized() : adm.PlayoutIsInitialized())
                                      ? StreamLevel::Initialized
                                      : StreamLevel::Idle;
        LOG_INFO() << "[audio-selection] event=switch direction=" << (recording ? "input" : "output")
                   << " index=" << (index ? std::to_string(*index) : std::string("WindowsDeviceType::kDefaultDevice"))
                   << " level=" << static_cast<int>(level);
        const auto check = [recording](std::string_view step, int32_t result) {
            LOG_INFO() << "[audio-selection] event=step direction=" << (recording ? "input" : "output")
                       << " step=" << step << " rc=" << result;
            if (result != 0)
                LOG_WARNING() << "Audio " << (recording ? "input" : "output") << " switch: " << step
                              << " failed (rc=" << result << ")";
            return result == 0;
        };
        const auto stop = [&] { return recording ? adm.StopRecording() : adm.StopPlayout(); };
        const auto select = [&](std::optional<uint16_t> device) {
            if (device)
                return recording ? adm.SetRecordingDevice(*device) : adm.SetPlayoutDevice(*device);
            constexpr auto kDefault = webrtc::AudioDeviceModule::WindowsDeviceType::kDefaultDevice;
            return recording ? adm.SetRecordingDevice(kDefault) : adm.SetPlayoutDevice(kDefault);
        };
        const auto init_endpoint = [&] { return recording ? adm.InitMicrophone() : adm.InitSpeaker(); };
        const auto restore = [&] {
            switch (level) {
                case StreamLevel::Idle:
                    return true;
                case StreamLevel::Initialized:
                    return check("init stream", recording ? adm.InitRecording() : adm.InitPlayout());
                case StreamLevel::Active:
                    return check("init stream", recording ? adm.InitRecording() : adm.InitPlayout()) &&
                           check("start stream", recording ? adm.StartRecording() : adm.StartPlayout());
            }
            LOG_ERROR() << "Audio switch: unknown stream level " << static_cast<int>(level);
            return false;
        };
        if (level != StreamLevel::Idle && !check("stop", stop()))
            return SwitchResult::Unchanged;
        const bool selected = check("select", select(index));
        if (selected && check("init endpoint", init_endpoint()) && restore())
            return SwitchResult::Requested;
        if (index == default_index(adm))
            return !selected && restore() ? SwitchResult::Unchanged : SwitchResult::Failed;
        (void) stop();
        if (check("select default", select(default_index(adm))) && check("init default endpoint", init_endpoint()) &&
            restore())
            return SwitchResult::Default;
        return SwitchResult::Failed;
    }
#endif
} // namespace

namespace driscord::media::detail {

    std::string make_audio_device_id(std::string_view guid, std::string_view name, size_t name_ordinal) {
        if (!guid.empty())
            return "guid:" + std::string(guid);
        return "name:" + std::string(name) + "#" + std::to_string(name_ordinal);
    }

    std::vector<AudioDeviceInfo> list_audio_devices(webrtc::AudioDeviceModule& adm, bool recording) {
        if (!ensure_initialized(adm)) {
            return {};
        }
#if defined(__ANDROID__)
        return list_android_audio_devices(recording);
#else
        auto enumerated = enumerate_audio_devices(adm, recording);
        std::vector<AudioDeviceInfo> result;
        result.reserve(enumerated.size());
        for (auto& device : enumerated) {
            result.push_back(std::move(device.info));
        }
        return result;
#endif
    }

    std::optional<std::string> echo_output_id(webrtc::AudioDeviceModule& adm, std::string_view id) {
#if defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
        // Core Audio and PulseAudio taps use the name and its ordinal even when playout has a stable UID.
        if (id.starts_with("guid:")) {
            for (const auto& device : enumerate_audio_devices(adm, false)) {
                if (device.info.id == id)
                    return make_audio_device_id({}, device.info.name, device.name_ordinal);
            }
            return std::nullopt;
        }
#else
        (void) adm;
#endif
        return std::string(id);
    }

    std::optional<std::string>
    select_audio_device(webrtc::AudioDeviceModule& adm, bool recording, std::string_view id) {
        if (!ensure_initialized(adm)) {
            return std::nullopt;
        }
#if defined(__ANDROID__)
        return select_android_audio_device(recording, id);
#else
        const std::string_view direction = recording ? "input" : "output";
        LOG_INFO() << "[audio-selection] event=request direction=" << direction << " desired=\"" << id << "\"";
        log_audio_endpoints(recording, id, "selection-request");
        opt_out_of_system_ducking();
        const auto devices = enumerate_audio_devices(adm, recording);
        if (devices.empty()) {
            LOG_WARNING() << "No audio " << direction << " device to select";
            return std::nullopt;
        }
        webrtc::AudioDeviceModule::AudioLayer layer{};
        const auto layer_rc = adm.ActiveAudioLayer(&layer);
        LOG_INFO() << "[audio-selection] event=enumerated direction=" << direction << " count=" << devices.size()
                   << " layer=" << static_cast<int>(layer) << " layer_rc=" << layer_rc;
        const auto selected = std::find_if(devices.begin(), devices.end(), [id](const EnumeratedAudioDevice& device) {
            return device.info.id == id;
        });
        if (selected == devices.end()) {
            if (id == kDefaultAudioDeviceId) {
                LOG_WARNING() << "Audio " << direction << " has no system default";
                return std::nullopt;
            }
            LOG_WARNING() << "[audio-selection] event=fallback direction=" << direction
                          << " reason=not-present desired=\"" << id << "\" applied=default";
            LOG_WARNING() << "Audio " << direction << " device '" << id << "' is not present; using the system default";
            return select_audio_device(adm, recording, kDefaultAudioDeviceId);
        }
        const auto result = switch_endpoint(adm, recording, selected->index);
        switch (result) {
            case SwitchResult::Requested:
                log_audio_endpoints(recording, selected->info.id, "selection-applied");
                LOG_INFO() << "[audio-selection] event=applied direction=" << direction << " desired=\"" << id
                           << "\" applied=\"" << selected->info.id << "\" name=\"" << selected->info.name << "\"";
                LOG_INFO() << "Audio " << direction << " selected: " << selected->info.name << " (" << selected->info.id
                           << ")";
                return selected->info.id;
            case SwitchResult::Default:
                log_audio_endpoints(recording, kDefaultAudioDeviceId, "selection-fallback");
                LOG_WARNING() << "[audio-selection] event=fallback direction=" << direction
                              << " reason=open-failed desired=\"" << id << "\" applied=default";
                LOG_WARNING() << "Audio " << direction << " device '" << id
                              << "' did not open; using the system default";
                return std::string(kDefaultAudioDeviceId);
            case SwitchResult::Unchanged:
            case SwitchResult::Failed:
                LOG_WARNING() << "[audio-selection] event=failed direction=" << direction << " desired=\"" << id
                              << "\" result=" << static_cast<int>(result);
                return std::nullopt;
        }
        LOG_ERROR() << "Audio " << direction << " switch: unknown result " << static_cast<int>(result);
        return std::nullopt;
#endif
    }

} // namespace driscord::media::detail
