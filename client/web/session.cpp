#include "session.hpp"

#include "api/account/session.hpp"
#include "api/client.hpp"
#include "api/telemetry/uploader.hpp"
#include "avatar.hpp"
#include "bridge.hpp"
#include "config.hpp"
#include "driscord/version.hpp"

#include <emscripten.h>
#include <emscripten/val.h>
#include <rfl/json/read.hpp>
#include <rfl/json/write.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace {
    namespace api = driscord::api;
    namespace account = driscord::account;
    using StorageReply = std::function<void(bool, const char*)>;
    struct FetchReply {
        std::function<void(std::int64_t, std::int64_t)> progress;
        std::function<void(api::Reply, std::string_view, bool)> finish;
    };
    using Watch = std::function<void(int)>;
    using Tick = std::function<void()>;

    std::optional<std::string> decodeBase64(std::string_view input) {
        constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        if (input.empty() || input.size() > 7 * 1024 * 1024 || input.size() % 4 != 0)
            return std::nullopt;
        std::string output;
        output.reserve(input.size() / 4 * 3);
        unsigned accumulator = 0;
        int bits = 0;
        bool padding = false;
        for (const char ch : input) {
            if (ch == '=') {
                padding = true;
                continue;
            }
            if (padding)
                return std::nullopt;
            const auto value = alphabet.find(ch);
            if (value == std::string_view::npos)
                return std::nullopt;
            accumulator = (accumulator << 6) | static_cast<unsigned>(value);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                output.push_back(static_cast<char>((accumulator >> bits) & 0xff));
                if (output.size() > 5 * 1024 * 1024)
                    return std::nullopt;
            }
        }
        if (output.empty() || (bits != 0 && (accumulator & ((1u << bits) - 1u)) != 0))
            return std::nullopt;
        return output;
    }

    // clang-format off
    EM_JS(void, fetchRequest, (const char* description, const char* bytes, int size, std::uintptr_t completion, int timeout), {
        const request = JSON.parse(UTF8ToString(description));
        const body = HEAPU8.slice(bytes, bytes + size);
        const controller = new AbortController();
        Module.driscordFetches ||= new Map();
        Module.driscordFetches.set(completion, controller);
        const timer = setTimeout(() => controller.abort(), timeout);
        let delivered = false;
        let sent = false;
        let requestId = null;
        const complete = (status, data, size, retry) => {
            if (delivered) return;
            delivered = true;
            const id = requestId ? stringToNewUTF8(requestId) : 0;
            try { Module._driscord_native_fetch_result(completion, status, data, size, retry, id, sent); }
            finally { if (id) _free(id); }
        };
        Promise.resolve().then(async () => {
            const url = new URL(request.path, location.origin);
            if (url.origin !== location.origin) throw new Error('Invalid API origin');
            const headers = { 'X-Driscord-Client-Version': request.version };
            if (request.trace) {
                headers['X-YaTraceId'] = request.trace;
                headers['X-YaSpanId'] = request.span;
            }
            if (request.token) headers.Authorization = 'Bearer ' + request.token;
            if (request.range) headers.Range = request.range;
            let payload;
            let streaming;
            if (request.file) {
                payload = new FormData();
                const part = request.file.handle ? Module.files?.get(request.file.handle)
                    : new Blob([body], { type: request.file.mime });
                if (!part) throw new Error('The selected file is no longer available.');
                payload.append(request.file.field, part, request.file.name);
                const protocol = request.uploadProgress && !Module.gifLengthRequired
                    ? performance.getEntriesByType('navigation')[0]?.nextHopProtocol : null;
                if (part.size && globalThis.isSecureContext && (protocol === 'h2' || protocol?.startsWith('h3'))
                    && typeof TransformStream !== 'undefined') {
                    // Same-origin streaming requires HTTP/2 or HTTP/3. Keep the original FormData
                    // for servers that require a Content-Length before reading the file.
                    try {
                        const multipart = new Request(url, { method: request.method, body: payload });
                        let separator = 0, inHeader = true, sent = 0, last = 0;
                        const stream = multipart.body.pipeThrough(new TransformStream({
                            transform(chunk, output) {
                                // A single file field. Match CRLF CRLF even across chunk boundaries.
                                let start = 0;
                                while (inHeader && start < chunk.byteLength) {
                                    separator = (separator << 8) | chunk[start++];
                                    inHeader = separator !== 0x0d0a0d0a;
                                }
                                const next = Math.min(part.size, sent + chunk.byteLength - start);
                                const now = performance.now();
                                if (next > sent && !delivered && !controller.signal.aborted
                                    && (now - last >= 100 || next === part.size)) {
                                    Module._driscord_native_fetch_progress(completion, next, part.size);
                                    last = now;
                                }
                                sent = next;
                                output.enqueue(chunk);
                            }
                        }));
                        const probe = new Request(url, { method: request.method, body: stream, duplex: 'half' });
                        if (probe.duplex === 'half' && probe.body && !probe.headers.has('Content-Type')) {
                            streaming = { body: probe.body, duplex: 'half',
                                headers: { ...headers, 'Content-Type': multipart.headers.get('Content-Type') } };
                        }
                    } catch (_) { }
                }
            } else {
                headers['Content-Type'] = 'application/json';
                if (request.method !== 'GET' && request.method !== 'DELETE') payload = body;
            }
            const init = { method: request.method, headers, body: payload,
                signal: controller.signal, credentials: 'omit', cache: 'no-store', redirect: 'error' };
            sent = true;
            let response = await fetch(url, streaming ? { ...init, ...streaming } : init);
            if (streaming && response.status === 411 && !controller.signal.aborted) {
                // uploadPart rejects unknown lengths before accepting any file. Remember that
                // for this origin and leave all other errors to the normal request policy.
                Module.gifLengthRequired = true;
                Module._driscord_native_fetch_progress(completion, 0, payload.get(request.file.field).size);
                response = await fetch(url, init);
            }
            if (request.trace) requestId = response.headers.get('X-Request-ID')?.slice(0, 27);
            if (request.download && response.ok) {
                let result = response;
                const total = Number(response.headers.get('Content-Length'));
                if (request.progress && total > 0 && response.body && typeof TransformStream !== 'undefined') {
                    let done = 0, last = 0;
                    const meter = new TransformStream({
                        transform(chunk, output) {
                            done += chunk.byteLength;
                            const now = performance.now();
                            if (!delivered && !controller.signal.aborted && (now-last >= 100 || done >= total)) {
                                Module._driscord_native_fetch_progress(completion, done, total);
                                last = now;
                            }
                            output.enqueue(chunk);
                        }
                    });
                    result = new Response(response.body.pipeThrough(meter), { headers: response.headers });
                }
                const blob = await result.blob();
                if (controller.signal.aborted) return complete(0, 0, 0, 0);
                if (request.download.startsWith('preview:')) {
                    window.dispatchEvent(new CustomEvent('driscord-preview', {
                        detail: { id: request.download.slice(8), blob },
                    }));
                    return complete(response.status, 0, 0, 0);
                }
                const link = document.createElement('a');
                link.download = request.download.slice(9).replace(/[\\/]/g, '_');
                link.href = URL.createObjectURL(blob);
                link.click();
                setTimeout(() => URL.revokeObjectURL(link.href), 60000);
                return complete(response.status, 0, 0, 0);
            }
            let data;
            if (request.range && response.ok) {
                // Refuse an origin that ignored Range before buffering an entire attachment.
                const size = response.headers.get('Content-Length');
                if (response.status !== 206 || response.headers.get('Content-Range') !== request.contentRange
                    || (size !== null && Number(size) !== request.length) || !response.body) {
                    controller.abort();
                    throw new Error('Invalid byte range response');
                }
                data = new Uint8Array(request.length);
                const reader = response.body.getReader();
                let offset = 0;
                for (;;) {
                    const chunk = await reader.read();
                    if (chunk.done) break;
                    if (offset + chunk.value.length > data.length) {
                        controller.abort();
                        throw new Error('Oversized byte range');
                    }
                    data.set(chunk.value, offset);
                    offset += chunk.value.length;
                }
                if (offset !== data.length) throw new Error('Incomplete byte range');
            } else {
                data = new Uint8Array(await response.arrayBuffer());
            }
            const pointer = _malloc(data.length || 1);
            HEAPU8.set(data, pointer);
            try {
                const retry = Number(response.headers.get('Retry-After'));
                complete(response.status, pointer, data.length,
                    Number.isInteger(retry) && retry > 0 ? retry : 0);
            } finally { _free(pointer); }
        }).catch(() => complete(0, 0, 0, 0))
            .finally(() => { clearTimeout(timer); Module.driscordFetches.delete(completion); });
    });
    EM_JS(void, abortFetch, (std::uintptr_t completion), {
        Module.driscordFetches?.get(completion)?.abort();
    });
    EM_JS(void, abortAllFetches, (), {
        if (!Module.driscordFetches) return;
        for (const controller of Module.driscordFetches.values())
            controller.abort();
    });
    EM_JS(void, sessionOperation, (const char* operation, const char* input, std::uintptr_t completion), {
        const method = UTF8ToString(operation);
        const value = input ? UTF8ToString(input) : null;
        let delivered = false;
        const complete = (ok, data) => {
            if (delivered) return;
            delivered = true;
            const output = typeof data === 'string' ? stringToNewUTF8(data) : 0;
            try { Module._driscord_native_session_result(completion, ok, output); }
            finally { if (output) _free(output); }
        };
        Promise.resolve().then(() => globalThis.driscordBrowserSession[method](value))
            .then(result => complete(result !== false, result), () => complete(false, 'error'));
    });
    EM_JS(void, watchSession, (std::uintptr_t callback), {
        Module.driscordSessionWatches ||= new Map();
        const stop = globalThis.driscordBrowserSession.watch(event => {
            const kind = event === 'signedIn' ? 1 : event === 'selecting' ? 2 : 0;
            Module._driscord_native_session_changed(callback, kind);
        });
        Module.driscordSessionWatches.set(callback, stop);
    });
    EM_JS(void, unwatchSession, (std::uintptr_t callback), {
        Module.driscordSessionWatches?.get(callback)?.();
        Module.driscordSessionWatches?.delete(callback);
    });
    EM_JS(void, watchTelemetry, (std::uintptr_t callback), {
        Module.telemetryWatches ||= new Map();
        const tick = () => Module._driscord_telemetry_tick(callback);
        const timer = setInterval(tick, 5000);
        globalThis.addEventListener('driscord-telemetry-changed', tick);
        globalThis.addEventListener('storage', tick);
        Module.telemetryWatches.set(callback, () => {
            clearInterval(timer);
            globalThis.removeEventListener('driscord-telemetry-changed', tick);
            globalThis.removeEventListener('storage', tick);
        });
    });
    EM_JS(void, unwatchTelemetry, (std::uintptr_t callback), {
        Module.telemetryWatches?.get(callback)?.();
        Module.telemetryWatches?.delete(callback);
    });
    EM_JS(int, telemetryEnabled, (const char* user, int media), {
        try {
            return globalThis.driscordTelemetryChoice?.(UTF8ToString(user), !!media) === true ? 1 : 0;
        } catch { return 0; }
    });
    EM_JS(void, bindMediaTelemetry, (std::uintptr_t owner), {
        if (owner) {
            const send = sample => {
                if (globalThis.driscordMediaTelemetry !== send) return;
                const data = JSON.stringify(sample);
                if (data.length > 2048) return;
                const ptr = stringToNewUTF8(data);
                try { Module._driscord_media_sample(owner, ptr); }
                finally { _free(ptr); }
            };
            globalThis.driscordMediaTelemetry = send;
        } else {
            delete globalThis.driscordMediaTelemetry;
        }
        globalThis.dispatchEvent(new Event('driscord-media-telemetry-changed'));
    });
    EM_JS(char*, telemetryLoad, (const char* key), {
        try {
            const data = sessionStorage.getItem(UTF8ToString(key));
            if (data) return stringToNewUTF8(data);
        } catch {}
        return 0;
    });
    EM_JS(void, telemetrySave, (const char* key, const char* data), {
        try {
            if (data) sessionStorage.setItem(UTF8ToString(key),UTF8ToString(data));
            else sessionStorage.removeItem(UTF8ToString(key));
        } catch {}
    });
    EM_JS(void, scheduleRetryTimer, (int delayMs, std::uintptr_t callback), {
        Module.driscordRetryTimers ||= new Map();
        for (const [existing, timerId] of Module.driscordRetryTimers) {
            clearTimeout(timerId);
            Module._driscord_native_retry_drop(existing);
        }
        Module.driscordRetryTimers.clear();
        const id = setTimeout(() => {
            Module.driscordRetryTimers.delete(callback);
            Module._driscord_native_retry_tick(callback);
        }, delayMs);
        Module.driscordRetryTimers.set(callback, id);
    });
    EM_JS(void, cancelRetryTimers, (), {
        if (!Module.driscordRetryTimers) return;
        for (const [callback, id] of Module.driscordRetryTimers) {
            clearTimeout(id);
            Module._driscord_native_retry_drop(callback);
        }
        Module.driscordRetryTimers.clear();
    });
    EM_JS_DEPS(native_session_runtime, "$UTF8ToString,$stringToNewUTF8,malloc,free");
// clang-format on

void perform(const char* operation, const std::string& input, StorageReply reply) {
    const auto completion = new StorageReply(std::move(reply));
    sessionOperation(operation, input.c_str(), reinterpret_cast<std::uintptr_t>(completion));
}

void deliverLater(api::Client::Done done, api::Reply reply) {
    auto* completion = new std::function<void()>(
        [done = std::move(done), reply = std::move(reply)]() mutable { done(std::move(reply)); });
    emscripten_async_call(
        [](void* value) {
            const std::unique_ptr<std::function<void()>> action(static_cast<std::function<void()>*>(value));
            (*action)();
        },
        completion,
        0);
}

struct StoredRecord {
    std::string token;
    std::string username;
    std::string user;
};

std::string serialize(const account::StoredSession& stored) {
    return rfl::json::write(
        StoredRecord{stored.refresh_token, stored.username.value, std::to_string(stored.user_id.value)});
}

std::optional<account::StoredSession> deserialize(const char* data) {
    if (!data)
        return std::nullopt;
    const auto stored = rfl::json::read<StoredRecord>(data);
    if (!stored || stored->token.empty())
        return std::nullopt;
    std::int64_t id = 0;
    const auto parsed = std::from_chars(stored->user.data(), stored->user.data() + stored->user.size(), id);
    if (parsed.ec != std::errc{} || parsed.ptr != stored->user.data() + stored->user.size() || id <= 0)
        return std::nullopt;
    return account::StoredSession{
        .refresh_token = stored->token,
        .username = {stored->username},
        .user_id = {id},
    };
}

account::TokenSession::Storage storage() {
    return {
        .save =
            [](const auto& saved, auto done) {
                perform("save", serialize(saved), [done = std::move(done)](bool ok, const char*) { done(ok); });
            },
        .clear = [](auto done) { perform("clear", {}, [done = std::move(done)](bool ok, const char*) { done(ok); }); },
        .load =
            [](auto done) {
                perform("load", {}, [done = std::move(done)](bool ok, const char* data) {
                    done(ok ? deserialize(data) : std::nullopt);
                });
            },
        .renew =
            [](const auto& saved, auto done) {
                perform("renew", serialize(saved), [done = std::move(done)](bool ok, const char*) { done(ok); });
            },
    };
}

class FetchClient final : public api::Client {
public:
    explicit FetchClient(std::weak_ptr<int> alive)
        : alive_(std::move(alive)) {
        // The native client's default observer sends every request to stdout.
        // On the web that would expose diagnostic identifiers in DevTools.
        observe({});
    }

    account::TokenSession* session = nullptr;
    std::uint64_t generation = 0;
    std::function<std::optional<api::Failure>()> updateFailure;

    void send(const api::Request& request, Done done) override { send(request, std::move(done), {}); }

    void send(const api::Request& request, Done done, api::SendOptions options) override {
        const auto bodySize = request.file ? request.file->bytes.size() : request.body.size();
        if ((!options.save_to.empty() && !options.save_to.starts_with("download:") &&
             !options.save_to.starts_with("preview:")) ||
            (request.file && !request.file->path.empty() && !request.file->path.starts_with("file:")) ||
            bodySize > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
            deliverLater(std::move(done),
                         {.failure = api::Failure{
                              .fault = api::Fault::Refused,
                              .message = "This file transport is unavailable in the browser.",
                          }});
            return;
        }
        if (options.byte_range) {
            const auto& range = *options.byte_range;
            if (request.method != api::Method::Get || range.offset < 0 || range.length <= 0 ||
                range.total <= range.offset || range.length > range.total - range.offset) {
                deliverLater(std::move(done), {.failure = api::Failure{.fault = api::Fault::Refused}});
                return;
            }
        }
        const auto sentGeneration = generation;
        const auto cancelled = std::make_shared<bool>(false);
        if (options.allow_session_refresh && request.auth == api::Auth::Bearer && !options.bearer_token && session &&
            session->signed_in()) {
            if (options.transfer)
                options.transfer->abort = [cancelled] { *cancelled = true; };
            session->fresh(
                [this,
                 alive = alive_,
                 request,
                 done = std::move(done),
                 options = std::move(options),
                 sentGeneration,
                 cancelled](bool ok) mutable {
                    if (alive.expired())
                        return;
                    if (!ok || *cancelled || sentGeneration != generation) {
                        if (*cancelled && options.trace)
                            options.trace->cancel();
                        if (options.transfer)
                            options.transfer->abort = nullptr;
                        const auto failure =
                            !*cancelled && updateFailure ? updateFailure() : std::optional<api::Failure>{};
                        deliverLater(std::move(done),
                                     {.failure = failure.value_or(api::Failure{.fault = api::Fault::Unauthorized})});
                        return;
                    }
                    dispatch(request,
                             std::move(done),
                             std::move(options),
                             api::Attempt::First,
                             sentGeneration,
                             cancelled);
                },
                api::WallClock::now());
            return;
        }
        dispatch(request, std::move(done), std::move(options), api::Attempt::First, sentGeneration, cancelled);
    }

private:
    void dispatch(api::Request request,
                  Done done,
                  api::SendOptions options,
                  api::Attempt attempt,
                  std::uint64_t sentGeneration,
                  std::shared_ptr<bool> cancelled) {
        const bool authorized = request.auth == api::Auth::Bearer;
        const auto token =
            options.bearer_token.value_or(authorized && session ? std::string(session->access_token()) : std::string{});
        auto description = emscripten::val::object();
        description.set("path", request.path);
        description.set("method", std::string(api::to_string(request.method)));
        description.set("token", token);
        if (options.trace) {
            const auto& event = options.trace->begin_attempt();
            description.set("trace", event.trace_id);
            description.set("span", event.span_id);
        }
        if (!options.save_to.empty())
            description.set("download", options.save_to);
        description.set("version", driscord::kTaggedVersion ? driscord::kVersion : driscord::kVersionCore);
        if (request.file) {
            auto file = emscripten::val::object();
            file.set("field", request.file->field_name);
            file.set("name", request.file->name);
            file.set("handle", request.file->path);
            file.set("mime", request.file->mime_type);
            description.set("file", file);
            if (options.progress && request.file->path.starts_with("file:gif:"))
                description.set("uploadProgress", true);
        }
        if (options.byte_range) {
            const auto& range = *options.byte_range;
            const auto bounds = std::to_string(range.offset) + "-" + std::to_string(range.offset + range.length - 1);
            description.set("range", "bytes=" + bounds);
            description.set("contentRange", "bytes " + bounds + "/" + std::to_string(range.total));
            description.set("length", static_cast<double>(range.length));
        }
        if (options.progress && !options.save_to.empty())
            description.set("progress", true);
        const auto encoded = emscripten::val::global("JSON").call<std::string>("stringify", description);
        auto* completion = new FetchReply{
            options.progress,
            [this,
             alive = alive_,
             request,
             done = std::move(done),
             options,
             attempt,
             sentGeneration,
             cancelled,
             token,
             authorized](api::Reply reply, std::string_view requestId, bool sent) mutable {
                if (alive.expired())
                    return;
                if (*cancelled && options.trace)
                    options.trace->cancel();
                if (sent && options.trace)
                    options.trace->end_attempt(reply.status, requestId);
                if (options.transfer)
                    options.transfer->abort = nullptr;
                if (*cancelled) {
                    done({});
                    return;
                }
                if (authorized && sentGeneration != generation) {
                    const auto failure = updateFailure ? updateFailure() : std::optional<api::Failure>{};
                    done({.failure = failure.value_or(api::Failure{.fault = api::Fault::Unauthorized})});
                    return;
                }
                const auto now = session ? session->access_token() : std::string_view{};
                const auto state = now.empty()    ? api::TokenNow::None
                                   : now == token ? api::TokenNow::Same
                                                  : api::TokenNow::Replaced;
                const auto next = !options.allow_session_refresh || options.bearer_token || !authorized
                                      ? api::Next::Deliver
                                      : api::after_reply(reply.status,
                                                         token.empty() ? api::Sent::Anonymous : api::Sent::Token,
                                                         attempt,
                                                         state);
                switch (next) {
                    case api::Next::Deliver:
                        done(std::move(reply));
                        return;
                    case api::Next::SendAgain:
                        dispatch(request, std::move(done), options, api::Attempt::Again, sentGeneration, cancelled);
                        return;
                    case api::Next::RefreshThenSendAgain:
                        if (options.transfer)
                            options.transfer->abort = [cancelled] { *cancelled = true; };
                        session->refresh([this,
                                          alive,
                                          request,
                                          done = std::move(done),
                                          options,
                                          reply = std::move(reply),
                                          sentGeneration,
                                          cancelled](bool ok) mutable {
                            if (alive.expired())
                                return;
                            if (options.transfer)
                                options.transfer->abort = nullptr;
                            if (*cancelled) {
                                if (options.trace)
                                    options.trace->cancel();
                                done({});
                            } else if (ok && sentGeneration == generation)
                                dispatch(request,
                                         std::move(done),
                                         options,
                                         api::Attempt::Again,
                                         sentGeneration,
                                         cancelled);
                            else if (updateFailure) {
                                if (const auto failure = updateFailure())
                                    done({.failure = *failure});
                                else
                                    done(std::move(reply));
                            } else
                                done(std::move(reply));
                        });
                        return;
                }
                done(std::move(reply));
            }};
        const auto id = reinterpret_cast<std::uintptr_t>(completion);
        if (options.transfer)
            options.transfer->abort = [cancelled, id] {
                *cancelled = true;
                abortFetch(id);
            };
        const auto& body = request.file ? request.file->bytes : request.body;
        fetchRequest(encoded.c_str(),
                     body.data(),
                     static_cast<int>(body.size()),
                     id,
                     driscord::client_config::kRequestTimeoutMs);
    }

    std::weak_ptr<int> alive_;
};
} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE void driscord_native_fetch_progress(FetchReply* reply, double done, double total) {
    if (reply->progress && done >= 0 && done <= 9007199254740991.0 && total > 0 && total <= 9007199254740991.0)
        reply->progress(static_cast<std::int64_t>(done), static_cast<std::int64_t>(total));
}

extern "C" EMSCRIPTEN_KEEPALIVE void driscord_native_fetch_result(FetchReply* reply,
                                                                  int status,
                                                                  const char* data,
                                                                  int size,
                                                                  int retryAfter,
                                                                  const char* requestId,
                                                                  int sent) {
    const std::unique_ptr<FetchReply> done(reply);
    done->finish(
        {
            .status = status ? std::optional(status) : std::nullopt,
            .body = data ? std::string(data, static_cast<std::size_t>(size)) : std::string{},
            .retry_after = retryAfter > 0 ? std::optional(retryAfter) : std::nullopt,
        },
        requestId ? requestId : "",
        sent != 0);
}

extern "C" EMSCRIPTEN_KEEPALIVE void driscord_native_session_result(StorageReply* reply, int ok, const char* data) {
    const std::unique_ptr<StorageReply> done(reply);
    (*done)(ok != 0, data);
}

extern "C" EMSCRIPTEN_KEEPALIVE void driscord_telemetry_tick(Tick* callback) { (*callback)(); }

extern "C" EMSCRIPTEN_KEEPALIVE void driscord_media_sample(driscord::telemetry::Uploader* uploader, const char* json) {
    if (json) {
        if (auto sample = api::parse<handlers::TelemetryMediaSample>(json))
            uploader->record_media(std::move(*sample));
    }
}

extern "C" EMSCRIPTEN_KEEPALIVE void driscord_native_session_changed(Watch* callback, int event) { (*callback)(event); }

extern "C" EMSCRIPTEN_KEEPALIVE void driscord_native_retry_tick(Tick* callback) {
    const std::unique_ptr<Tick> action(callback);
    (*action)();
}

extern "C" EMSCRIPTEN_KEEPALIVE void driscord_native_retry_drop(Tick* callback) {
    const std::unique_ptr<Tick> action(callback);
}

namespace driscord::web {
    struct Session::Impl {
        explicit Impl(Session& owner)
            : owner(owner)
            , client(alive)
            , rest(client)
            , token(rest,
                    storage(),
                    {
                        .pending = [this] { project(); },
                        .signed_in =
                            [this] {
                                cancelRetryTimers();
                                clearUpdateRequired();
                                ++client.generation;
                                updateTelemetry();
                                project();
                                notify();
                                if (registrationPending) {
                                    registrationPending = false;
                                    action("register", "done", "Учётная запись создана.");
                                }
                            },
                        .renewed =
                            [this] {
                                cancelRetryTimers();
                                project();
                            },
                        .signed_out =
                            [this](account::SignOutReason) {
                                cancelRetryTimers();
                                ++client.generation;
                                stopTelemetry();
                                project();
                                notify();
                            },
                        .sign_in_failed =
                            [this](account::SignInKind kind, const api::Failure& failure) {
                                cancelRetryTimers();
                                const bool isUpdateRequired =
                                    failure.status == 426 && failure.code == "client_update_required";
                                if (isUpdateRequired) {
                                    setUpdateRequired(&failure);
                                }
                                const auto message =
                                    isUpdateRequired
                                        ? updateRequiredMessage
                                        : notice_text(kind == account::SignInKind::LogIn ? "login" : "", &failure);
                                const bool formError =
                                    !isUpdateRequired &&
                                    (failure.fault == api::Fault::Unauthorized ||
                                     failure.fault == api::Fault::Forbidden || failure.fault == api::Fault::Conflict ||
                                     failure.fault == api::Fault::Refused);
                                if (kind == account::SignInKind::Register) {
                                    registrationPending = false;
                                    project();
                                    action("register",
                                           "error",
                                           message,
                                           failure.status == 403 ? failure.code : "",
                                           std::nullopt,
                                           formError);
                                } else if (isUpdateRequired) {
                                    project();
                                } else {
                                    project(message, formError);
                                }
                            },
                        .restore_failed =
                            [this] {
                                cancelRetryTimers();
                                project();
                            },
                        .refresh_rejected_for_update =
                            [this](const api::Failure& failure) {
                                setUpdateRequired(&failure);
                                return true;
                            },
                        .retry_after =
                            [this](std::chrono::milliseconds delay, std::function<void()> retry) {
                                const auto ms =
                                    std::clamp<std::int64_t>(delay.count(), 0, std::numeric_limits<int>::max());
                                auto* callback = new Tick([alive = std::weak_ptr(alive), retry = std::move(retry)] {
                                    if (!alive.expired())
                                        retry();
                                });
                                scheduleRetryTimer(static_cast<int>(ms), reinterpret_cast<std::uintptr_t>(callback));
                            },
                    })
            , watch([this](int event) {
                if (event == 1) {
                    if (!token.signed_in() && !token.pending() && !token.restoring() && !updateRequired) {
                        token.restore();
                    }
                } else if (event == 2) {
                    cancelRetryTimers();
                    clearUpdateRequired();
                    token.cancel_restore();
                } else {
                    cancelRetryTimers();
                    clearUpdateRequired();
                    token.log_out(false);
                }
            }) {
            client.session = &token;
            client.updateFailure = [this] { return updateRequiredFailure; };
            watchTelemetry(reinterpret_cast<std::uintptr_t>(&tick));
            watchSession(reinterpret_cast<std::uintptr_t>(&watch));
        }

        ~Impl() {
            if (uploader && telemetryScope != telemetry::Uploader::Scope::Api)
                bindMediaTelemetry(0);
            cancelRetryTimers();
            abortAllFetches();

            unwatchTelemetry(reinterpret_cast<std::uintptr_t>(&tick));
            unwatchSession(reinterpret_cast<std::uintptr_t>(&watch));
            alive.reset();
        }

        void clearUpdateRequired() {
            updateRequired = false;
            updateRequiredMessage.clear();
            updateRequiredFailure.reset();
        }

        void setUpdateRequired(const api::Failure* failure) {
            updateRequired = true;
            updateRequiredMessage = failure && !failure->message.empty() ? notice_text("", failure)
                                                                         : std::string("Для входа обновите клиент.");
            updateRequiredFailure = api::Failure{
                .fault = api::Fault::Refused,
                .status = 426,
                .detail = failure ? failure->detail : std::string("Client update required"),
                .code = "client_update_required",
                .message = updateRequiredMessage,
            };
        }

        void stopTelemetry(bool discardQueue = true) {
            if (uploader && telemetryScope != telemetry::Uploader::Scope::Api)
                bindMediaTelemetry(0);
            client.observe({});
            client.export_diagnostics({});
            if (uploader && discardQueue)
                uploader->clear();
            uploader.reset();
            telemetryUser.clear();
        }

        void updateTelemetry() {
            const auto* user = token.identity();
            auto id = token.signed_in() && user && user->id ? std::to_string(user->id->value) : std::string{};
            const bool apiEnabled = !id.empty() && telemetryEnabled(id.c_str(), false);
            const bool media = !id.empty() && telemetryEnabled(id.c_str(), true);
            if (!apiEnabled && !media) {
                stopTelemetry();
                return;
            }
            using Scope = telemetry::Uploader::Scope;
            const auto scope = !media ? Scope::Api : apiEnabled ? Scope::Both : Scope::Media;
            if (telemetryUser != id || telemetryScope != scope) {
                stopTelemetry(telemetryUser != id);
                telemetryUser = id;
                telemetryScope = scope;
                // Client::trace requires a local observer. Only the opted-in
                // uploader consumes events, never the browser console.
                if (apiEnabled)
                    client.observe([](const api::Diagnostic&) {});
                const auto key = "driscord-telemetry-queue:" + id;
                auto* stored = telemetryLoad(key.c_str());
                uploader = telemetry::Uploader::start(
                    client,
                    receiver,
                    "web",
                    driscord::kVersion,
                    stored ? stored : "",
                    [key](const std::string& data) {
                        telemetrySave(key.c_str(), data.empty() ? nullptr : data.c_str());
                    },
                    scope);
                std::free(stored);
                if (media)
                    bindMediaTelemetry(reinterpret_cast<std::uintptr_t>(uploader.get()));
            }
            uploader->pump();
        }

        void notify() {
            if (owner.changed)
                owner.changed();
        }

        void project(const std::string& error = {}, bool formError = true) {
            auto data = emscripten::val::object();
            const std::string& effectiveError = !error.empty() ? error : updateRequiredMessage;
            const bool effectiveFormError = !error.empty() ? formError : false;
            data.set("state",
                     !error.empty()      ? "error"
                     : token.signed_in() ? "ready"
                     : token.pending()   ? "pending"
                                         : "out");
            const auto* user = token.identity();
            data.set("id", user && user->id ? std::to_string(user->id->value) : std::string{});
            data.set("name", user ? user->username.value : std::string{});
            data.set("displayName", user ? user->display_name.as_optional().value_or(std::string{}) : std::string{});
            data.set("visibility",
                     user ? visibilityName(user->visibility.value_or(handlers::UserVisibility::Online)) : "online");
            data.set("avatarUrl", user ? avatar_url(*user) : std::string{});
            data.set("profileBannerUrl",
                     user && user->profile_banner_url ? user->profile_banner_url->as_optional().value_or(std::string{})
                                                      : std::string{});
            data.set("profileAccent",
                     user && user->profile_accent ? user->profile_accent->as_optional().value_or(std::string{})
                                                  : std::string{});
            data.set("pronouns",
                     user && user->pronouns ? user->pronouns->as_optional().value_or(std::string{}) : std::string{});
            data.set("bio", user && user->bio ? user->bio->as_optional().value_or(std::string{}) : std::string{});
            data.set("email", user ? user->email.value_or(std::string{}) : std::string{});
            if (user)
                projectDecorations(data, *user);
            if (!effectiveError.empty()) {
                data.set("error", effectiveError);
                data.set("formError", effectiveFormError);
            }
            if (updateRequired) {
                data.set("updateRequired", true);
            }
            emit("account", data);
        }

        static void projectDecorations(emscripten::val& data, const handlers::User& user) {
            data.set("avatarFrame",
                     user.avatar_frame ? user.avatar_frame->as_optional().value_or(std::string{}) : std::string{});
            data.set("profileEffect",
                     user.profile_effect ? user.profile_effect->as_optional().value_or(std::string{}) : std::string{});
            data.set("profileFrame",
                     user.profile_frame ? user.profile_frame->as_optional().value_or(std::string{}) : std::string{});
            data.set("displayNameStyle",
                     user.display_name_style ? user.display_name_style->as_optional().value_or(std::string{})
                                             : std::string{});
            data.set("displayNameFont",
                     user.display_name_font ? user.display_name_font->as_optional().value_or(std::string{})
                                            : std::string{});
            data.set("displayNameColor",
                     user.display_name_color ? user.display_name_color->as_optional().value_or(std::string{})
                                             : std::string{});
        }

        void projectUser(const handlers::User& user) {
            auto data = emscripten::val::object();
            data.set("state", "ready");
            data.set("id", user.id ? std::to_string(user.id->value) : std::string{});
            data.set("name", user.username.value);
            data.set("displayName", user.display_name.as_optional().value_or(std::string{}));
            data.set("visibility", visibilityName(user.visibility.value_or(handlers::UserVisibility::Online)));
            data.set("avatarUrl", avatar_url(user));
            data.set("profileBannerUrl",
                     user.profile_banner_url ? user.profile_banner_url->as_optional().value_or(std::string{})
                                             : std::string{});
            data.set("profileAccent",
                     user.profile_accent ? user.profile_accent->as_optional().value_or(std::string{}) : std::string{});
            data.set("pronouns", user.pronouns ? user.pronouns->as_optional().value_or(std::string{}) : std::string{});
            data.set("bio", user.bio ? user.bio->as_optional().value_or(std::string{}) : std::string{});
            data.set("email", user.email.value_or(std::string{}));
            projectDecorations(data, user);
            emit("account", data);
        }

        static const char* visibilityName(handlers::UserVisibility visibility) {
            switch (visibility) {
                case handlers::UserVisibility::Online:
                    return "online";
                case handlers::UserVisibility::Invisible:
                    return "invisible";
                case handlers::UserVisibility::DoNotDisturb:
                    return "do_not_disturb";
                case handlers::UserVisibility::Unknown:
                    return "online";
            }
            return "online";
        }

        void action(const char* name,
                    const char* state,
                    const std::string& message = {},
                    const std::string& value = {},
                    std::optional<int> retryAfter = std::nullopt,
                    bool formError = true) {
            auto data = emscripten::val::object();
            data.set("action", name);
            data.set("state", state);
            if (!message.empty())
                data.set("message", message);
            if (!value.empty())
                data.set("value", value);
            if (retryAfter)
                data.set("retryAfter", *retryAfter);
            if (!formError)
                data.set("formError", false);
            emit("accountAction", data);
        }

        void actionFailure(const char* name, const char* noticeAction, const api::Failure& failure) {
            if (failure.status == 426 && failure.code == "client_update_required") {
                const auto text = !updateRequiredMessage.empty() ? updateRequiredMessage
                                  : !failure.message.empty()     ? notice_text("", &failure)
                                                                 : std::string("Для входа обновите клиент.");
                action(name, "error", text, {}, std::nullopt, false);
                return;
            }
            action(name, "error", notice_text(noticeAction, &failure));
        }

        Session& owner;
        std::shared_ptr<int> alive = std::make_shared<int>(0);
        FetchClient client;
        handlers::RestApi rest;
        account::TokenSession token;
        FetchClient receiver{alive};
        std::string telemetryUser;
        telemetry::Uploader::Scope telemetryScope = telemetry::Uploader::Scope::Api;
        std::shared_ptr<telemetry::Uploader> uploader;
        Tick tick = [this] { updateTelemetry(); };
        Watch watch;
        bool registrationPending = false;
        bool updateRequired = false;
        std::string updateRequiredMessage;
        std::optional<api::Failure> updateRequiredFailure;
    };

    Session::Session()
        : impl_(std::make_unique<Impl>(*this)) {}
    Session::~Session() = default;
    void Session::login(std::string username, std::string password) {
        cancelRetryTimers();
        impl_->clearUpdateRequired();
        impl_->token.log_in({.username = {std::move(username)}, .password = std::move(password)});
    }
    void
    Session::registerAccount(std::string username, std::string email, std::string password, std::string inviteCode) {
        if (impl_->token.signed_in() || impl_->token.pending()) {
            impl_->action("register", "error", "Выйдите из учётной записи перед регистрацией.");
            return;
        }
        cancelRetryTimers();
        impl_->clearUpdateRequired();
        impl_->registrationPending = true;
        impl_->action("register", "pending");
        handlers::RegisterRequest request{.username = {std::move(username)},
                                          .email = email.empty() ? std::nullopt : std::optional(std::move(email)),
                                          .password = std::move(password)};
        if (!inviteCode.empty()) {
            request.invite_code = std::move(inviteCode);
        }
        impl_->token.register_account(request);
    }

    void Session::requestPasswordReset(std::string email) {
        impl_->action("requestPasswordReset", "pending");
        impl_->rest.auth_password_reset_email_request(
            {.body = {.email = std::move(email)}},
            [this,
             alive = std::weak_ptr(impl_->alive)](const api::Answer<handlers::AuthPasswordResetEmailRequest>& result) {
                if (alive.expired())
                    return;
                if (result) {
                    const auto retryAfter = result->status == 202 ? result->retry_after.value_or(0) : 0;
                    impl_->action("requestPasswordReset",
                                  "done",
                                  "Если этот адрес подтверждён, на него будет отправлен код сброса пароля.",
                                  {},
                                  retryAfter);
                } else {
                    const auto retryAfter = result.error().status == 429 ? result.error().retry_after.value_or(0) : 0;
                    impl_->action("requestPasswordReset",
                                  "error",
                                  notice_text("requestPasswordReset", &result.error()),
                                  {},
                                  retryAfter);
                }
            });
    }

    void Session::confirmPasswordReset(std::string email, std::string code, std::string newPassword) {
        impl_->action("confirmPasswordReset", "pending");
        impl_->rest.auth_password_reset_email_confirm(
            {.body = {.email = std::move(email), .code = std::move(code), .new_password = std::move(newPassword)}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (result) {
                    impl_->action("confirmPasswordReset", "done", "Пароль сброшен. Войдите с новым паролем.");
                } else if (result.error().code == "invalid_recovery_proof") {
                    impl_->action("confirmPasswordReset",
                                  "error",
                                  "Адрес электронной почты или код недействителен либо срок его действия истёк.");
                } else {
                    impl_->action("confirmPasswordReset", "error", notice_text("resetPassword", &result.error()));
                }
            });
    }

    void
    Session::resetPasswordWithRecoveryCode(std::string username, std::string recoveryCode, std::string newPassword) {
        recoveryCode.erase(std::remove_if(recoveryCode.begin(),
                                          recoveryCode.end(),
                                          [](unsigned char ch) { return ch == ' ' || ch == '-'; }),
                           recoveryCode.end());
        std::transform(recoveryCode.begin(), recoveryCode.end(), recoveryCode.begin(), [](unsigned char ch) {
            return static_cast<char>(std::toupper(ch));
        });
        impl_->action("resetPasswordWithRecoveryCode", "pending");
        impl_->rest.auth_password_reset_recovery_code(
            {.body = {.username = {std::move(username)},
                      .recovery_code = std::move(recoveryCode),
                      .new_password = std::move(newPassword)}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (result) {
                    impl_->action("resetPasswordWithRecoveryCode", "done", "Пароль сброшен. Войдите с новым паролем.");
                } else if (result.error().code == "invalid_recovery_proof") {
                    impl_->action(
                        "resetPasswordWithRecoveryCode",
                        "error",
                        "Имя пользователя или код восстановления недействителен либо срок его действия истёк.");
                } else {
                    impl_->action("resetPasswordWithRecoveryCode",
                                  "error",
                                  notice_text("resetPassword", &result.error()));
                }
            });
    }

    void Session::updateProfile(std::string displayName, std::string visibility) {
        std::optional<handlers::UserVisibility> next;
        if (visibility == "online")
            next = handlers::UserVisibility::Online;
        else if (visibility == "invisible")
            next = handlers::UserVisibility::Invisible;
        else if (visibility == "do_not_disturb")
            next = handlers::UserVisibility::DoNotDisturb;
        if (!impl_->token.signed_in() || !next) {
            impl_->action("updateProfile", "error", "Проверьте вход и выбранный статус.");
            return;
        }
        impl_->action("updateProfile", "pending");
        const auto display =
            displayName.empty() ? api::Nullable<std::string>{} : api::Nullable<std::string>{std::move(displayName)};
        impl_->rest.users_me_patch(
            {.body = {.display_name = display, .visibility = *next}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (!result) {
                    impl_->actionFailure("updateProfile", "updateProfile", result.error());
                    return;
                }
                impl_->action("updateProfile", "done", "Профиль обновлён.");
                auto data = emscripten::val::object();
                data.set("id", result->id ? std::to_string(result->id->value) : std::string{});
                data.set("name", result->username.value);
                data.set("displayName", result->display_name.as_optional().value_or(std::string{}));
                data.set("visibility",
                         Impl::visibilityName(result->visibility.value_or(handlers::UserVisibility::Online)));
                data.set("state", "ready");
                emit("account", data);
            });
    }

    void Session::updateProfileDetails(std::string pronouns, std::string bio) {
        if (!impl_->token.signed_in()) {
            impl_->action("updateProfileDetails", "error", "Войдите в аккаунт, чтобы изменить профиль.");
            return;
        }
        impl_->action("updateProfileDetails", "pending");
        const auto pronounValue =
            pronouns.empty() ? api::Nullable<std::string>{} : api::Nullable<std::string>{std::move(pronouns)};
        const auto bioValue = bio.empty() ? api::Nullable<std::string>{} : api::Nullable<std::string>{std::move(bio)};
        impl_->rest.users_me_patch(
            {.body = {.pronouns = pronounValue, .bio = bioValue}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (!result) {
                    impl_->actionFailure("updateProfileDetails", "updateProfileDetails", result.error());
                    return;
                }
                impl_->action("updateProfileDetails", "done", "Профиль сохранён.");
                impl_->projectUser(*result);
            });
    }

    void Session::emailVerificationStatus() {
        impl_->action("emailVerificationStatus", "pending");
        impl_->rest.users_me_email_verification_get(
            {},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (!result) {
                    impl_->actionFailure("emailVerificationStatus", "emailVerificationStatus", result.error());
                    return;
                }
                impl_->action("emailVerificationStatus",
                              "done",
                              result->verified ? "Адрес подтверждён." : "Адрес не подтверждён.",
                              result->verified ? "verified" : "unverified");
            });
    }

    void Session::requestEmailChange(std::string email, std::string currentPassword) {
        if (email.empty() || currentPassword.empty()) {
            impl_->action("requestEmailChange", "error", "Укажите почту и текущий пароль.");
            return;
        }
        impl_->action("requestEmailChange", "pending");
        impl_->rest.users_me_email_verification_request(
            {.body = {.email = std::move(email), .current_password = std::move(currentPassword)}},
            [this, alive = std::weak_ptr(impl_->alive)](
                const api::Answer<handlers::UsersMeEmailVerificationRequest>& result) {
                if (alive.expired())
                    return;
                const auto seconds = result
                                         ? (result->status == 202 ? result->retry_after.value_or(0) : 0)
                                         : (result.error().status == 429 ? result.error().retry_after.value_or(0) : 0);
                impl_->action("requestEmailChange",
                              result ? "done" : "error",
                              result ? ""
                              : result.error().code == "invalid_credentials"
                                  ? "Текущий пароль указан неверно."
                                  : notice_text("requestEmailChange", &result.error()),
                              {},
                              seconds);
            });
    }

    void Session::confirmEmailChange(std::string email, std::string code) {
        if (email.empty() || code.empty()) {
            impl_->action("confirmEmailChange", "error", "Укажите почту и код подтверждения.");
            return;
        }
        impl_->action("confirmEmailChange", "pending");
        impl_->rest.users_me_email_verification_confirm(
            {.body = {.email = std::move(email), .code = std::move(code)}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (!result) {
                    impl_->action("confirmEmailChange",
                                  "error",
                                  result.error().code == "invalid_recovery_proof"
                                      ? "Адрес электронной почты или код недействителен либо срок его действия истёк."
                                      : notice_text("confirmEmailChange", &result.error()));
                    return;
                }
                impl_->action("confirmEmailChange", "done", "Адрес почты подтверждён.");
                emailVerificationStatus();
            });
    }

    void Session::changePassword(std::string currentPassword, std::string newPassword) {
        impl_->action("changePassword", "pending");
        impl_->rest.auth_change_password(
            {.body = {.current_password = std::move(currentPassword), .new_password = std::move(newPassword)}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (!result) {
                    impl_->actionFailure("changePassword", "changePassword", result.error());
                    return;
                }
                impl_->action("changePassword", "done", "Пароль изменён.");
            });
    }

    void Session::issueRecoveryCode(std::string currentPassword) {
        impl_->action("issueRecoveryCode", "pending");
        impl_->rest.users_me_recovery_code_issue(
            {.body = {.current_password = std::move(currentPassword)}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (result) {
                    impl_->action("issueRecoveryCode",
                                  "done",
                                  "Сохраните код восстановления. Повторно он не показывается.",
                                  result->recovery_code);
                } else {
                    impl_->action("issueRecoveryCode",
                                  "error",
                                  result.error().code == "invalid_credentials"
                                      ? "Текущий пароль указан неверно."
                                      : notice_text("issueRecoveryCode", &result.error()));
                }
            });
    }

    void Session::uploadAvatar(std::string pngBase64) {
        const auto bytes = decodeBase64(pngBase64);
        if (!impl_->token.signed_in() || !bytes) {
            impl_->action("uploadAvatar", "error", "Выберите корректное изображение PNG.");
            return;
        }
        impl_->action("uploadAvatar", "pending");
        impl_->rest.users_me_avatar_put({.file = {.name = "avatar.png", .bytes = *bytes, .mime_type = "image/png"}},
                                        [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                                            if (alive.expired())
                                                return;
                                            if (!result) {
                                                impl_->actionFailure("uploadAvatar", "uploadAvatar", result.error());
                                                return;
                                            }
                                            impl_->action("uploadAvatar", "done", "Изображение профиля обновлено.");
                                            impl_->projectUser(*result);
                                        });
    }

    void Session::updateDecorations(std::string avatarFrame,
                                    std::string profileEffect,
                                    std::string profileFrame,
                                    std::string displayNameStyle,
                                    std::string displayNameFont,
                                    std::string displayNameColor) {
        if (!impl_->token.signed_in()) {
            impl_->action("updateDecorations", "error", "Войдите в аккаунт, чтобы изменить оформление.");
            return;
        }
        impl_->action("updateDecorations", "pending");
        const auto option = [](std::string value) {
            return value.empty() ? api::Nullable<std::string>{} : api::Nullable<std::string>{std::move(value)};
        };
        impl_->rest.users_me_appearance_patch(
            {.body = {.avatar_frame = option(std::move(avatarFrame)),
                      .profile_effect = option(std::move(profileEffect)),
                      .profile_frame = option(std::move(profileFrame)),
                      .display_name_style = option(std::move(displayNameStyle)),
                      .display_name_font = option(std::move(displayNameFont)),
                      .display_name_color = option(std::move(displayNameColor))}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (!result) {
                    impl_->actionFailure("updateDecorations", "updateDecorations", result.error());
                    return;
                }
                impl_->projectUser(*result);
                impl_->action("updateDecorations", "done");
            });
    }

    void Session::setProfileAccent(std::string accent) {
        if (!impl_->token.signed_in()) {
            impl_->action("setProfileAccent", "error", "Войдите в аккаунт, чтобы изменить оформление.");
            return;
        }
        impl_->action("setProfileAccent", "pending");
        impl_->rest.users_me_appearance_patch(
            {.body = {.profile_accent = accent.empty() ? api::Nullable<std::string>{}
                                                       : api::Nullable<std::string>{std::move(accent)}}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (!result) {
                    impl_->actionFailure("setProfileAccent", "setProfileAccent", result.error());
                    return;
                }
                impl_->action("setProfileAccent", "done", "Цвет профиля обновлён.");
                impl_->projectUser(*result);
            });
    }

    void Session::uploadProfileBanner(std::string pngBase64) {
        const auto bytes = decodeBase64(pngBase64);
        if (!impl_->token.signed_in() || !bytes) {
            impl_->action("uploadProfileBanner", "error", "Выберите корректное изображение PNG.");
            return;
        }
        impl_->action("uploadProfileBanner", "pending");
        impl_->rest.users_me_profile_banner_put(
            {.file = {.name = "banner.png", .bytes = *bytes, .mime_type = "image/png"}},
            [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
                if (alive.expired())
                    return;
                if (!result) {
                    impl_->actionFailure("uploadProfileBanner", "uploadProfileBanner", result.error());
                    return;
                }
                impl_->action("uploadProfileBanner", "done", "Обложка профиля обновлена.");
                impl_->projectUser(*result);
            });
    }

    void Session::removeProfileBanner() {
        if (!impl_->token.signed_in()) {
            impl_->action("removeProfileBanner", "error", "Войдите в аккаунт, чтобы изменить оформление.");
            return;
        }
        impl_->action("removeProfileBanner", "pending");
        impl_->rest.users_me_profile_banner_delete({}, [this, alive = std::weak_ptr(impl_->alive)](const auto& result) {
            if (alive.expired())
                return;
            if (!result) {
                impl_->actionFailure("removeProfileBanner", "removeProfileBanner", result.error());
                return;
            }
            impl_->action("removeProfileBanner", "done", "Обложка профиля удалена.");
            impl_->projectUser(*result);
        });
    }

    void Session::logout() {
        cancelRetryTimers();
        impl_->clearUpdateRequired();
        impl_->token.log_out();
    }
    void Session::restore() {
        impl_->clearUpdateRequired();
        if (impl_->token.restoring() && !impl_->token.pending()) {
            cancelRetryTimers();
            impl_->token.cancel_restore();
        }
        impl_->token.restore();
    }
    handlers::RestApi& Session::api() { return impl_->rest; }
    account::TokenSession& Session::account() { return impl_->token; }
} // namespace driscord::web
