#include "activities/cef/CefActivityProcess.h"
#include "activities/cef/ActivityVideoFrame.h"

#include "include/cef_frame.h"
#include "include/cef_process_message.h"
#include "include/cef_render_process_handler.h"
#include "include/cef_shared_process_message_builder.h"
#include "include/cef_v8.h"
#include "include/wrapper/cef_message_router.h"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>

namespace {
    struct VideoExport {
        bool active = true;
        bool awaiting = false;
        activity_video::FrameHeader header;
        CefRefPtr<CefFrame> frame;
    };

    class VideoSubmit final : public CefV8Handler {
    public:
        explicit VideoSubmit(std::shared_ptr<VideoExport> state)
            : state_(std::move(state)) {}
        bool Execute(const CefString&,
                     CefRefPtr<CefV8Value>,
                     const CefV8ValueList& args,
                     CefRefPtr<CefV8Value>& result,
                     CefString&) override {
            result = CefV8Value::CreateBool(false);
            if (!state_->active || state_->awaiting || args.size() != 10 || !args[1]->IsInt() || !args[2]->IsInt() ||
                !(args[3]->IsDouble() || args[3]->IsInt() || args[3]->IsUInt()) || !args[4]->IsArray() ||
                args[4]->GetArrayLength() != 4 || !args[5]->IsArray() || args[5]->GetArrayLength() != 2 ||
                !args[9]->IsBool())
                return true;

            const int width = args[1]->GetIntValue(), height = args[2]->GetIntValue();
            const bool pixels = args[0]->IsArrayBuffer();
            if (!pixels && !args[0]->IsNull())
                return true;
            if (pixels ? !activity_video::valid_size(width, height) : (width != 0 || height != 0))
                return true;
            const std::size_t bytes = pixels ? std::size_t(width) * height * 4 : 0;
            if (pixels && args[0]->GetArrayBufferByteLength() != bytes)
                return true;
            const double sequence = args[3]->GetDoubleValue();
            if (!std::isfinite(sequence) || sequence < 1 || sequence > 9007199254740991.0 ||
                sequence != std::floor(sequence) || sequence <= state_->header.sequence)
                return true;

            auto header = state_->header;
            header.sequence = static_cast<std::uint64_t>(sequence);
            header.width = width;
            header.height = height;
            header.bytes = static_cast<std::uint32_t>(bytes);
            header.paused = args[6]->GetBoolValue();
            header.raw_track = args[7]->GetBoolValue();
            header.has_source = args[9]->GetBoolValue();
            const double epoch = args[8]->GetDoubleValue();
            if (!std::isfinite(epoch) || epoch < 0 || epoch > 9007199254740991.0 || epoch != std::floor(epoch))
                return true;
            header.source = static_cast<std::uint64_t>(epoch);
            for (int i = 0; i < 4; ++i) header.rect[i] = args[4]->GetValue(i)->GetDoubleValue();
            for (int i = 0; i < 2; ++i) header.viewport[i] = args[5]->GetValue(i)->GetDoubleValue();
            for (double value : header.rect)
                if (!std::isfinite(value))
                    return true;
            for (double value : header.viewport)
                if (!std::isfinite(value) || value < 0 || value > 65536)
                    return true;

            auto builder = CefSharedProcessMessageBuilder::Create("driscord.cef.video.frame", sizeof(header) + bytes);
            if (!builder || !builder->IsValid())
                return true;
            auto* memory = static_cast<std::byte*>(builder->Memory());
            std::memcpy(memory, &header, sizeof(header));
            if (bytes)
                std::memcpy(memory + sizeof(header), args[0]->GetArrayBufferData(), bytes);
            state_->header.sequence = header.sequence;
            state_->awaiting = true;
            state_->frame->SendProcessMessage(PID_BROWSER, builder->Build());
            result = CefV8Value::CreateBool(true);
            return true;
        }

    private:
        std::shared_ptr<VideoExport> state_;
        IMPLEMENT_REFCOUNTING(VideoSubmit);
    };

    class ActivityProcess final
        : public CefApp
        , public CefRenderProcessHandler {
    public:
        explicit ActivityProcess(CefRefPtr<CefBrowserProcessHandler> handler, bool disableGpu)
            : browserHandler_(handler)
            , disableGpu_(disableGpu) {}
        CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return browserHandler_; }
        CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return this; }
        void OnBeforeCommandLineProcessing(const CefString& processType,
                                           CefRefPtr<CefCommandLine> commandLine) override {
            if (processType.empty()) {
                commandLine->AppendSwitchWithValue("autoplay-policy", "no-user-gesture-required");
                commandLine->AppendSwitchWithValue("force-webrtc-ip-handling-policy", "default_public_interface_only");
#if defined(OS_WIN) || defined(OS_LINUX)
                if (disableGpu_ || (commandLine->HasSwitch("smoke-test") && std::getenv("DRISCORD_CEF_TEST_NO_GPU"))) {
                    // Software-only hosts (WARP, llvmpipe, QT_QUICK_BACKEND=software) and GPU-less CI
                    // keep software OSR without spawning a failing/stalling GPU compositor process.
                    commandLine->AppendSwitch("disable-gpu");
                    commandLine->AppendSwitch("disable-gpu-compositing");
                }
#else
                (void) disableGpu_;
#endif
#if defined(OS_LINUX)
                // AppImage cannot provide a root-owned setuid helper; use Chromium's user namespace sandbox.
                commandLine->AppendSwitch("disable-setuid-sandbox");
                const auto* x11 = std::getenv("DISPLAY");
                const auto* wayland = std::getenv("WAYLAND_DISPLAY");
                const bool display = (x11 && *x11) || (wayland && *wayland);
                commandLine->AppendSwitchWithValue("ozone-platform",
                                                   x11 && *x11 ? "x11"
                                                   : display   ? "wayland"
                                                               : "headless");
                if (!commandLine->HasSwitch("disable-gpu")) {
                    // Native-pixmap OSR requires a display; headless EGL cannot initialize.
                    commandLine->AppendSwitchWithValue("use-angle", display ? "gl-egl" : "vulkan");
                }
#endif
            }
        }
        void OnWebKitInitialized() override {
            router_ = CefMessageRouterRendererSide::Create(CefMessageRouterConfig());
        }
        void OnBrowserCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> info) override {
            if (info)
                seeds_[browser->GetIdentifier()] = {info->GetString("activity_url").ToString(),
                                                    info->GetString("activity_relay").ToString()};
        }
        void OnBrowserDestroyed(CefRefPtr<CefBrowser> browser) override {
            seeds_.erase(browser->GetIdentifier());
            for (auto entry = contexts_.begin(); entry != contexts_.end();) {
                if (entry->second.browser == browser->GetIdentifier()) {
                    stopVideo(entry->second);
                    entry = contexts_.erase(entry);
                } else
                    ++entry;
            }
        }
        void OnContextCreated(CefRefPtr<CefBrowser> browser,
                              CefRefPtr<CefFrame> frame,
                              CefRefPtr<CefV8Context> context) override {
            router_->OnContextCreated(browser, frame, context);
            const auto seed = seeds_.find(browser->GetIdentifier());
            if (!frame->IsMain() || seed == seeds_.end() || frame->GetURL().ToString() != seed->second.url)
                return;
            CefRefPtr<CefV8Value> binder;
            CefRefPtr<CefV8Exception> error;
            if (!context->Eval(seed->second.script, seed->second.url, 0, binder, error) || !binder ||
                !binder->IsFunction())
                return;
            const auto serial = ++serial_;
            contexts_[frame->GetIdentifier().ToString()] = {
                .context = context,
                .binder = binder,
                .serial = serial,
                .browser = browser->GetIdentifier(),
                .video = {},
                .controller = nullptr,
            };
            const auto ready = CefProcessMessage::Create("driscord.cef.context");
            ready->GetArgumentList()->SetString(0, std::to_string(serial));
            frame->SendProcessMessage(PID_BROWSER, ready);
        }
        void OnContextReleased(CefRefPtr<CefBrowser> browser,
                               CefRefPtr<CefFrame> frame,
                               CefRefPtr<CefV8Context> context) override {
            const auto found = contexts_.find(frame->GetIdentifier().ToString());
            if (found != contexts_.end() && found->second.context->IsSame(context)) {
                stopVideo(found->second);
                contexts_.erase(found);
            }
            router_->OnContextReleased(browser, frame, context);
        }
        bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      CefProcessId source,
                                      CefRefPtr<CefProcessMessage> message) override {
            if (source == PID_BROWSER &&
                (message->GetName() == "driscord.cef.video.start" || message->GetName() == "driscord.cef.video.ack")) {
                const auto found = contexts_.find(frame->GetIdentifier().ToString());
                const auto values = message->GetArgumentList();
                if (found == contexts_.end() || !values || !found->second.context->IsValid())
                    return true;
                auto& binding = found->second;
                const auto serial = values->GetString(0).ToString();
                if (serial != std::to_string(binding.serial))
                    return true;
                if (message->GetName() == "driscord.cef.video.ack") {
                    if (binding.video && binding.video->awaiting &&
                        values->GetString(1).ToString() == std::to_string(binding.video->header.stream) &&
                        values->GetString(2).ToString() == std::to_string(binding.video->header.sequence) &&
                        binding.context->Enter()) {
                        binding.video->awaiting = false;
                        binding.controller->GetValue("ack")->ExecuteFunction(
                            binding.controller,
                            {CefV8Value::CreateDouble(double(binding.video->header.sequence))});
                        binding.context->Exit();
                    }
                    return true;
                }
                stopVideo(binding);
                if (!values->GetBool(6))
                    return true;
                const int width = values->GetInt(3), height = values->GetInt(4), fps = values->GetInt(5);
                if (!activity_video::valid_size(width, height) || fps < 0 || fps > activity_video::kMaxFps)
                    return true;
                auto state = std::make_shared<VideoExport>();
                state->frame = frame;
                state->header.context = binding.serial;
                const auto stream = values->GetString(1).ToString(), revision = values->GetString(2).ToString();
                const auto parsedStream =
                    std::from_chars(stream.data(), stream.data() + stream.size(), state->header.stream);
                const auto parsedRevision =
                    std::from_chars(revision.data(), revision.data() + revision.size(), state->header.revision);
                if (parsedStream.ec != std::errc{} || parsedStream.ptr != stream.data() + stream.size() ||
                    parsedRevision.ec != std::errc{} || parsedRevision.ptr != revision.data() + revision.size())
                    return true;
                if (binding.context->Enter()) {
                    CefRefPtr<CefV8Value> start;
                    CefRefPtr<CefV8Exception> error;
                    if (binding.context
                            ->Eval(std::string(activity_video::capture_script()), frame->GetURL(), 0, start, error) &&
                        start && start->IsFunction()) {
                        auto config = CefV8Value::CreateObject(nullptr, nullptr);
                        config->SetValue("width", CefV8Value::CreateInt(width), V8_PROPERTY_ATTRIBUTE_NONE);
                        config->SetValue("height", CefV8Value::CreateInt(height), V8_PROPERTY_ATTRIBUTE_NONE);
                        config->SetValue("fps", CefV8Value::CreateInt(fps), V8_PROPERTY_ATTRIBUTE_NONE);
                        config->SetValue("maxFps",
                                         CefV8Value::CreateInt(activity_video::kMaxFps),
                                         V8_PROPERTY_ATTRIBUTE_NONE);
                        config->SetValue(
                            "jitterMs",
                            CefV8Value::CreateDouble(double(driscord::media::kRemotePreviewJitterTolerance.count())),
                            V8_PROPERTY_ATTRIBUTE_NONE);
                        config->SetValue("pixels",
                                         CefV8Value::CreateBool(values->GetBool(7)),
                                         V8_PROPERTY_ATTRIBUTE_NONE);
                        const char* identities[]{"token", "mediaId", "visualId"};
                        for (int i = 0; i < 3; ++i)
                            config->SetValue(identities[i],
                                             CefV8Value::CreateString(values->GetSize() > unsigned(i + 8)
                                                                          ? values->GetString(i + 8)
                                                                          : CefString{}),
                                             V8_PROPERTY_ATTRIBUTE_NONE);
                        binding.controller = start->ExecuteFunction(
                            nullptr,
                            {config, CefV8Value::CreateFunction("submit", new VideoSubmit(state))});
                        if (binding.controller && binding.controller->IsObject())
                            binding.video = std::move(state);
                    }
                    binding.context->Exit();
                }
                return true;
            }
            if (source == PID_BROWSER && message->GetName() == "driscord.cef.bind") {
                const auto found = contexts_.find(frame->GetIdentifier().ToString());
                if (found == contexts_.end() || !found->second.context->IsValid())
                    return true;
                const auto text = message->GetArgumentList()->GetString(0).ToString();
                uint64_t serial = 0;
                const auto parsed = std::from_chars(text.data(), text.data() + text.size(), serial);
                if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
                    serial != found->second.serial)
                    return true;
                const auto& binding = found->second;
                if (binding.context->Enter()) {
                    binding.binder->ExecuteFunction(
                        nullptr,
                        {CefV8Value::CreateString(message->GetArgumentList()->GetString(1))});
                    binding.context->Exit();
                }
                return true;
            }
            return router_->OnProcessMessageReceived(browser, frame, source, message);
        }

    private:
        struct Seed {
            std::string url;
            std::string script;
        };
        struct Context {
            CefRefPtr<CefV8Context> context;
            CefRefPtr<CefV8Value> binder;
            uint64_t serial;
            int browser;
            std::shared_ptr<VideoExport> video;
            CefRefPtr<CefV8Value> controller;
        };
        void stopVideo(Context& context) {
            if (context.video)
                context.video->active = false;
            if (context.controller && context.context->IsValid() && context.context->Enter()) {
                context.controller->GetValue("stop")->ExecuteFunction(context.controller, {});
                context.context->Exit();
            }
            context.controller = nullptr;
            context.video.reset();
        }
        CefRefPtr<CefBrowserProcessHandler> browserHandler_;
        bool disableGpu_ = false;
        CefRefPtr<CefMessageRouterRendererSide> router_;
        std::map<int, Seed> seeds_;
        std::map<std::string, Context> contexts_;
        uint64_t serial_ = 0;
        IMPLEMENT_REFCOUNTING(ActivityProcess);
    };
} // namespace

CefRefPtr<CefApp> createCefActivityProcessApp(CefRefPtr<CefBrowserProcessHandler> handler, bool disableGpu) {
    return new ActivityProcess(handler, disableGpu);
}
