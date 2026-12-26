#include "media/audio/devices/android.hpp"
#include "utils/log.hpp"

#include "sdk/android/native_api/jni/class_loader.h"
#include "sdk/android/src/jni/jvm.h"

#include <algorithm>
#include <atomic>

namespace {
    constexpr auto kRouting = "org/webrtc/audio/DriscordAudioRouting";
    std::atomic<JavaVM*> loaded_vm{nullptr};
    std::atomic<jobject> application_context{nullptr};

    std::unexpected<std::string> jni_failure(JNIEnv* env, const char* message) {
        if (env->ExceptionCheck())
            env->ExceptionClear();
        return std::unexpected(std::string(message));
    }
} // namespace

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    const jint version = webrtc::jni::InitGlobalJniVariables(vm);
    if (version < 0)
        return JNI_ERR;
    webrtc::InitClassLoader(webrtc::jni::GetEnv());
    loaded_vm.store(vm, std::memory_order_release);
    return version;
}

namespace driscord::media {

    std::expected<void, std::string> initialize_android_audio(JavaVM* vm, JNIEnv* env, jobject context) {
        if (!vm || !env || !context)
            return std::unexpected("Android audio requires a Java VM and application context");
        JavaVM* caller_vm = nullptr;
        if (env->GetJavaVM(&caller_vm) != JNI_OK || caller_vm != vm || loaded_vm.load(std::memory_order_acquire) != vm)
            return std::unexpected("Android WebRTC JNI was not initialized by the application loader");
        if (application_context.load(std::memory_order_acquire))
            return {};

        const jclass context_class = env->FindClass("android/content/Context");
        if (!context_class)
            return jni_failure(env, "Android context class is unavailable");
        const jmethodID get_application_context =
            env->GetMethodID(context_class, "getApplicationContext", "()Landroid/content/Context;");
        env->DeleteLocalRef(context_class);
        if (!get_application_context)
            return jni_failure(env, "Android application context method is unavailable");
        const jobject local_context = env->CallObjectMethod(context, get_application_context);
        if (env->ExceptionCheck() || !local_context) {
            if (local_context)
                env->DeleteLocalRef(local_context);
            return jni_failure(env, "Android application context is unavailable");
        }
        const jobject global_context = env->NewGlobalRef(local_context);
        env->DeleteLocalRef(local_context);
        if (!global_context)
            return jni_failure(env, "Android application context could not be retained");
        jobject expected = nullptr;
        if (!application_context.compare_exchange_strong(expected, global_context, std::memory_order_release))
            env->DeleteGlobalRef(global_context);
        return {};
    }

    std::vector<AudioDeviceInfo> list_android_audio_devices(bool recording) {
        auto* env = webrtc::jni::AttachCurrentThreadIfNeeded();
        const auto context = application_context.load(std::memory_order_acquire);
        if (!env || !context)
            return {};
        const auto routing = webrtc::GetClass(env, kRouting);
        const auto method =
            env->GetStaticMethodID(routing.obj(), "list", "(Landroid/content/Context;Z)[Ljava/lang/String;");
        if (!method) {
            (void) jni_failure(env, "Audio routing list unavailable");
            return {};
        }
        const auto values =
            static_cast<jobjectArray>(env->CallStaticObjectMethod(routing.obj(), method, context, recording));
        if (env->ExceptionCheck() || !values) {
            (void) jni_failure(env, "Audio routing list failed");
            return {};
        }
        std::vector<AudioDeviceInfo> devices;
        const auto read = [&](jsize index) {
            const auto value = static_cast<jstring>(env->GetObjectArrayElement(values, index));
            const auto* utf = env->GetStringUTFChars(value, nullptr);
            std::string result = utf ? utf : "";
            if (utf)
                env->ReleaseStringUTFChars(value, utf);
            env->DeleteLocalRef(value);
            return result;
        };
        for (jsize i = 0; i + 1 < env->GetArrayLength(values); i += 2)
            devices.push_back({.id = read(i), .name = read(i + 1)});
        env->DeleteLocalRef(values);
        return devices;
    }

    std::optional<std::string> select_android_audio_device(bool recording, std::string_view id) {
        auto* env = webrtc::jni::AttachCurrentThreadIfNeeded();
        const auto context = application_context.load(std::memory_order_acquire);
        if (!env || !context)
            return std::nullopt;
        const auto routing = webrtc::GetClass(env, kRouting);
        const auto method =
            env->GetStaticMethodID(routing.obj(), "select", "(Landroid/content/Context;ZLjava/lang/String;)Z");
        if (!method) {
            (void) jni_failure(env, "Audio routing selection unavailable");
            return std::nullopt;
        }
        const auto requested = env->NewStringUTF(std::string(id).c_str());
        const auto accepted = env->CallStaticBooleanMethod(routing.obj(), method, context, recording, requested);
        env->DeleteLocalRef(requested);
        if (env->ExceptionCheck()) {
            (void) jni_failure(env, "Audio routing selection failed");
            return std::nullopt;
        }
        if (accepted)
            return std::string(id);
        // An unplugged endpoint falls back through the same path as desktop devices.
        const auto devices = list_android_audio_devices(recording);
        if (id != kDefaultAudioDeviceId &&
            std::ranges::none_of(devices, [id](const auto& device) { return device.id == id; }))
            return select_android_audio_device(recording, kDefaultAudioDeviceId);
        return std::nullopt;
    }

} // namespace driscord::media
