#pragma once

#include "media/types.hpp"
#include <jni.h>
#include <optional>
#include <string_view>
#include <vector>

#include <expected>
#include <string>

namespace driscord::media {

    [[nodiscard]] std::vector<AudioDeviceInfo> list_android_audio_devices(bool recording);
    [[nodiscard]] std::optional<std::string> select_android_audio_device(bool recording, std::string_view id);

    [[nodiscard]] std::expected<void, std::string>
    initialize_android_audio(JavaVM* vm, JNIEnv* env, jobject application_context);

} // namespace driscord::media
