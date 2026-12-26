#include "chat.hpp"
#include "account_settings.hpp"
#include "admin.hpp"
#include "api/soundboard/service.hpp"
#include "avatar.hpp"
#include "rooms.hpp"

#include "api/calls/calls.hpp"
#include "api/client.hpp"
#include "api/gifs/provider.hpp"
#include "bridge.hpp"
#include "socket.hpp"
#include "soundboard.hpp"
#include "voice.hpp"
#include <algorithm>
#include <config.hpp>
#include <ranges>

#include "api/account/session.hpp"
#include "api/directory/directory.hpp"
#include "api/directory/user_cache.hpp"
#include "api/directory/users.hpp"
#include "api/gateway/client.hpp"
#include "api/messages/messages.hpp"
#include "api/messages/text.hpp"
#include "api/presence/rooms.hpp"
#include "api/spaces/session/rosters.hpp"
#include "utils/timestamp.hpp"

#include <emscripten.h>
#include <emscripten/val.h>

#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace driscord::web {

    namespace {

        using Clock = std::chrono::steady_clock;
        using emscripten::val;

        // clang-format off
        EM_JS(emscripten::EM_VAL, stored_group_history, (const char* user), {
            let entries = [];
            try {
                const stored = JSON.parse(localStorage.getItem('driscord-cleared-groups-' + UTF8ToString(user)) || '{}');
                if (stored && typeof stored === 'object' && !Array.isArray(stored))
                    entries = Object.entries(stored).filter(([, cutoff]) => typeof cutoff === 'string');
            } catch {}
            return Emval.toHandle(entries);
        });
        EM_JS(void, store_group_history, (const char* user, emscripten::EM_VAL cutoffs), {
            try {
                localStorage.setItem('driscord-cleared-groups-' + UTF8ToString(user), JSON.stringify(Emval.toValue(cutoffs)));
            } catch {}
        });
        // clang-format on

        std::string channel_origin(const std::string& origin) {
            if (origin == "https://testing.web.driscord.org")
                return "https://api-testing.driscord.org";
            if (origin == "https://web.driscord.org" || origin == "https://beta.web.driscord.org")
                return "https://api.driscord.org";
            return origin;
        }

        std::optional<std::string> decode_diagnostic_archive(std::string_view encoded) {
            constexpr std::size_t kMaxEncodedBytes = 2 * 1024 * 1024;
            constexpr std::size_t kMaxArchiveBytes = 1024 * 1024;
            if (encoded.empty() || encoded.size() > kMaxEncodedBytes || encoded.size() % 4 != 0)
                return {};
            const auto padding = encoded.ends_with("==") ? 2 : encoded.ends_with('=') ? 1 : 0;
            const auto payload = encoded.size() - padding;
            if ((padding == 1 && payload % 4 != 3) || (padding == 2 && payload % 4 != 2))
                return {};
            std::string bytes;
            bytes.reserve(encoded.size() / 4 * 3 - padding);
            unsigned accumulator = 0;
            unsigned bits = 0;
            for (std::size_t i = 0; i < payload; ++i) {
                const char ch = encoded[i];
                const int value = ch >= 'A' && ch <= 'Z'   ? ch - 'A'
                                  : ch >= 'a' && ch <= 'z' ? ch - 'a' + 26
                                  : ch >= '0' && ch <= '9' ? ch - '0' + 52
                                  : ch == '+'              ? 62
                                  : ch == '/'              ? 63
                                                           : -1;
                if (value < 0)
                    return {};
                accumulator = (accumulator << 6) | static_cast<unsigned>(value);
                bits += 6;
                if (bits >= 8) {
                    bits -= 8;
                    bytes.push_back(static_cast<char>((accumulator >> bits) & 0xff));
                }
            }
            if (bytes.empty() || bytes.size() > kMaxArchiveBytes || bytes.size() != encoded.size() / 4 * 3 - padding)
                return {};
            for (std::size_t i = payload; i < encoded.size(); ++i)
                if (encoded[i] != '=')
                    return {};
            return bytes;
        }

        std::string message_notice(handlers::MessageKind kind) {
            using Kind = handlers::MessageKind;
            switch (kind) {
                case Kind::Call:
                    return "call";
                case Kind::MemberJoin:
                    return "join";
                case Kind::MemberLeave:
                    return "leave";
                case Kind::MemberKick:
                    return "kick";
                case Kind::Unknown:
                    return "other";
            }
            return "other";
        }

        void diagnostic_result(const std::expected<void, api::Failure>& result) {
            const auto callback = val::global("driscordDiagnosticResult");
            if (callback.isUndefined())
                return;
            if (result) {
                callback(true);
                return;
            }
            const auto& failure = result.error();
            callback(false,
                     failure.code,
                     failure.message,
                     failure.status.value_or(0),
                     std::string(api::to_string(failure.fault)));
        }

        void wake_at(Clock::time_point at, std::function<void()> wake) {
            auto* callback = new std::function<void()>(std::move(wake));
            const auto delay = std::chrono::duration<double, std::milli>(at - Clock::now()).count();
            emscripten_async_call(
                [](void* data) {
                    std::unique_ptr<std::function<void()>> callback(static_cast<std::function<void()>*>(data));
                    (*callback)();
                },
                callback,
                delay > 0 ? static_cast<int>(delay) : 0);
        }

        template<class Id>
        std::optional<Id> parse_id(const std::string& text) {
            std::int64_t value = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size() || value <= 0)
                return {};
            return Id{value};
        }

        void failed(const api::Failure& failure) { emit("error", val(notice_text("", &failure))); }

        const char* channel_kind(handlers::ChannelKind kind) {
            switch (kind) {
                case handlers::ChannelKind::Text:
                    return "text";
                case handlers::ChannelKind::Voice:
                    return "voice";
                case handlers::ChannelKind::Space:
                    return "space";
                case handlers::ChannelKind::Unknown:
                    return nullptr;
            }
            LOG_ERROR() << "Web chat: unknown channel kind " << static_cast<int>(kind);
            return nullptr;
        }

    } // namespace

    class Chat::Impl {
    public:
        Impl(handlers::RestApi& api, account::TokenSession& session, Voice& voice)
            : session_(session)
            , api_(api)
            , self_(*session.identity()->id)
            , users_(api, [this](handlers::UserId) { refresh_users(); })
            , directory_(
                  *session.identity()->id,
                  api,
                  users_,
                  {
                      .servers =
                          [this] {
                              messages_.servers(directory_.servers());
                              show_servers();
                          },
                      .channels = [this] { show_channels(); },
                      .selection =
                          [this](bool server_changed) {
                              if (server_changed || messages_.open_channel() != directory_.selection().channel)
                                  messages_.close();
                          },
                      .users =
                          [this] {
                              refresh_users();
                              show_invite_users();
                          },
                      .notice =
                          [](directory::Problem) { emit("error", val("Could not update the server directory.")); },
                      .subscribe = [this](std::optional<handlers::ServerId> server) { gateway_.subscribe(server); },
                      .preview = [this] { show_server_preview(); },
                      .roles =
                          [this] {
                              show_overwrites(directory_);
                              emit("rolesChanged", val::null());
                              show_members();
                              show_channels();
                          },
                      .invites = [this] { show_invites(); },
                      .channel_deletion =
                          [this] {
                              auto update = val::object();
                              write_channel_deletion(update, directory_);
                              emit("channelDeletion", update);
                          },
                      .channel_deleted =
                          [this](handlers::ChannelId channel) {
                              messages_.forget_channel(channel);
                              emit("channelDeleted", val(std::to_string(channel.value)));
                          },
                      .invite_preview = [this] { show_invite_preview(); },
                      .discovery = [this] { show_public(); },
                      .public_joined = [this] { show_channels(true); },
                      .server_created = [this] { show_channels(true); },
                      .server_loaded = [this] { show_channel_cards(); },
                      .invite_cards = [this] { show_message_invite_cards(); },
                      .invite_accepted =
                          [this](handlers::ServerId server, std::optional<handlers::ChannelId> target, std::uint64_t) {
                              if (directory_.selection().server == server)
                                  show_channels(true, target);
                          },
                      .failed = [](directory::Problem, const api::Failure& failure) { failed(failure); },
                      .invite_template = [this] { show_invites(); },
                      .voice_regions =
                          [this] {
                              auto update = val::object();
                              write_voice_regions(update, directory_);
                              emit("regions", update);
                          },
                  })
            , rooms_([this] { show_presence(); })
            , messages_(*session.identity()->id,
                        api,
                        {
                            .wake = wake_at,
                            .cache_path = [](handlers::AttachmentId, bool) { return std::string{}; },
                            .cached = [](const std::string&) { return false; },
                            .gif_cache_path =
                                [](handlers::GifId gif, bool preview) {
                                    return "preview:gif-" + std::string(preview ? "preview-" : "source-") +
                                           std::to_string(gif.value);
                                },
                        },
                        message_listener())
            , calls_(self_,
                     api,
                     {
                         .changed = [this] { show_calls(); },
                         .join = [&voice](const handlers::PrivateCall& call) { voice.join_private(call); },
                         .leave = [&voice] { voice.leave_private(); },
                         .failed = [](auto...) { emit("error", val("Не удалось выполнить действие со звонком.")); },
                         .conversation_updated =
                             [this](const auto& group) {
                                 messages_.group(group);
                                 show_directs();
                                 show_calls();
                             },
                         .conference_created =
                             [this](const auto& group) {
                                 messages_.group(group);
                                 show_directs();
                                 show_calls();
                             },
                         .show_existing_call = [] {},
                     })
            , voice_(voice)
            , activities_(
                  api,
                  session,
                  val::global("location")["origin"].as<std::string>(),
                  {.screens =
                       [this](handlers::ChannelId channel) {
                           std::vector<std::int64_t> ids;
                           const auto* room = rooms_.room(channel);
                           if (room && room->server_id == directory_.selection().server)
                               for (const auto& peer : room->peers) {
                                   if (!peer.user.id || peer.id.value.empty() ||
                                       std::ranges::find(peer.publishing, handlers::ConnectionId::Screen) ==
                                           peer.publishing.end())
                                       continue;
                                   ids.push_back(peer.user.id->value);
                               }
                           return ids;
                       },
                   .present =
                       [this](handlers::ChannelId channel, handlers::UserId user) {
                           const auto* room = rooms_.room(channel);
                           return user != self_ && room && room->server_id == directory_.selection().server &&
                                  std::ranges::any_of(room->peers, [user](const auto& peer) {
                                      return peer.user.id == user && !peer.id.value.empty();
                                  });
                       },
                   .space_member = [this](handlers::ServerId server,
                                          handlers::UserId user,
                                          const std::vector<handlers::ChannelId>& channels)
                       -> std::optional<Rooms::SpaceMemberPresence> {
                       if (user == self_ || directory_.selection().server != server)
                           return {};
                       const auto presence = rooms_.member(user, channels);
                       if (!presence)
                           return {};
                       return Rooms::SpaceMemberPresence{
                           .channel = presence->channel_id,
                           .camera = std::ranges::find(presence->peer.publishing, handlers::ConnectionId::Camera) !=
                                     presence->peer.publishing.end(),
                           .screen = std::ranges::find(presence->peer.publishing, handlers::ConnectionId::Screen) !=
                                     presence->peer.publishing.end(),
                       };
                   }})
            , board_(api,
                     {.changed =
                          [this] {
                              auto sounds = val::array();
                              int n = 0;
                              for (const auto& sound : board_.sounds()) {
                                  auto row = val::object();
                                  row.set("id", std::to_string(sound.id));
                                  row.set("name", sound.name);
                                  sounds.set(n++, row);
                              }
                              auto state = val::object();
                              state.set("sounds", sounds);
                              state.set("busy", board_.busy());
                              emit("sounds", state);
                          },
                      .failed =
                          [](const api::Failure& failure) {
                              emit("soundError", val(notice_text("soundboard", &failure)));
                          },
                      .play =
                          [](const auto& pcm, auto sender) {
                              auto clip = val::object();
                              clip.set("pcm", pcm);
                              if (sender.value > 0) {
                                  clip.set("sender", std::to_string(sender.value));
                                  clip.set("durationMs", soundboard::popup_duration_ms(pcm));
                              }
                              emit("soundClip", clip);
                          },
                      .stop = [] { emit("soundClip", val::null()); }})
            , gateway_(
                  gateway::gateway_url(val::global("location")["origin"].as<std::string>()),
                  socket_,
                  directory_,
                  users_,
                  rooms_,
                  {
                      .token =
                          [this](api::Freshness freshness, gateway::GatewayClient::TokenDone done) {
                              auto answer = [this, alive = std::weak_ptr(alive_), done = std::move(done)](bool ready) {
                                  if (alive.expired())
                                      return;
                                  auto token =
                                      ready ? std::optional(std::string(session_.access_token())) : std::nullopt;
                                  wake_at(Clock::now(),
                                          [alive, done = std::move(done), token = std::move(token)]() mutable {
                                              if (!alive.expired())
                                                  done(std::move(token));
                                          });
                              };
                              switch (freshness) {
                                  case api::Freshness::Fresh:
                                      session_.fresh(std::move(answer), api::WallClock::now());
                                      return;
                                  case api::Freshness::Renewed:
                                      session_.refresh(std::move(answer));
                                      return;
                              }
                              LOG_ERROR() << "Web chat: unknown token freshness " << static_cast<int>(freshness);
                          },
                      .wake = wake_at,
                  },
                  {
                      .self = [this](const handlers::User& user) { users_.offer(user); },
                      .signed_out =
                          [this] {
                              wake_at(Clock::now(), [this, alive = std::weak_ptr(alive_)] {
                                  if (!alive.expired())
                                      session_.revoked();
                              });
                          },
                      .connected =
                          [this](bool connected) {
                              messages_.connected(connected);
                              emit("gateway", val(connected));
                          },
                      .activities = [this](const auto& entries) { activities_.replace_activities(entries); },
                      .activity = [this](const auto& entry) { activities_.update_activity(entry); },
                      .directs =
                          [this](const std::vector<handlers::DirectConversation>& directs) {
                              messages_.directs(directs);
                          },
                      .reads =
                          [this](handlers::ServerId server, const std::vector<handlers::ChannelRead>& reads) {
                              messages_.reads(server, reads);
                          },
                      .unread_servers =
                          [this](const std::vector<handlers::ServerId>& servers) { messages_.unread_servers(servers); },
                      .message = [this](const handlers::Message& message) { messages_.received(message); },
                      .message_deleted = [this](handlers::MessageId message) { messages_.deleted(message); },
                      .typing =
                          [this](const handlers::TypingFrame& frame) {
                              auto until = utils::parse_rfc3339(frame.expires_at);
                              const auto now = std::chrono::system_clock::now();
                              messages_.typing(frame,
                                               until
                                                   ? std::chrono::duration_cast<std::chrono::milliseconds>(*until - now)
                                                   : std::chrono::milliseconds{});
                          },
                      .resync_messages = [this] { messages_.resync(); },
                      .poked =
                          [this](const handlers::UserPokedFrame& poke) {
                              if (messages_.blocked(poke.user_id))
                                  return;
                              auto data = val::object();
                              data.set("id", std::to_string(poke.user_id.value));
                              data.set("name", label(poke.user_id));
                              if (const auto* sender = users_.find(poke.user_id))
                                  data.set("avatar", avatar_url(*sender));
                              data.set("message", poke.message);
                              emit("poked", data);
                          },
                      .soundboard = [this](const auto& frame) { board_.receive(frame); },
                      .conversations =
                          [this](const auto& groups) {
                              messages_.groups(groups);
                              show_directs();
                              show_calls();
                          },
                      .conversation =
                          [this](const auto& group) {
                              messages_.group(group);
                              calls_.allow(group.id);
                              show_directs();
                              show_calls();
                          },
                      .conversation_removed =
                          [this](auto id, auto version) {
                              messages_.forget_group(id, version);
                              calls_.forget(id);
                              show_directs();
                              show_calls();
                          },
                      .calls = [this](const auto& calls) { calls_.replace(calls); },
                      .call = [this](const auto& call) { calls_.update(call); },
                      .space_occupancy = [this](const auto& frame) { activities_.space_occupancy(frame); },
                      .space_updated = [this](const auto& frame) { activities_.space_updated(frame); },
                      .space_catalog_updated = [this] { activities_.space_catalog_updated(); },
                      .space_roster =
                          [this](const handlers::SpaceRosterFrame& frame) {
                              if (space_rosters_.apply(frame)) {
                                  show_server_activity();
                                  if (directory_.selection().server == frame.server_id)
                                      show_space_rosters();
                              }
                          },
                      .message_read = [this](const handlers::MessageReadFrame& read) { messages_.read(read); },
                  }) {}

        ~Impl() {
            voice_.room_changed = {};
            gateway_.stop();
            activities_.end();
            board_.leave();
            calls_.end();
            messages_.end();
            directory_.end();
            users_.end();
            rooms_.end();
        }

        void start() {
            const auto stored = val::take_ownership(stored_group_history(std::to_string(self_.value).c_str()));
            std::map<handlers::ConversationId, std::int64_t> cutoffs;
            for (unsigned index = 0; index < stored["length"].as<unsigned>(); ++index) {
                const auto entry = stored[index];
                const auto group = parse_id<handlers::ConversationId>(entry[0].as<std::string>());
                const auto cutoff = parse_id<handlers::MessageId>(entry[1].as<std::string>());
                if (group && cutoff)
                    cutoffs.emplace(*group, cutoff->value);
            }
            messages_.cleared_groups(std::move(cutoffs));
            show_group_history(false);
            voice_.room_changed =
                [this](std::uint64_t call, handlers::ServerId server, handlers::ChannelId channel, bool ready) {
                    if (!call) {
                        if (active_call_) {
                            activities_.clear_call();
                            board_.leave();
                        }
                    } else if (active_call_ != call) {
                        activities_.set_call(call, server, channel);
                        board_.set_call(server, channel);
                    }
                    active_call_ = call;
                    if (call)
                        activities_.set_voice_ready(ready);
                };
            users_.offer(*session_.identity());
            show_servers();
            show_directs();
            directory_.load_servers();
            gateway_.start();
        }

        void select_server(const std::string& text) {
            const auto server = parse_id<handlers::ServerId>(text);
            if (!server || !directory_.server(*server)) {
                emit("error", val("Unknown server."));
                return;
            }
            directory_.select_server(server);
            show_channels();
        }

        void select_channel(const std::string& text) {
            const auto channel = parse_id<handlers::ChannelId>(text);
            const auto server = directory_.selection().server;
            if (!channel || !server || !directory_.channel(*channel)) {
                emit("error", val("Unknown channel."));
                return;
            }
            directory_.select_channel(channel);
            show_members();
            if (directory_.channel(*channel)->kind == handlers::ChannelKind::Text ||
                directory_.channel(*channel)->kind == handlers::ChannelKind::Voice)
                messages_.open_channel(*server, *channel);
            else
                messages_.close();
        }

        void older() { messages_.older(); }

        void send(const std::string& text, bool with_files) {
            if (active_chat().empty() || !messages_.can_send(text, with_files)) {
                emit("sendFailed", val("Сообщение не отправлено. Проверьте текст или повторите попытку."));
                return;
            }
            messages_.send(text, with_files);
        }

        void leave_call() { calls_.leave(); }

        void invite_to_call(handlers::UserId peer) {
            if (!session_.signed_in() || peer == self_)
                return;
            if (active_call_) {
                const auto path = activities_.call_path(voice_.space_room());
                if (path)
                    messages_.send_direct(peer,
                                          channel_origin(val::global("location")["origin"].as<std::string>()) + *path);
            } else if (const auto call = calls_.active()) {
                const bool group = std::ranges::any_of(messages_.groups(), [&call](const auto& entry) {
                    return call->conversation_id == entry.id;
                });
                calls_.invite(peer, group);
            }
        }

        void attach(const std::string& key, const std::string& name, double size) {
            if (size >= 0 && size <= 9007199254740991.0 && key.starts_with("file:"))
                messages_.attach(key, name, static_cast<std::int64_t>(size));
            show_composer();
        }

        bool upload_gif(const std::string& key, const std::string& name, double size) {
            if (!key.starts_with("file:gif:") || !(size >= 0 && size <= 9007199254740991.0) ||
                messages_.gif_upload() == messages::Messages::GifUpload::Uploading)
                return false;
            messages_.upload_gif(key, name, static_cast<std::int64_t>(size));
            return messages_.gif_upload() == messages::Messages::GifUpload::Uploading;
        }

        void media_range(const std::string& text,
                         double start,
                         double end,
                         std::function<void(std::optional<std::string>)> done) {
            if (!done)
                return;
            auto delivered = std::make_shared<std::atomic_bool>(false);
            auto complete = [done = std::move(done), delivered](std::optional<std::string> bytes) mutable {
                if (!delivered->exchange(true))
                    done(std::move(bytes));
            };
            const auto attachment = parse_id<handlers::AttachmentId>(text);
            if (!attachment || !std::isfinite(start) || !std::isfinite(end) || start < 0 || end < start ||
                std::floor(start) != start || std::floor(end) != end || start > 9007199254740991.0 ||
                end > 9007199254740991.0 || end - start >= 512 * 1024) {
                complete(std::nullopt);
                return;
            }
            if (!session_.signed_in() || !session_.identity() || session_.identity()->id != self_) {
                complete(std::nullopt);
                return;
            }
            const auto source = messages_.attachment_source(*attachment);
            if (!source ||
                (source->attachment.kind != handlers::AttachmentKind::Audio &&
                 source->attachment.kind != handlers::AttachmentKind::Video) ||
                source->attachment.size <= 0 || end >= source->attachment.size) {
                complete(std::nullopt);
                return;
            }
            const auto scope = [](const auto& request) {
                using Request = std::decay_t<decltype(request)>;
                if constexpr (std::is_same_v<Request, handlers::ChannelAttachmentGet>) {
                    return "channel:" + std::to_string(request.server_id.value) + ":" +
                           std::to_string(request.channel_id.value);
                } else if constexpr (std::is_same_v<Request, handlers::DmAttachmentGet>) {
                    return "dm:" + std::to_string(request.user_id.value);
                } else {
                    return "group:" + std::to_string(request.conversation_id.value);
                }
            };
            const auto sourceScope = std::visit(scope, source->request);
            const auto expectedSize = source->attachment.size;
            const auto expectedKind = source->attachment.kind;
            const auto length = static_cast<std::int64_t>(end - start + 1);
            const auto offset = static_cast<std::int64_t>(start);
            const auto alive = std::weak_ptr(alive_);
            const api::SendOptions options{.bearer_token = std::nullopt,
                                           .byte_range = api::ByteRange{offset, length, expectedSize}};
            const auto received = [this,
                                   alive,
                                   attachment = *attachment,
                                   scope,
                                   sourceScope,
                                   expectedSize,
                                   expectedKind,
                                   length,
                                   complete](std::expected<api::Binary, api::Failure> result) mutable {
                if (alive.expired()) {
                    complete(std::nullopt);
                    return;
                }
                if (!session_.signed_in() || !session_.identity() || session_.identity()->id != self_) {
                    complete(std::nullopt);
                    return;
                }
                const auto current = messages_.attachment_source(attachment);
                if (!current || current->attachment.size != expectedSize || current->attachment.kind != expectedKind ||
                    std::visit(scope, current->request) != sourceScope || !result ||
                    static_cast<std::int64_t>(result->bytes.size()) != length) {
                    complete(std::nullopt);
                    return;
                }
                complete(std::move(result->bytes));
            };
            std::visit(
                [&](const auto& request) {
                    using Request = std::decay_t<decltype(request)>;
                    if constexpr (std::is_same_v<Request, handlers::ChannelAttachmentGet>)
                        api_.channel_attachment_get(request, received, options);
                    else if constexpr (std::is_same_v<Request, handlers::DmAttachmentGet>)
                        api_.dm_attachment_get(request, received, options);
                    else
                        api_.conversation_attachment_get(request, received, options);
                },
                source->request);
        }

        void send_diagnostic_report(const std::string& description, const std::string& encoded) {
            if (diagnostic_report_pending_)
                return diagnostic_result(
                    std::unexpected(api::Failure{.fault = api::Fault::Refused, .code = "log_report_busy"}));
            auto bytes = decode_diagnostic_archive(encoded);
            if (!bytes || bytes->size() > message_config::kFileBytes)
                return diagnostic_result(
                    std::unexpected(api::Failure{.fault = api::Fault::Refused, .code = "log_report_invalid"}));
            diagnostic_report_pending_ = true;
            const auto alive = std::weak_ptr(alive_);
            messages_.send_report({.name = "driscord-logs.zip",
                                   .bytes = std::move(*bytes),
                                   .mime_type = "application/zip",
                                   .field_name = "file"},
                                  description,
                                  [this, alive](std::expected<void, api::Failure> result) {
                                      if (alive.expired())
                                          return;
                                      diagnostic_report_pending_ = false;
                                      diagnostic_result(result);
                                  });
        }

        val pick_space(val request) const { return activities_.pick_space(request); }
        val reaction_people(const std::string& key, const std::string& emoji, bool load_missing) {
            auto people = val::array();
            const auto id = parse_id<handlers::MessageId>(key);
            if (!id)
                return people;
            const auto& history = messages_.messages();
            const auto message = std::ranges::find(history, *id, &handlers::Message::id);
            if (message == history.end() || !message->reactions)
                return people;
            std::map<handlers::UserId, val> emojis;
            for (const auto& reaction : *message->reactions) {
                if (!emoji.empty() && emoji != reaction.emoji)
                    continue;
                for (auto user_id : reaction.user_ids) {
                    auto it = emojis.find(user_id);
                    if (it == emojis.end()) {
                        it = emojis.emplace(user_id, val::array()).first;
                        auto person = val::object();
                        person.set("id", std::to_string(user_id.value));
                        if (const auto* user = users_.find(user_id)) {
                            person.set("name",
                                       directory::display_label(user->display_name.as_optional().value_or(""),
                                                                user->username.value));
                            person.set("avatar", avatar_url(*user));
                        } else {
                            person.set("name", std::string{});
                            if (load_missing)
                                users_.want(user_id);
                        }
                        person.set("emojis", it->second);
                        people.call<void>("push", person);
                    }
                    it->second.call<void>("push", reaction.emoji);
                }
            }
            return people;
        }

        void action(const std::string& name, const std::string& key, const std::string& text) {
            using namespace handlers;
            if (name == "diagnosticReport")
                send_diagnostic_report(key, text);
            else if (name == "mobileFeed")
                show_mobile_feed();
            else if (name == "serverPreview")
                directory_.preview_server(parse_id<ServerId>(key));
            else if (name == "streamPreview")
                request_stream_preview(key, text);
            else if (name == "monitorPreview")
                request_stream_preview(key, text, true);
            else if (name == "activityPreview") {
                const auto separator = text.find(':');
                if (separator != std::string::npos && separator > 0)
                    request_stream_preview(key, text.substr(separator + 1), false, text.substr(0, separator));
            } else if (name == "accountSettings") {
                account_settings_.show(key == "open");
            } else if (name == "accountTag") {
                const auto server = parse_id<ServerId>(key);
                if (server || key == "0")
                    account_settings_.select_tag(server);
            } else if (name == "unlinkTelegram") {
                account_settings_.unlink_telegram();
            } else if (name == "admin")
                server_action(directory_, users_, key, text);
            else if (name == "link") {
                if (auto host = messages::link_host(text)) {
                    auto data = val::object();
                    data.set("host", *host);
                    data.set("url", text);
                    emit("link", data);
                }
            } else if (name == "forward")
                forward_messages(key, text);
            else if (name == "muteSoundboard") {
                if (auto user = parse_id<UserId>(key))
                    board_.set_user_muted(*user, text == "1");
            } else if (name == "poke") {
                if (auto user = parse_id<UserId>(key))
                    poke_user(*user, text);
            } else if (name == "memberRoles") {
                if (auto user = parse_id<UserId>(key);
                    user && directory_.selection().server == parse_id<ServerId>(text))
                    show_member_roles(*user);
            } else if (name.starts_with("rooms:")) {
                if (name == "rooms:space.open") {
                    const auto channel = parse_id<ChannelId>(text);
                    if (!channel || directory_.selection().server != parse_id<ServerId>(key) ||
                        !directory_.channel(*channel))
                        return;
                    space_server_ = directory_.selection().server;
                    space_channel_ = channel;
                    update_permissions();
                    gateway_.watch_space(channel);
                }
                if (name == "rooms:space.leave") {
                    space_server_.reset();
                    space_channel_.reset();
                    update_permissions();
                    gateway_.watch_space(std::nullopt);
                }
                activities_.action(name.substr(6), key, text);
            } else if (name == "sounds")
                board_.refresh();
            else if (name == "soundUpload")
                board_.upload(key, text);
            else if (name == "soundStop")
                board_.stop();
            else if (name == "soundPlay" || name == "soundPreview" || name == "soundRemove") {
                std::int64_t sound = 0;
                if (std::from_chars(key.data(), key.data() + key.size(), sound).ec != std::errc{} || sound <= 0)
                    return;
                if (name == "soundPlay")
                    board_.play(sound);
                else if (name == "soundRemove")
                    board_.remove(sound);
                else
                    board_.preview(sound);
            } else if (name == "gifs")
                messages_.refresh_gifs();
            else if (name == "cancelGifUpload")
                messages_.cancel_gif_upload();
            else if (name == "saveGif") {
                if (auto id = parse_id<AttachmentId>(key))
                    messages_.save_gif(*id);
            } else if (name == "sendGif" || name == "removeGif" || name == "fetchGif" || name == "cancelGif") {
                if (auto id = parse_id<GifId>(key)) {
                    if (name == "sendGif")
                        messages_.send_gif(*id);
                    else if (name == "removeGif")
                        messages_.remove_gif(*id);
                    else {
                        const bool preview = text != "source";
                        if (name == "fetchGif")
                            messages_.fetch_gif(*id, preview);
                        else
                            messages_.cancel_gif(*id, preview);
                    }
                }
            } else if (name == "nextThread") {
                messages_.open_next_unread_thread();
            } else if (name == "muteDirect") {
                if (auto peer = parse_id<UserId>(key); peer && *peer != self_) {
                    messages_.mute(*peer, text == "1");
                    if (messages_.open_peer() == peer)
                        show_messages();
                }
            } else if (name == "home") {
                directory_.select_server(std::nullopt);
                messages_.close();
                show_directs();
            } else if (name == "direct" || name == "block" || name == "unblock" || name == "callDirect" ||
                       name == "kick" || name == "invite" || name == "inviteToCall") {
                const auto peer = parse_id<UserId>(key);
                if (!peer)
                    return;
                if (name == "direct")
                    messages_.open_direct(*peer);
                else if (name == "block")
                    messages_.block(*peer);
                else if (name == "unblock")
                    messages_.unblock(*peer);
                else if (name == "inviteToCall")
                    invite_to_call(*peer);
                else if (name == "invite")
                    directory_.invite_user(*peer, val::global("location")["origin"].as<std::string>());
                else if (name == "kick")
                    directory_.kick_member(*peer);
                else
                    calls_.start_direct(*peer);
            } else if (name == "group" || name == "callGroup") {
                if (auto id = parse_id<ConversationId>(key)) {
                    if (name == "group")
                        messages_.open_group(*id);
                    else
                        calls_.start(*id);
                }
            } else if (name == "clearGroupHistory") {
                const auto id = parse_id<ConversationId>(key);
                if (!id || messages_.group_history_clearing())
                    return;
                const auto& groups = messages_.groups();
                const auto group = std::ranges::find(groups, *id, &PrivateConversation::id);
                if (group == groups.end() || group->peer_id)
                    return;
                group_history_error_.clear();
                messages_.clear_group_history(*id);
            } else if (name == "createGroup" || name == "addGroup") {
                std::vector<UserId> people;
                for (auto part : std::views::split(key, ',')) {
                    if (auto id = parse_id<UserId>(std::string(part.begin(), part.end())))
                        people.push_back(*id);
                }
                if (name == "addGroup")
                    messages_.add_group_members(people);
                else
                    messages_.create_group(people, text);
            } else if (name == "renameGroup")
                messages_.rename_group(text);
            else if (name == "leaveGroup")
                messages_.leave_group();
            else if (name == "accept" || name == "decline") {
                if (auto id = parse_id<PrivateCallId>(key)) {
                    if (name == "accept")
                        calls_.accept(*id);
                    else
                        calls_.decline(*id);
                }
            } else if (name == "searchInviteUsers")
                directory_.search_users(text);
            else if (name == "loadOwnInvite")
                directory_.server_invites().load_own();
            else if (name == "cancelUserInvites") {
                directory_.cancel_user_invites();
                directory_.search_users("");
            } else if (name == "findUser") {
                const auto serial = ++user_search_;
                api_.users_list({.body = {.query = text, .limit = handlers::defaults::kUserFilterLimit}},
                                [this, serial, alive = std::weak_ptr(alive_)](const auto& result) {
                                    if (alive.expired() || serial != user_search_)
                                        return;
                                    if (!result)
                                        return failed(result.error());
                                    users_.offer(*result);
                                    auto rows = val::array();
                                    unsigned index = 0;
                                    for (const auto& person : *result) {
                                        if (!person.id || *person.id == self_)
                                            continue;
                                        auto row = val::object();
                                        row.set("id", std::to_string(person.id->value));
                                        row.set("name", label(*person.id));
                                        row.set("username", person.username.value);
                                        decorate_profile(row, person);
                                        rows.set(index++, row);
                                    }
                                    emit("foundUsers", rows);
                                });
            } else if (name == "createServer") {
                const auto options = val::global("JSON").call<val>("parse", key);
                directory_.create_server(text,
                                         options["description"].as<std::string>(),
                                         options["username"].as<std::string>());
            } else if (name == "acceptInvite")
                directory_.accept_invite(text, val::global("location")["origin"].as<std::string>());
            else if (name == "previewInvite")
                directory_.preview_invite(text, val::global("location")["origin"].as<std::string>());
            else if (name == "inviteCard") {
                const auto code =
                    directory::Directory::invite_code(key, val::global("location")["origin"].as<std::string>());
                if (code) {
                    const std::string key_code(*code);
                    std::erase(message_invite_cards_, key_code);
                    message_invite_cards_.push_back(key_code);
                    if (message_invite_cards_.size() > 64)
                        message_invite_cards_.pop_front();
                    // The shared directory handles the freshness window and retries on hover.
                    directory_.load_invite_card(*code);
                }
                show_message_invite_cards();
            } else if (name == "previewThumbnail") {
                if (auto id = parse_id<AttachmentId>(key);
                    id && !text.empty() && text.size() <= 20 &&
                    std::ranges::all_of(text, [](unsigned char c) { return c >= '0' && c <= '9'; }))
                    preview_thumbnail(*id, text);
            } else if (name == "findServer")
                directory_.search_servers(text);
            else if (name == "publicServer") {
                if (auto id = parse_id<ServerId>(key))
                    directory_.join_server(*id);
            } else if (name == "leaveServer") {
                if (auto id = directory_.selection().server)
                    directory_.leave_server(*id);
            } else if (name == "renameServer")
                directory_.rename_server(text);
            else if (name == "describeServer")
                directory_.describe_server(text);
            else if (name == "createInvite")
                directory_.server_invites().create();
            else if (name == "invites")
                directory_.server_invites().load();
            else if (name == "revokeInvite")
                directory_.server_invites().remove(key);
            else if (name == "createChannel")
                directory_.create_channel(text,
                                          key == "voice"   ? ChannelKind::Voice
                                          : key == "space" ? ChannelKind::Space
                                                           : ChannelKind::Text);
            else if (name == "renameChannel" || name == "deleteChannel") {
                if (auto id = parse_id<ChannelId>(key)) {
                    if (name == "renameChannel")
                        directory_.rename_channel(*id, text);
                    else
                        directory_.delete_channel(*id);
                }
            } else if (name == "search")
                messages_.search(text);
            else if (name == "moreResults")
                messages_.more_results();
            else if (name == "pins")
                messages_.refresh_pins(key == "more");
            else if (name == "editLast")
                messages_.edit_last();
            else if (name == "typing")
                messages_.typing(key == "1");
            else if (name == "compose")
                messages_.compose_new();
            else if (name == "latest")
                messages_.latest();
            else if (name == "closeThread")
                messages_.close_thread();
            else if (name == "detach") {
                if (auto id = parse_id<AttachmentId>(key))
                    messages_.detach(id->value);
            } else if (name == "cancelDownload") {
                if (auto id = parse_id<AttachmentId>(key))
                    messages_.cancel(*id, false);
            } else if (name == "download" || name == "preview") {
                if (auto id = parse_id<AttachmentId>(key)) {
                    const auto source = messages_.attachment_source(*id);
                    if (source)
                        messages_.save(*id,
                                       name == "preview" ? "preview:" + key + ":" + text
                                                         : "download:" + source->attachment.filename);
                }
            } else if (auto id = parse_id<MessageId>(key)) {
                if (name == "edit")
                    messages_.edit(*id, text);
                else if (name == "beginEdit")
                    messages_.begin_edit(*id);
                else if (name == "delete")
                    messages_.remove(*id);
                else if (name == "reply")
                    messages_.reply(*id, text);
                else if (name == "pin")
                    messages_.pin(*id, text == "1");
                else if (name == "react" || name == "unreact")
                    messages_.react(*id, text, name == "react");
                else if (name == "seen")
                    messages_.seen(*id);
                else if (name == "thread")
                    messages_.open_thread(*id);
                else if (name == "jump")
                    messages_.jump(*id);
            }
        }

    private:
        void forward_messages(const std::string& keys, const std::string& destination) {
            using namespace handlers;
            // The core ignores commands during restore. Release the dialog for a retry.
            if (!messages_.live() || messages_.restored() || messages_.ended()) {
                emit("forwardResult", val(false));
                return;
            }
            MessageLocation target{};
            const auto address = std::string_view(destination);
            if (address.starts_with("dm:"))
                target.user_id = parse_id<UserId>(destination.substr(3));
            else if (address.starts_with("group:"))
                target.conversation_id = parse_id<ConversationId>(destination.substr(6));
            else {
                target.server_id = directory_.selection().server;
                target.channel_id = parse_id<ChannelId>(destination);
            }
            std::vector<MessageId> ids;
            for (auto part : std::views::split(keys, ',')) {
                if (auto id = parse_id<MessageId>(std::string(part.begin(), part.end())))
                    ids.push_back(*id);
            }
            messages_.forward(messages_.location(), target, std::move(ids));
        }

        void request_stream_preview(const std::string& key,
                                    const std::string& request,
                                    bool monitor = false,
                                    std::string activity = {}) {
            const auto server = directory_.selection().server;
            std::optional<Rooms::Monitor> screen;
            if (monitor && space_channel_) {
                int object = 0;
                const auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), object);
                if (error == std::errc{} && end == key.data() + key.size() && object > 0)
                    screen = activities_.monitor(object);
                if (screen)
                    activity = screen->activity;
            }
            const auto channel = screen ? std::optional(screen->channel) : parse_id<handlers::ChannelId>(key);
            const auto id = parse_id<handlers::UserId>(request.substr(0, request.find(':')));
            const auto* room = channel ? rooms_.room(*channel) : nullptr;
            auto reply = [alive = std::weak_ptr(alive_), request](const std::string& peer, const std::string& token) {
                if (alive.expired())
                    return;
                auto result = val::object();
                result.set("request", request);
                result.set("peer", peer);
                result.set("token", token);
                emit("streamPreview", result);
            };
            if (server && channel && id && room && room->server_id == *server) {
                const bool allowed =
                    monitor ? screen && space_channel_ &&
                                  (screen->user == id ||
                                   (!screen->activity.empty() &&
                                    std::ranges::find(screen->producers, *id) != screen->producers.end())) &&
                                  directory_.has_permission(handlers::Permission::ViewChannel, *space_channel_)
                            : directory_.is_voice_channel(*channel) &&
                                  directory_.has_permission(handlers::Permission::ViewChannel, *channel) &&
                                  directory_.has_permission(handlers::Permission::Connect, *channel) &&
                                  rooms_.shows_listed_member(*room, *id);
                if (!allowed)
                    return reply({}, {});
                for (const auto& peer : room->peers) {
                    if (peer.user.id != *id || peer.id.value.empty() ||
                        (activity.empty() &&
                         std::ranges::find(peer.publishing, handlers::ConnectionId::Screen) == peer.publishing.end()))
                        continue;
                    const handlers::LiveKitPreviewRequest target{
                        .target_user_id = *id,
                        .target_peer_id = peer.id,
                        .activity_id = activity.empty() ? std::nullopt : std::optional(activity)};
                    auto done = [reply = std::move(reply), peer_id = peer.id.value](const auto& result) {
                        reply(peer_id, result ? result->token : std::string{});
                    };
                    if (screen)
                        api_.space_room_preview_token({*server, *space_channel_, screen->room, target},
                                                      std::move(done));
                    else
                        api_.livekit_preview_token({*server, *channel, target}, std::move(done));
                    return;
                }
            }
            reply({}, {});
        }

        void poke_user(handlers::UserId id, const std::string& message) {
            const auto server = directory_.selection().server;
            if (server && id != self_) {
                for (const auto& [channel, room] : rooms_.rooms()) {
                    if (room.server_id != *server || !directory_.is_voice_channel(channel) ||
                        !directory_.has_permission(handlers::Permission::ViewChannel, channel) ||
                        !rooms_.shows_listed_member(room, id) ||
                        std::ranges::none_of(room.peers, [id](const auto& peer) { return peer.user.id == id; }))
                        continue;
                    api_.poke_user(
                        {.server_id = *server,
                         .channel_id = channel,
                         .body = {.user_id = id, .message = message.empty() ? std::nullopt : std::optional(message)}},
                        [alive = std::weak_ptr(alive_)](const auto& result) {
                            if (!alive.expired())
                                emit("pokeResult", val(static_cast<bool>(result)));
                        });
                    return;
                }
            }
            emit("pokeResult", val(false));
        }

        std::string active_chat() const {
            if (auto channel = messages_.open_channel())
                return std::to_string(channel->value);
            if (auto peer = messages_.open_peer())
                return "dm:" + std::to_string(peer->value);
            if (auto group = messages_.open_group())
                return "group:" + std::to_string(group->value);
            return {};
        }

        std::string label(handlers::UserId id) {
            const auto* user = users_.find(id);
            if (!user)
                users_.want(id);
            return user ? directory::display_label(user->display_name.as_optional().value_or(""), user->username.value)
                        : std::to_string(id.value);
        }

        void preview_fields(val& row, const std::optional<handlers::MessagePreview>& preview) {
            if (!preview) {
                row.set("author", std::string{});
                row.set("preview", std::string{});
                row.set("timestamp", std::string{});
                return;
            }
            const auto* author_profile = users_.find(preview->author_id);
            if (preview->author_id == self_)
                row.set("own", true);
            else if (author_profile)
                row.set("author",
                        directory::display_label(author_profile->display_name.as_optional().value_or(""),
                                                 author_profile->username.value));
            else
                row.set("unknownAuthor", true);
            if (preview->kind)
                row.set("notice", message_notice(*preview->kind));
            else if (gifs::linked(preview->content))
                row.set("notice", std::string("gif"));
            else {
                row.set("preview", messages::to_plain(preview->content));
                row.set("hasAttachments", preview->has_attachments);
            }
            row.set("timestamp", preview->created_at);
        }

        static std::string status_name(handlers::UserStatus status) {
            switch (status) {
                case handlers::UserStatus::Online:
                    return "online";
                case handlers::UserStatus::Dnd:
                    return "dnd";
                case handlers::UserStatus::Offline:
                    return "offline";
                case handlers::UserStatus::Invisible:
                    return "invisible";
                case handlers::UserStatus::Unknown:
                    return "unknown";
            }
            return "unknown";
        }

        void show_directs() {
            auto rows = val::array();
            unsigned i = 0;
            auto add = [&](std::string id,
                           std::string name,
                           bool unread,
                           bool blocked,
                           const handlers::User* profile = nullptr,
                           handlers::UserStatus status = handlers::UserStatus::Offline,
                           const std::optional<handlers::MessagePreview>& preview = {},
                           std::int64_t last_message_id = 0) {
                auto row = val::object();
                row.set("id", id);
                row.set("name", name);
                row.set("unread", unread);
                row.set("blocked", blocked);
                row.set("savedMessages", id == "dm:" + std::to_string(self_.value));
                row.set("lastMessageId", std::to_string(last_message_id));
                preview_fields(row, preview);
                if (profile) {
                    row.set("username", profile->username.value);
                    decorate_profile(row, *profile);
                    row.set("status", status_name(status));
                }
                rows.set(i++, row);
                return row;
            };
            const auto& directs = messages_.conversations();
            const auto saved = std::ranges::find(directs, self_, &handlers::DirectConversation::user_id);
            add("dm:" + std::to_string(self_.value),
                "Избранное",
                false,
                false,
                nullptr,
                handlers::UserStatus::Offline,
                saved == directs.end() ? std::nullopt : saved->last_message,
                saved == directs.end() ? 0 : saved->last_message_id);
            for (const auto& dm : messages_.conversations()) {
                if (dm.user_id == self_)
                    continue;
                const auto* user = users_.find(dm.user_id);
                auto row = add("dm:" + std::to_string(dm.user_id.value),
                               label(dm.user_id),
                               messages_.unread(dm.user_id),
                               messages_.blocked(dm.user_id),
                               user,
                               users_.status(dm.user_id),
                               dm.last_message,
                               dm.last_message_id);
                row.set("muted", messages_.muted(dm.user_id));
            }
            for (const auto& group : messages_.groups()) {
                if (group.peer_id)
                    continue;
                auto name = group.name.value_or("");
                if (name.empty())
                    for (auto id : group.user_ids)
                        if (id != self_) {
                            if (!name.empty())
                                name += ", ";
                            name += label(id);
                        }
                auto row = add("group:" + std::to_string(group.id.value),
                               name.empty() ? "Группа" : name,
                               group.last_message_id > group.last_read_id,
                               false,
                               nullptr,
                               handlers::UserStatus::Offline,
                               group.last_message,
                               group.last_message_id);
                auto members = val::array();
                unsigned index = 0;
                for (auto id : group.user_ids) {
                    auto person = val::object();
                    person.set("id", std::to_string(id.value));
                    person.set("name", label(id));
                    person.set("status", status_name(users_.status(id)));
                    person.set("blocked", messages_.blocked(id));
                    if (const auto* user = users_.find(id))
                        member_profile(person, *user);
                    members.set(index++, person);
                }
                row.set("groupName", group.name.value_or(""));
                row.set("groupSaving", messages_.open_group() == group.id && messages_.group_saving());
                row.set("members", members);
            }
            emit("directs", rows);
        }

        void show_group_history(bool persist) {
            if (persist && !messages_.group_history_clearing() && group_history_error_.empty()) {
                auto cutoffs = val::object();
                for (const auto& [id, cutoff] : messages_.cleared_groups())
                    cutoffs.set(std::to_string(id.value), std::to_string(cutoff));
                store_group_history(std::to_string(self_.value).c_str(), cutoffs.as_handle());
            }
            auto state = val::object();
            state.set("clearing", messages_.group_history_clearing());
            state.set("failed", !group_history_error_.empty());
            if (!group_history_error_.empty())
                state.set("message", group_history_error_);
            emit("groupHistory", std::move(state));
        }

        void show_mobile_feed() {
            auto result = val::object();
            auto channels = val::object();
            auto servers = val::object();
            const auto card = [this](const handlers::ChannelRead& read, bool unread) {
                auto row = val::object();
                row.set("lastMessageId", std::to_string(read.last_message_id));
                row.set("unread", unread);
                preview_fields(row, read.last_message);
                return row;
            };
            for (const auto& [server, reads] : messages_.channel_reads()) {
                const handlers::ChannelRead* newest = nullptr;
                for (const auto& read : reads) {
                    if (read.thread_root_id)
                        continue;
                    if (!newest || read.last_message_id > newest->last_message_id)
                        newest = &read;
                    if (server == directory_.selection().server)
                        channels.set(std::to_string(read.channel_id.value),
                                     card(read, messages_.unread(read.channel_id)));
                }
                if (newest)
                    servers.set(std::to_string(server.value),
                                card(*newest, messages_.unread_servers().contains(server)));
            }
            result.set("servers", servers);
            result.set("channels", channels);
            emit("mobileFeed", result);
        }

        void show_reads() {
            auto rows = val::array();
            unsigned i = 0;
            for (const auto& channel : directory_.channels()) {
                if (messages_.unread(channel.id))
                    rows.set(i++, std::to_string(channel.id.value));
            }
            emit("unread", rows);
            auto servers = val::array();
            int j = 0;
            for (auto id : messages_.unread_servers()) servers.set(j++, std::to_string(id.value));
            emit("unreadServers", servers);
            show_directs();
        }

        // A newly opened timeline can bypass listener.composer when the old
        // draft was empty. Include access in the history snapshot as well.
        val writing_state() const {
            auto state = val::object();
            const auto peer = messages_.open_peer();
            const char* access = !messages_.live()                  ? "pending"
                                 : messages_.denied()               ? "readOnly"
                                 : messages_.restored()             ? "pending"
                                 : peer && messages_.blocked(*peer) ? "blocked"
                                                                    : "ready";
            state.set("channel", active_chat());
            state.set("access", std::string(access));
            state.set("sending", messages_.sending() == messages::Messages::Sending::Sending);
            state.set("cooling", messages_.sending() == messages::Messages::Sending::Cooling);
            return state;
        }

        void show_composer() {
            auto data = val::object();
            auto rows = val::array();
            unsigned i = 0;
            for (const auto& item : messages_.uploads()) {
                auto row = val::object();
                row.set("id", std::to_string(item.id));
                row.set("name", item.name);
                row.set("size", static_cast<double>(item.size));
                row.set("ready", item.state == messages::Messages::UploadState::Ready);
                row.set("progress", item.size > 0 ? static_cast<double>(item.sent) / item.size : 0.0);
                row.set("failed", item.state == messages::Messages::UploadState::Failed);
                rows.set(i++, row);
            }
            data.set("uploads", rows);
            data.set("maxUploads", static_cast<unsigned>(messages::Messages::kMaxUploads));
            if (messages_.composing() != messages::Messages::Composing::New) {
                const auto& target = messages_.aimed();
                data.set("target", message_row(target));
                data.set("editing", messages_.composing() == messages::Messages::Composing::Edit);
                if (const auto& quote = messages_.aimed_quote())
                    data.set("quote", *quote);
            }
            data.set("channel", active_chat());
            emit("composer", data);
        }

        std::string call_title(const handlers::PrivateCall& call) {
            for (const auto& group : messages_.groups())
                if (group.id == call.conversation_id && group.name && !group.name->empty())
                    return *group.name;
            std::vector<std::string> names;
            std::string title;
            const auto collect = [&](handlers::UserId id) {
                if (id == self_)
                    return;
                if (!users_.find(id)) {
                    users_.want(id);
                    return;
                }
                auto name = label(id);
                if (std::ranges::find(names, name) != names.end())
                    return;
                if (!title.empty())
                    title += ", ";
                title += name;
                names.push_back(std::move(name));
            };
            for (const auto id : call.participant_ids) collect(id);
            for (const auto id : call.ringing_user_ids) collect(id);
            return title;
        }

        void show_calls() {
            const auto active = calls_.active();
            auto state = val::object();
            state.set("pending", calls_.pending());
            state.set("ringing", active && active->state == handlers::PrivateCallState::Ringing);
            if (active) {
                state.set("id", std::to_string(active->id.value));
                state.set("conversation", std::to_string(active->conversation_id.value));
                state.set("title", call_title(*active));
                const bool outgoing = active->caller_id == self_ &&
                                      active->state == handlers::PrivateCallState::Ringing &&
                                      !active->ringing_user_ids.empty();
                state.set("outgoingUntil", outgoing ? active->expires_at : std::string{});
                // Session::showCallChat looks for an existing participant before a ringing peer.
                auto peers = val::array();
                unsigned index = 0;
                for (const auto& users : {std::cref(active->participant_ids), std::cref(active->ringing_user_ids)})
                    for (const auto id : users.get())
                        if (id != self_)
                            peers.set(index++, std::to_string(id.value));
                state.set("peers", peers);
            }
            emit("privateCall", state);
            auto rows = val::array();
            unsigned i = 0;
            for (const auto& call : calls_.available()) {
                if (active && call.id == active->id)
                    continue;
                auto row = val::object();
                row.set("id", std::to_string(call.id.value));
                row.set("name", call_title(call));
                row.set("pending", calls_.pending());
                row.set("incoming", std::ranges::find(call.ringing_user_ids, self_) != call.ringing_user_ids.end());
                row.set("expires", call.expires_at);
                rows.set(i++, row);
            }
            emit("incomingCalls", rows);
        }

        void show_invites() {
            const auto make_records = [this](const auto& invites) {
                auto result = val::array();
                unsigned index = 0;
                for (const auto& invite : invites) {
                    auto record = val::object();
                    record.set("code", invite.code);
                    const auto* creator = users_.find(invite.creator_id);
                    if (invite.creator)
                        creator = &directory::newest_profile(*invite.creator, creator);
                    record.set("creatorName",
                               creator ? directory::display_label(creator->display_name.as_optional().value_or(""),
                                                                  creator->username.value)
                                       : label(invite.creator_id));
                    record.set("creatorUsername", creator ? creator->username.value : std::string{});
                    record.set("createdAt", invite.created_at);
                    record.set("expiresAt", invite.expires_at.as_optional().value_or(""));
                    record.set("maxUses", invite.max_uses.as_optional().value_or(""));
                    record.set("usesCount", invite.uses_count);
                    const auto target = invite.target_channel_id.as_optional();
                    record.set("targetChannelId", target ? std::to_string(target->value) : std::string{});
                    record.set("status", std::string(handlers::to_string(invite.status)));
                    record.set("usageCountSince", invite.usage_count_since);
                    record.set("greeting", invite.greeting && *invite.greeting ? **invite.greeting : std::string{});
                    record.set("appearanceAccent",
                               invite.appearance_accent ? invite.appearance_accent->as_optional().value_or("")
                                                        : std::string{});
                    record.set("appearanceEffect",
                               invite.appearance_effect ? invite.appearance_effect->as_optional().value_or("")
                                                        : std::string{});
                    record.set("appearanceFrame",
                               invite.appearance_frame ? invite.appearance_frame->as_optional().value_or("")
                                                       : std::string{});
                    record.set("appearanceFont",
                               invite.appearance_font ? invite.appearance_font->as_optional().value_or("")
                                                      : std::string{});
                    record.set("coverUrl", invite.cover_url && *invite.cover_url ? **invite.cover_url : std::string{});
                    record.set("canRevoke",
                               invite.creator_id == self_ ||
                                   directory_.has_permission(handlers::Permission::ManageInvites));
                    result.set(index++, record);
                }
                return result;
            };
            const auto can_manage = directory_.has_permission(handlers::Permission::ManageInvites);
            const auto& invites = directory_.server_invites();
            const auto all_records = can_manage ? make_records(invites.all_invites().items) : val::array();
            const auto own_records = make_records(invites.own_invites().items);
            auto data = val::object();
            const auto selected = directory_.selection().server;
            data.set("server", selected ? std::to_string(selected->value) : std::string{});
            data.set("created", invites.created_code());
            data.set("ownServerTime", invites.own_invites().server_time);
            data.set("allServerTime", can_manage ? invites.all_invites().server_time : std::string{});
            data.set("allRecords", all_records);
            data.set("ownRecords", own_records);
            const auto& appearance = invites.invite_template();
            auto template_data = val::object();
            template_data.set("greeting", appearance.greeting.value_or(std::string{}));
            template_data.set("appearanceAccent", appearance.appearance_accent.value_or(std::string{}));
            template_data.set("appearanceEffect",
                              appearance.appearance_effect ? appearance.appearance_effect->as_optional().value_or("")
                                                           : std::string{});
            template_data.set("appearanceFrame",
                              appearance.appearance_frame ? appearance.appearance_frame->as_optional().value_or("")
                                                          : std::string{});
            template_data.set("appearanceFont",
                              appearance.appearance_font ? appearance.appearance_font->as_optional().value_or("")
                                                         : std::string{});
            const auto& cover = invites.template_cover();
            if (!cover.empty()) {
                auto pixels = val(
                    emscripten::typed_memory_view(cover.size(), reinterpret_cast<const unsigned char*>(cover.data())));
                template_data.set("coverBytes", pixels.call<val>("slice"));
            }
            template_data.set("hasCover", appearance.cover_revision.has_value());
            data.set("template", template_data);
            data.set("templateLoading", invites.template_loading());
            data.set("templateError", invites.template_failure() ? invites.template_failure()->message : std::string{});
            auto invite_error = invites.appearance_error();
            if (invite_error.empty())
                if (const auto problem = invites.problem())
                    switch (*problem) {
                        case directory::Problem::InvitesFailed:
                            invite_error = "Не удалось загрузить приглашения. Попробуйте ещё раз.";
                            break;
                        case directory::Problem::CreateInviteFailed:
                            invite_error = "Не удалось создать приглашение. Попробуйте ещё раз.";
                            break;
                        case directory::Problem::DeleteInviteFailed:
                            invite_error = "Не удалось отозвать приглашение. Попробуйте ещё раз.";
                            break;
                        case directory::Problem::InviteLimitReached:
                            invite_error = "Достигнут лимит приглашений. Отзовите приглашение перед созданием нового.";
                            break;
                        case directory::Problem::InvitesDenied:
                            invite_error = "Недостаточно прав для управления приглашениями.";
                            break;
                        default:
                            break;
                    }
            data.set("inviteError", invite_error);
            data.set("busy", invites.pending() || invites.own_loading());
            if (const auto* server = directory_.document())
                data.set("memberCount", static_cast<double>(server->members.size()));
            emit("invites", data);
        }

        static void fill_invite(val& data, const handlers::InvitePreview& preview) {
            data.set("name", preview.server_name);
            data.set("description", preview.server_description.as_optional().value_or(""));
            data.set("avatar", preview.avatar_url.as_optional().value_or(""));
            data.set("online", static_cast<double>(preview.online_count));
            data.set("members", static_cast<double>(preview.member_count));
            if (preview.greeting)
                data.set("greeting", preview.greeting->as_optional().value_or(""));
            if (preview.cover_url)
                data.set("cover", preview.cover_url->as_optional().value_or(""));
            if (preview.appearance_accent)
                data.set("accent", preview.appearance_accent->as_optional().value_or(""));
            if (preview.appearance_effect)
                data.set("profileEffect", preview.appearance_effect->as_optional().value_or(""));
            if (preview.appearance_frame)
                data.set("profileFrame", preview.appearance_frame->as_optional().value_or(""));
            if (preview.appearance_font)
                data.set("displayNameFont", preview.appearance_font->as_optional().value_or(""));
        }

        void show_invite_preview() {
            const auto& preview = directory_.invite_preview();
            auto data = val::object();
            data.set("loading", directory_.invite_preview_loading());
            if (const auto problem = directory_.invite_preview_problem()) {
                using Problem = directory::InvitePreviewProblem;
                switch (*problem) {
                    case Problem::Invalid:
                        data.set("problem", "invalid");
                        break;
                    case Problem::Expired:
                        data.set("problem", "expired");
                        break;
                    case Problem::Exhausted:
                        data.set("problem", "exhausted");
                        break;
                    case Problem::Unavailable:
                        data.set("problem", "unavailable");
                        break;
                }
            } else if (preview)
                fill_invite(data, *preview);
            emit("invitePreview", data);
        }

        void show_message_invite_cards() {
            using State = directory::InviteCards::State;
            auto rows = val::array();
            unsigned index = 0;
            for (const auto& code : message_invite_cards_) {
                const auto* card = directory_.invite_card(code);
                if (!card)
                    continue;
                auto row = val::object();
                row.set("code", code);
                const char* state = "loading";
                switch (card->state) {
                    case State::Loading:
                        state = "loading";
                        break;
                    case State::Ready:
                        state = "ready";
                        break;
                    case State::Invalid:
                        state = "invalid";
                        break;
                    case State::Expired:
                        state = "expired";
                        break;
                    case State::Exhausted:
                        state = "exhausted";
                        break;
                    case State::Unavailable:
                        state = "unavailable";
                        break;
                }
                row.set("state", state);
                if (card->preview)
                    fill_invite(row, *card->preview);
                rows.set(index++, std::move(row));
            }
            emit("inviteCards", std::move(rows));
        }

        void preview_thumbnail(handlers::AttachmentId id, std::string_view nonce) {
            const auto source = messages_.attachment_source(id);
            if (!source || source->attachment.kind == handlers::AttachmentKind::File)
                return;
            const auto save_to = "preview:thumb:" + std::to_string(id.value) + ":" + std::string(nonce);
            std::visit(
                [this, &save_to](const auto& request) {
                    using Request = std::decay_t<decltype(request)>;
                    if constexpr (std::is_same_v<Request, handlers::ChannelAttachmentGet>) {
                        api_.channel_attachment_preview_get({.server_id = request.server_id,
                                                             .channel_id = request.channel_id,
                                                             .attachment_id = request.attachment_id},
                                                            [](const auto&) {},
                                                            {.bearer_token = std::nullopt, .save_to = save_to});
                    } else if constexpr (std::is_same_v<Request, handlers::DmAttachmentGet>) {
                        api_.dm_attachment_preview_get(
                            {.user_id = request.user_id, .attachment_id = request.attachment_id},
                            [](const auto&) {},
                            {.bearer_token = std::nullopt, .save_to = save_to});
                    } else if constexpr (std::is_same_v<Request, handlers::ConversationAttachmentGet>) {
                        api_.conversation_attachment_preview_get(
                            {.conversation_id = request.conversation_id, .attachment_id = request.attachment_id},
                            [](const auto&) {},
                            {.bearer_token = std::nullopt, .save_to = save_to});
                    }
                },
                source->request);
        }

        void show_invite_users() {
            auto rows = val::array();
            unsigned i = 0;
            for (const auto& person : directory_.invitable()) {
                if (!person.id)
                    continue;
                auto row = val::object();
                const auto& user = directory::newest_profile(person, users_.find(*person.id));
                row.set("id", std::to_string(person.id->value));
                row.set("name",
                        directory::display_label(user.display_name.as_optional().value_or(""), user.username.value));
                row.set("username", user.username.value);
                decorate_profile(row, user);
                row.set("invitePending", directory_.user_invite_pending(*person.id));
                row.set("inviteSent", directory_.user_invite_sent(*person.id));
                rows.set(i++, row);
            }
            auto data = val::object();
            const auto selected = directory_.selection().server;
            data.set("server", selected ? std::to_string(selected->value) : std::string{});
            data.set("searched", directory_.searched());
            data.set("users", rows);
            emit("inviteUsers", data);
        }

        void show_public() {
            auto rows = val::array();
            unsigned i = 0;
            for (const auto& server : directory_.public_servers()) {
                auto row = val::object();
                row.set("id", std::to_string(server.id.value));
                row.set("name", server.name);
                row.set("avatar", server.avatar_url.as_optional().value_or(""));
                row.set("description", server.description.as_optional().value_or(""));
                row.set("username", server.username);
                row.set("members", static_cast<double>(server.member_count));
                rows.set(i++, row);
            }
            auto data = val::object();
            data.set("servers", rows);
            data.set("busy", directory_.discovery_busy());
            std::string reason;
            if (const auto problem = directory_.discovery_problem()) {
                switch (*problem) {
                    case directory::Problem::PublicServerUnavailable:
                        reason = "unavailable";
                        break;
                    case directory::Problem::MembershipLimit:
                        reason = "limit";
                        break;
                    case directory::Problem::SearchServersFailed:
                        reason = "search";
                        break;
                    default:
                        reason = "join";
                        break;
                }
            }
            data.set("problem", reason);
            emit("publicServers", data);
        }

        void show_discovery() {
            auto collect = [this](const auto& entries) {
                auto rows = val::array();
                unsigned i = 0;
                for (const auto& message : entries) rows.set(i++, message_row(message));
                return rows;
            };
            auto data = val::object();
            data.set("results", collect(messages_.results()));
            data.set("pins", collect(messages_.pins()));
            data.set("searching", messages_.searching() == messages::History::Loading);
            data.set("searchFailed", messages_.searching() == messages::History::Failed);
            data.set("loadingPins", messages_.loading_pins() == messages::History::Loading);
            data.set("pinsFailed", messages_.loading_pins() == messages::History::Failed);
            data.set("morePins", messages_.more_pins_available());
            data.set("moreResults", messages_.more_results_available());
            data.set("channel", active_chat());
            emit("discovery", data);
        }

        messages::Messages::Listener message_listener() {
            messages::Messages::Listener listener{};
            listener.conversation = [this] { show_messages(); };
            listener.composer = [this] {
                show_composer();
                emit("writing", writing_state());
            };
            listener.sent = [this] { emit("sent", val(active_chat())); };
            listener.send_failed = [this](auto problem) {
                // A failed call invitation also reports Refused, but it does not belong to this composer.
                if (problem == messages::Messages::Problem::Refused)
                    emit("refused", val(active_chat()));
                emit("sendFailed", val("Не удалось отправить сообщение."));
            };
            listener.forwarding = [this] {
                if (messages_.forwarding() == messages::Messages::Forwarding::Failed)
                    emit("forwardResult", val(false));
            };
            listener.forwarded = [] { emit("forwardResult", val(true)); };
            listener.directs = [this] { show_directs(); };
            listener.reads = [this] { show_reads(); };
            listener.blocks = [this] {
                if (messages_.open_peer())
                    emit("writing", writing_state());
                show_directs();
                show_members();
                account_settings_.refresh();
            };
            listener.gif_upload = [this] {
                using Upload = messages::Messages::GifUpload;
                const auto state = messages_.gif_upload();
                const char* status = "idle";
                switch (state) {
                    case Upload::Idle:
                        break;
                    case Upload::Uploading:
                        status = "uploading";
                        break;
                    case Upload::Failed:
                        status = "failed";
                        break;
                    case Upload::TooLarge:
                        status = "tooLarge";
                        break;
                    case Upload::Quota:
                        status = "quota";
                        break;
                    case Upload::Full:
                        status = "full";
                        break;
                    case Upload::Unsupported:
                        status = "unsupported";
                        break;
                }
                auto data = val::object();
                data.set("state", std::string(status));
                data.set("progress", messages_.gif_upload_progress());
                data.set("maxMiB", static_cast<unsigned>(message_config::kFileBytes / (1024 * 1024)));
                emit("gifUpload", data);
            };
            listener.gifs = [this] {
                auto rows = val::array();
                unsigned i = 0;
                for (const auto& gif : messages_.gifs()) {
                    auto row = val::object();
                    row.set("id", std::to_string(gif.id.value));
                    if (gif.attachment_id)
                        row.set("attachmentId", std::to_string(gif.attachment_id->value));
                    row.set("kind", gif.kind == handlers::SavedGifKind::Gif ? "gif" : "animation");
                    row.set("size", static_cast<double>(gif.size));
                    if (gif.width)
                        row.set("width", static_cast<double>(*gif.width));
                    if (gif.height)
                        row.set("height", static_cast<double>(*gif.height));
                    rows.set(i++, row);
                }
                auto data = val::object();
                data.set("items", rows);
                data.set("loaded", messages_.gifs_loaded());
                emit("gifs", data);
            };
            listener.gif_file = [this](handlers::GifId id, bool preview) {
                auto data = val::object();
                data.set("id", std::to_string(id.value));
                data.set("preview", preview);
                data.set("progress", messages_.gif_progress(id, preview).value_or(-1));
                data.set("ready", !messages_.gif_file(id, preview).empty());
                emit("gifFile", data);
            };
            listener.discovery = [this] { show_discovery(); };
            listener.file = [this](handlers::AttachmentId id, bool preview) {
                if (preview)
                    return;
                auto data = val::object();
                data.set("id", std::to_string(id.value));
                data.set("progress", messages_.progress(id, false).value_or(-1));
                emit("downloadProgress", data);
            };
            listener.incoming = [this](const handlers::Message& message) {
                auto data = message_row(message);
                if (message.server_id && message.channel_id) {
                    data.set("server", std::to_string(message.server_id->value));
                    data.set("target", std::to_string(message.channel_id->value));
                    data.set("notificationType", "channel");
                    if (const auto* server = directory_.document(*message.server_id)) {
                        if (const auto* channel = directory_.server_channel(*message.server_id, *message.channel_id))
                            data.set("notificationTitle", server->name + " - #" + channel->name);
                    }
                } else if (message.recipient_id) {
                    data.set("target", "dm:" + std::to_string(message.author_id.value));
                    data.set("notificationType", "direct");
                } else if (message.conversation_id) {
                    data.set("target", "group:" + std::to_string(message.conversation_id->value));
                    data.set("notificationType", "group");
                    const auto group = std::ranges::find(messages_.groups(),
                                                         *message.conversation_id,
                                                         &handlers::PrivateConversation::id);
                    if (group != messages_.groups().end()) {
                        auto title = group->name.value_or("");
                        if (title.empty()) {
                            for (const auto id : group->user_ids) {
                                if (id == self_)
                                    continue;
                                const auto* user = users_.find(id);
                                const auto name =
                                    user ? directory::display_label(user->display_name.as_optional().value_or(""),
                                                                    user->username.value)
                                         : std::string{};
                                if (name.empty())
                                    continue;
                                if (!title.empty())
                                    title += ", ";
                                title += name;
                            }
                        }
                        if (!title.empty())
                            data.set("notificationTitle", title);
                    }
                }
                data.set("mentioned", notification_mentioned(message));
                const auto* server = message.server_id ? directory_.document(*message.server_id) : nullptr;
                const auto roles = server && server->roles ? std::span<const handlers::ServerRole>(*server->roles)
                                                           : std::span<const handlers::ServerRole>{};
                const auto preview = messages::to_plain(message.content, roles);
                if (gifs::linked(message.content))
                    data.set("notificationPreview", "gif");
                else if (preview.empty())
                    data.set("notificationPreview", "attachment");
                else
                    data.set("notificationText", preview);
                emit("incoming", data);
            };
            listener.typing = [this] {
                auto rows = val::array();
                unsigned i = 0;
                for (auto id : messages_.typists()) rows.set(i++, label(id));
                emit("typists", rows);
            };
            listener.group_opened = [this](auto id) {
                show_directs();
                emit("openGroup", val("group:" + std::to_string(id.value)));
            };
            listener.group_removed = [](auto id) { emit("closeGroup", val("group:" + std::to_string(id.value))); };
            listener.group_history = [this] { show_group_history(true); };
            listener.jumped = [](auto id) { emit("jumped", val(std::to_string(id.value))); };
            listener.notice = [](auto problem) {
                if (problem != messages::Messages::Problem::Refused)
                    emit("error", val(notice_text(messages::to_string(problem))));
            };
            listener.failed = [this](auto problem, const api::Failure& failure) {
                const auto message = notice_text(messages::to_string(problem), &failure);
                if (problem == messages::Messages::Problem::ClearHistoryFailed)
                    group_history_error_ = message;
                else
                    emit("error", val(message));
            };
            return listener;
        }

        void show_servers() {
            auto rows = val::array();
            unsigned index = 0;
            for (const auto& server : directory_.servers()) {
                auto row = val::object();
                row.set("id", std::to_string(server.id.value));
                row.set("name", server.name);
                row.set("avatar", server.avatar_url.as_optional().value_or(""));
                rows.set(index++, std::move(row));
            }
            emit("servers", std::move(rows));
            account_settings_.refresh();
            show_server_activity();
            if (!message_channels_.empty())
                load_channel_cards();
        }

        val voice_members(const handlers::PresenceRoom& room) {
            auto members = val::array();
            for (const auto& peer : room.peers) {
                if (!peer.user.id || !rooms_.shows_listed_member(room, *peer.user.id))
                    continue;
                const auto& user = directory::newest_profile(peer.user, users_.find(*peer.user.id));
                auto person = val::object();
                person.set("id", std::to_string(peer.user.id->value));
                person.set("name",
                           directory::display_label(user.display_name.as_optional().value_or(""), user.username.value));
                person.set("online", true);
                decorate_profile(person, user);
                person.set("camera",
                           std::ranges::find(peer.publishing, handlers::ConnectionId::Camera) != peer.publishing.end());
                person.set("screen",
                           std::ranges::find(peer.publishing, handlers::ConnectionId::Screen) != peer.publishing.end());
                person.set("muted", peer.voice != handlers::VoiceMode::Active);
                person.set("deafened", peer.voice == handlers::VoiceMode::Deafened);
                members.call<void>("push", person);
            }
            return members;
        }

        static int space_count(const handlers::SpaceRoster& roster) {
            int people = static_cast<int>(roster.other_count);
            for (const auto& room : roster.rooms) people += static_cast<int>(room.count);
            return people;
        }

        void show_server_preview() {
            const auto server = directory_.preview_server();
            if (!server || directory_.preview_loading())
                return;
            auto data = val::object(), channels = val::array();
            data.set("server", std::to_string(server->value));
            for (const auto& channel : directory_.preview_channels()) {
                auto row = val::object();
                if (channel.kind == handlers::ChannelKind::Voice) {
                    const auto* room = rooms_.room(channel.id);
                    if (!room || room->server_id != *server)
                        continue;
                    auto people = voice_members(*room);
                    const int count = people["length"].as<int>();
                    if (!count)
                        continue;
                    row.set("count", count);
                    row.set("people", people);
                } else if (channel.kind == handlers::ChannelKind::Space) {
                    const auto it = space_rosters_.entries().find({*server, channel.id});
                    if (it == space_rosters_.entries().end() || !space_count(it->second))
                        continue;
                    auto people = val::array();
                    std::set<handlers::UserId> shown;
                    for (const auto& room : it->second.rooms) {
                        for (const auto id : room.preview_user_ids) {
                            if (shown.size() >= 3 || !shown.insert(id).second)
                                continue;
                            auto person = val::object();
                            person.set("name", label(id));
                            if (const auto* user = users_.find(id))
                                decorate_profile(person, *user);
                            people.call<void>("push", person);
                        }
                    }
                    row.set("space", true);
                    row.set("count", space_count(it->second));
                    row.set("people", people);
                } else
                    continue;
                row.set("name", channel.name);
                channels.call<void>("push", row);
            }
            data.set("channels", channels);
            emit("serverPreview", data);
        }

        void show_server_activity() {
            auto badges = val::object();
            for (const auto& [place, roster] : space_rosters_.entries())
                if (space_count(roster) && directory_.server_channel(place.first, place.second))
                    badges.set(std::to_string(place.first.value), "space");
            for (const auto& [id, activity] : rooms_.server_activity())
                badges.set(std::to_string(id.value),
                           activity == presence::Rooms::Activity::Stream ? "stream" : "voice");
            emit("serverActivity", badges);
            show_server_preview();
        }

        void show_space_rosters() {
            const auto selected = directory_.selection().server;
            auto channels = val::array();
            if (selected) {
                for (const auto& [place, roster] : space_rosters_.entries()) {
                    if (place.first != *selected)
                        continue;
                    const auto* channel = directory_.server_channel(place.first, place.second);
                    if (!channel || channel->kind != handlers::ChannelKind::Space)
                        continue;

                    auto projected = val::object();
                    projected.set("channel", std::to_string(place.second.value));
                    projected.set("otherCount", static_cast<int>(roster.other_count));
                    auto rooms = val::array();
                    for (const auto& room : roster.rooms) {
                        auto item = val::object();
                        item.set("id", static_cast<int>(room.room_id));
                        item.set("name", room.name);
                        item.set("floor", static_cast<int>(room.floor));
                        item.set("count", static_cast<int>(room.count));
                        auto previews = val::array();
                        for (const auto user : room.preview_user_ids)
                            previews.call<void>("push", std::to_string(user.value));
                        item.set("previews", previews);
                        rooms.call<void>("push", item);
                    }
                    projected.set("rooms", rooms);
                    channels.call<void>("push", projected);
                }
            }

            auto state = val::object();
            state.set("server", selected ? std::to_string(selected->value) : std::string{});
            state.set("channels", channels);
            emit("spaceRosters", state);
        }

        void show_presence() {
            show_server_activity();
            if (!message_channels_.empty())
                show_channel_cards();
            if (space_channel_)
                activities_.refresh_monitors();
            const auto server = directory_.selection().server;
            if (!server)
                return;
            const auto now =
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
            auto channels = val::array();
            for (const auto& [channel, room] : rooms_.rooms()) {
                if (room.server_id != *server || !directory_.channel(channel))
                    continue;
                auto item = val::object();
                item.set("id", std::to_string(channel.value));
                item.set("elapsed", static_cast<double>(now - rooms_.started_at_ms(channel).value_or(now)));
                item.set("members", voice_members(room));
                channels.call<void>("push", item);
            }
            auto data = val::object();
            data.set("server", std::to_string(server->value));
            data.set("channels", channels);
            emit("presence", data);
        }

        void update_permissions() {
            activities_.set_permissions(
                space_channel_ && directory_.has_permission(handlers::Permission::EditSpaces, space_channel_),
                space_channel_ && directory_.has_permission(handlers::Permission::ManageSpaceRooms, space_channel_));
        }
        void show_channels(bool joined = false, std::optional<handlers::ChannelId> target = std::nullopt) {
            const auto selected = directory_.selection().server;
            if (space_channel_ && selected == space_server_)
                update_permissions();
            auto rows = val::array();
            unsigned index = 0;
            for (const auto& channel : directory_.channels()) {
                const auto* kind = channel_kind(channel.kind);
                if (!kind)
                    continue;
                auto row = val::object();
                row.set("id", std::to_string(channel.id.value));
                row.set("name", channel.name);
                row.set("kind", std::string(kind));
                if (channel.appearance_accent)
                    row.set("accent", channel.appearance_accent->as_optional().value_or(""));
                row.set("manage", directory_.has_permission(handlers::Permission::ManageChannels, channel.id));
                row.set("moderate", directory_.has_permission(handlers::Permission::ManageMessages, channel.id));
                row.set("attach", directory_.has_permission(handlers::Permission::AttachFiles, channel.id));
                row.set("speak",
                        !directory_.roles_enabled() ||
                            directory_.has_permission(handlers::Permission::Speak, channel.id));
                row.set("connect",
                        !directory_.roles_enabled() ||
                            directory_.has_permission(handlers::Permission::Connect, channel.id));
                if (channel.kind != handlers::ChannelKind::Text) {
                    auto limits = val::object();
                    limits.set("canVideo",
                               !directory_.roles_enabled() ||
                                   directory_.has_permission(handlers::Permission::Video, channel.id));
                    limits.set("canStream",
                               !directory_.roles_enabled() ||
                                   directory_.has_permission(handlers::Permission::Stream, channel.id));
                    limits.set("maxHeight",
                               channel.media ? static_cast<int>(channel.media->stream_max_height.value_or(0)) : 0);
                    limits.set("maxFps",
                               channel.media ? static_cast<int>(channel.media->stream_max_fps.value_or(0)) : 0);
                    row.set("mediaLimits", limits);
                }
                row.set("write",
                        !directory_.roles_enabled() ||
                            directory_.has_permission(handlers::Permission::SendMessages, channel.id));
                rows.set(index++, std::move(row));
            }
            auto data = val::object();
            data.set("server", selected ? std::to_string(selected->value) : std::string{});
            data.set("channels", std::move(rows));
            // Join and creation callbacks run after the selected server document is available.
            if (joined) {
                data.set("joined", true);
                if (target)
                    data.set("inviteVoice", std::to_string(target->value));
            }
            if (const auto* server = directory_.document();
                server && server->id == selected && server->appearance_accent)
                data.set("accent", server->appearance_accent->as_optional().value_or(""));
            data.set("manage", directory_.can_manage_selected_server());
            data.set("roles", directory_.can_manage_roles());
            auto mentions = val::array();
            if (const auto* server = directory_.document(); server && server->id == selected && server->roles) {
                for (const auto& role : *server->roles) {
                    auto entry = val::object();
                    entry.set("id", std::to_string(role.id.value));
                    entry.set("username", role.name.starts_with('@') ? role.name.substr(1) : role.name);
                    entry.set("color", role.color.as_optional().value_or(""));
                    mentions.call<void>("push", entry);
                }
            }
            data.set("mentionRoles", mentions);
            data.set("create", directory_.has_permission(handlers::Permission::ManageChannels));
            data.set("invite",
                     !directory_.roles_enabled() || directory_.has_permission(handlers::Permission::CreateInvite));
            data.set("viewInvites", selected && directory_.confirmed(*selected));
            data.set("manageInvites", directory_.has_permission(handlers::Permission::ManageInvites));
            data.set("owner", directory_.is_owner());
            emit("channels", std::move(data));
            show_space_rosters();
            show_presence();
            show_reads();
            show_members();
        }

        void refresh_users() {
            if (refresh_pending_)
                return;
            refresh_pending_ = true;
            wake_at(Clock::now(), [this, alive = std::weak_ptr(alive_)] {
                if (alive.expired())
                    return;
                refresh_pending_ = false;
                account_settings_.refresh();
                show_directs();
                show_calls();
                show_members();
                show_presence();
                show_messages();
            });
        }

        void show_member_roles(handlers::UserId id) {
            const auto* server = directory_.document();
            if (!server || !directory_.roles_supported() || !server->roles)
                return;
            const auto& scoped = directory_.channel_members();
            if (directory_.selection().channel && !scoped)
                return;
            const auto& roster = directory_.selection().channel ? *scoped : server->members;
            const auto member = std::ranges::find_if(roster, [id](const auto& row) { return row.user.id == id; });
            if (member == roster.end())
                return;
            auto data = val::object();
            data.set("user", std::to_string(id.value));
            data.set("server", std::to_string(server->id.value));
            auto roles = val::array();
            unsigned i = 0;
            for (const auto& role : *server->roles) {
                if (role.is_everyone)
                    continue;
                const bool assigned =
                    member->role_ids && std::ranges::find(*member->role_ids, role.id) != member->role_ids->end();
                if (!assigned && !directory_.can_manage_roles())
                    continue;
                auto item = val::object();
                item.set("id", std::to_string(role.id.value));
                item.set("name", role.name);
                item.set("position", static_cast<double>(role.position));
                item.set("color", role.color.as_optional().value_or(""));
                item.set("assigned", assigned);
                item.set("editable", directory_.can_assign_role(id, role.id, !assigned));
                roles.set(i++, std::move(item));
            }
            data.set("roles", roles);
            emit("memberRoles", data);
        }

        static void member_profile(val& row, const handlers::User& profile) {
            decorate_profile(row, profile);
            row.set("username", profile.username.value);
            if (profile.profile_banner_url)
                row.set("banner", profile.profile_banner_url->as_optional().value_or(""));
            if (profile.profile_accent)
                row.set("accent", profile.profile_accent->as_optional().value_or(""));
            if (profile.pronouns)
                row.set("pronouns", profile.pronouns->as_optional().value_or(""));
            if (profile.bio)
                row.set("about", profile.bio->as_optional().value_or(""));
        }

        void show_members() {
            const auto server = directory_.selection().server;
            if (!server)
                return;
            const auto* document = directory_.document();
            const auto& scoped = directory_.channel_members();
            const bool restricted = directory_.selection().channel && directory_.roles_supported();
            auto rows = val::array();
            if (document && document->id == server && (!restricted || scoped)) {
                unsigned index = 0;
                const auto& roster = restricted ? *scoped : document->members;
                for (const auto& member : roster) {
                    if (!member.user.id)
                        continue;
                    const auto id = *member.user.id;
                    const auto& profile = directory::newest_profile(member.user, users_.find(id));
                    const auto status = users_.status(id);
                    auto row = val::object();
                    row.set("id", std::to_string(id.value));
                    row.set("name",
                            directory::display_label(profile.display_name.as_optional().value_or(""),
                                                     profile.username.value));
                    member_profile(row, profile);
                    const auto roles = member_roles(*document, member);
                    row.set("roleColor", roles.color());
                    if (const auto* label = roles.hoisted ? roles.hoisted : roles.top)
                        row.set("roleLabel", label->name);
                    if (roles.hoisted) {
                        row.set("sectionRole", std::to_string(roles.hoisted->id.value));
                        row.set("sectionPosition", static_cast<double>(roles.hoisted->position));
                    }
                    row.set("status", status_name(status));
                    row.set("owner", document->owner_id == id);
                    row.set("blocked", messages_.blocked(id));
                    row.set("kick", directory_.can_kick_member(id));
                    row.set("online", status == handlers::UserStatus::Online || status == handlers::UserStatus::Dnd);
                    rows.set(index++, std::move(row));
                }
            }
            auto data = val::object();
            data.set("server", std::to_string(server->value));
            data.set("members", rows);
            data.set("loading", restricted && !scoped);
            emit("members", std::move(data));
        }

        static void decorate_profile(val& row, const handlers::User& user) {
            row.set("avatar", avatar_url(user));
            if (user.avatar_frame && *user.avatar_frame)
                row.set("avatarFrame", **user.avatar_frame);
            if (user.profile_effect && *user.profile_effect)
                row.set("profileEffect", **user.profile_effect);
            if (user.profile_frame && *user.profile_frame)
                row.set("profileFrame", **user.profile_frame);
            if (user.display_name_style && *user.display_name_style)
                row.set("displayNameStyle", **user.display_name_style);
            if (user.display_name_font && *user.display_name_font)
                row.set("displayNameFont", **user.display_name_font);
            if (user.display_name_color && *user.display_name_color)
                row.set("color", **user.display_name_color);
            if (user.server_tag && *user.server_tag) {
                row.set("tag", (**user.server_tag).text);
                row.set("tagIcon", (**user.server_tag).icon);
                row.set("tagColor", (**user.server_tag).color);
                row.set("tagServerName", (**user.server_tag).server_name);
            }
        }
        bool notification_mentioned(const handlers::Message& message) const {
            // Both username and role mentions contain '@'. Most messages can skip
            // materializing the server's entire member list on the UI thread.
            if (message.content.find('@') == std::string::npos)
                return false;
            std::vector<handlers::User> users;
            std::vector<handlers::RoleId> self_roles;
            std::span<const handlers::ServerRole> roles;
            if (const auto* self = users_.find(self_))
                users.push_back(*self);
            const auto* server = message.server_id ? directory_.document(*message.server_id) : nullptr;
            if (server) {
                users.reserve(server->members.size() + 1);
                for (const auto& member : server->members) {
                    users.push_back(users_.newest(member.user));
                    if (member.user.id == self_)
                        self_roles = member.role_ids.value_or(std::vector<handlers::RoleId>{});
                }
                if (server->roles)
                    roles = *server->roles;
            } else if (message.conversation_id) {
                const auto group =
                    std::ranges::find(messages_.groups(), *message.conversation_id, &handlers::PrivateConversation::id);
                if (group != messages_.groups().end()) {
                    for (const auto id : group->user_ids)
                        if (const auto* user = users_.find(id))
                            users.push_back(*user);
                }
            } else if (const auto* author = users_.find(message.author_id)) {
                users.push_back(*author);
            }
            return messages::mentioned(message.content, self_, users, roles, self_roles);
        }

        std::string plain_excerpt(const handlers::Message& message, const std::string& content) const {
            const auto* server = directory_.document();
            if (message.channel_id && server && server->id == message.server_id && server->roles &&
                content.find("<@&") != std::string::npos)
                return messages::to_plain(content, *server->roles);
            return content;
        }

        using MessageChannels = std::set<std::pair<handlers::ServerId, handlers::ChannelId>>;

        void load_channel_cards() {
            // Directory owns the versioned server cache and coalesces outstanding requests.
            for (const auto& link : message_channels_) directory_.load_server(link.first);
            show_channel_cards();
        }

        // Presence changes must not rebuild message rows or interrupt playing attachments.
        void show_channel_cards() {
            auto cards = val::array();
            for (const auto& [server_id, channel_id] : message_channels_) {
                const auto* server = directory_.server(server_id);
                if (!server)
                    continue;
                const auto* channel = directory_.server_channel(server_id, channel_id);
                const auto* kind = channel ? channel_kind(channel->kind) : nullptr;
                auto card = val::object();
                card.set("serverId", std::to_string(server_id.value));
                card.set("channelId", std::to_string(channel_id.value));
                card.set("serverName", server->name);
                card.set("avatar", server->avatar_url.as_optional().value_or(""));
                card.set("channelName", channel ? channel->name : std::string{});
                card.set("kind", std::string(kind ? kind : ""));
                auto faces = val::array();
                unsigned count = 0;
                if (const auto* room = rooms_.room(channel_id); room && room->server_id == server_id) {
                    std::set<handlers::UserId> listed;
                    for (const auto& peer : room->peers) {
                        const auto id = peer.user.id;
                        if (id && !listed.insert(*id).second)
                            continue;
                        if (++count > 5)
                            continue;
                        const auto& user = directory::newest_profile(peer.user, id ? users_.find(*id) : nullptr);
                        auto name =
                            directory::display_label(user.display_name.as_optional().value_or(""), user.username.value);
                        auto face = val::object();
                        face.set("name", name.empty() ? peer.id.value : name);
                        face.set("avatar", avatar_url(user));
                        faces.call<void>("push", face);
                    }
                }
                card.set("faces", std::move(faces));
                card.set("count", count);
                cards.call<void>("push", card);
            }
            emit("channelCards", std::move(cards));
        }

        val message_row(const handlers::Message& message, MessageChannels* links = nullptr) {
            const auto author = label(message.author_id);
            const auto created = utils::parse_rfc3339(message.created_at);
            const auto time =
                created ? std::chrono::duration<double, std::milli>(created->time_since_epoch()).count() : 0.0;
            auto row = val::object();
            row.set("id", std::to_string(message.id.value));
            row.set("author", author);
            if (auto* user = users_.find(message.author_id))
                decorate_profile(row, *user);
            row.set("read", message.read.value_or(false));
            row.set("authorId", std::to_string(message.author_id.value));
            if (message.kind && *message.kind != handlers::MessageKind::Unknown) {
                row.set("system", message_notice(*message.kind));
                row.set("groupEvent", message.conversation_id.has_value());
                if (message.actor_id && message.conversation_id && *message.kind == handlers::MessageKind::MemberJoin) {
                    row.set("actorId", std::to_string(message.actor_id->value));
                    row.set("actor", label(*message.actor_id));
                }
                if (*message.kind == handlers::MessageKind::Call && message.call &&
                    message.call->state == handlers::PrivateCallState::Ended) {
                    const auto& call = *message.call;
                    row.set("duration", static_cast<double>(call.duration_seconds));
                    row.set("missed",
                            message.author_id != self_ &&
                                std::ranges::find(call.invited_user_ids, self_) != call.invited_user_ids.end() &&
                                std::ranges::find(call.participant_ids, self_) == call.participant_ids.end());
                }
            }
            std::string text = message.content;
            const auto origin = val::global("location")["origin"].as<std::string>();
            const auto links_origin = channel_origin(origin);
            const auto linked = message.kind ? std::nullopt : gifs::linked(message.content);
            const auto space_link = message.kind || linked
                                        ? std::nullopt
                                        : directory::Directory::space_room_link(message.content, links_origin);
            const auto channel_link = space_link ? std::optional(std::pair{space_link->server, space_link->channel})
                                      : message.kind || linked
                                          ? std::nullopt
                                          : directory::Directory::channel_link(message.content, links_origin);
            const auto invite =
                message.kind || linked || channel_link || message.content.find("/invites/") == std::string::npos
                    ? std::nullopt
                    : directory::Directory::invite_code(message.content, origin);
            if (linked || channel_link || invite) {
                row.set("source", text);
                text.clear();
            }
            row.set("text", text);
            if (text.find("<@&") != std::string::npos)
                row.set("plain", plain_excerpt(message, text));
            if (!message.attachments.empty())
                row.set("attachment", std::string(handlers::to_string(message.attachments.front().kind)));
            if (linked) {
                auto media = val::object();
                media.set("url", linked->url);
                media.set("kind", linked->kind == gifs::LinkedKind::Movie ? "movie" : "picture");
                media.set("width", linked->width);
                media.set("height", linked->height);
                media.set("still", linked->still);
                row.set("linked", std::move(media));
            }
            if (channel_link) {
                auto card = val::object();
                if (links)
                    links->insert(*channel_link);
                card.set("serverId", std::to_string(channel_link->first.value));
                card.set("channelId", std::to_string(channel_link->second.value));
                card.set("roomId", space_link ? space_link->room : 0);
                card.set("floor", space_link ? space_link->floor : 0);
                row.set("channelLink", std::move(card));
            }
            if (invite)
                row.set("inviteCode", std::string(*invite));
            row.set("time", time);
            row.set("edited", message.edited_at.has_value());
            row.set("pinned", message.pinned.value_or(false));
            row.set("own", message.author_id == self_);
            row.set("special", message.kind.has_value());
            row.set("replies", static_cast<double>(message.thread_reply_count.value_or(0)));
            row.set("threadUnread", messages_.thread_unread(message.id));
            if (const auto& reply = message.reply_to) {
                auto original = val::object();
                original.set("id", std::to_string(reply->id.value));
                if (reply->author_id) {
                    original.set("authorId", std::to_string(reply->author_id->value));
                    original.set("author", label(*reply->author_id));
                    if (const auto* user = users_.find(*reply->author_id))
                        original.set("avatar", avatar_url(*user));
                    const auto content = reply->excerpt.value_or("");
                    if (reply->quoted.value_or(false)) {
                        original.set("quoted", true);
                        original.set("text", content);
                    } else {
                        original.set("text", plain_excerpt(message, content));
                        if (reply->attachment)
                            original.set("attachment", std::string(handlers::to_string(*reply->attachment)));
                        if (reply->kind) {
                            original.set("system", message_notice(*reply->kind));
                            original.set("groupEvent", message.conversation_id.has_value());
                        } else if (const auto gif = gifs::linked(content)) {
                            original.set("still", gif->still);
                        }
                    }
                }
                row.set("reply", original);
            }
            if (message.forwarded)
                row.set("forward", message.forwarded->author_name);
            auto files = val::array();
            unsigned n = 0;
            for (const auto& item : message.attachments) {
                auto file = val::object();
                file.set("id", std::to_string(item.id.value));
                file.set("name", item.filename);
                if (item.title)
                    file.set("title", *item.title);
                if (item.artist)
                    file.set("artist", *item.artist);
                file.set("size", static_cast<double>(item.size));
                if (item.width && item.height) {
                    file.set("width", static_cast<int>(*item.width));
                    file.set("height", static_cast<int>(*item.height));
                }
                using K = handlers::AttachmentKind;
                if (item.kind == K::Gif || item.kind == K::Animation)
                    file.set("autoPlayLimit", static_cast<double>(message_config::kAutoGifBytes));
                const char* type = item.kind == K::Image || item.kind == K::Gif         ? "image"
                                   : item.kind == K::Video || item.kind == K::Animation ? "video"
                                   : item.kind == K::Audio                              ? "audio"
                                                                                        : "file";
                file.set("kind", std::string(type));
                files.set(n++, file);
            }
            row.set("files", files);
            auto reactions = val::array();
            n = 0;
            if (message.reactions)
                for (const auto& reaction : *message.reactions) {
                    auto view = val::object();
                    view.set("emoji", reaction.emoji);
                    view.set("count", static_cast<unsigned>(reaction.user_ids.size()));
                    view.set("mine", std::ranges::find(reaction.user_ids, self_) != reaction.user_ids.end());
                    reactions.set(n++, view);
                }
            row.set("reactions", reactions);
            return row;
        }

        void show_messages() {
            MessageChannels links;
            auto rows = val::array();
            unsigned index = 0;
            const auto& history = messages_.messages();
            const auto mark = messages_.read_before_open();
            bool unread_pending = mark > 0;
            for (auto it = history.rbegin(); it != history.rend(); ++it) {
                auto row = message_row(*it, &links);
                // Like Messages.cpp, wait for the page containing the read boundary.
                if (unread_pending && it->id.value > mark) {
                    if (index == 0 && messages_.has_more()) {
                        unread_pending = false;
                    } else if (it->author_id != self_) {
                        row.set("firstUnread", true);
                        unread_pending = false;
                    }
                }
                rows.set(index++, std::move(row));
            }
            auto data = val::object();
            data.set("channel", active_chat());
            data.set("thread", messages_.thread_root().has_value());
            if (messages_.thread_root())
                data.set("root", message_row(messages_.thread_message()));
            data.set("unreadThreads", messages_.next_unread_thread().has_value());
            // A new conversation can be opened from search before it appears in the direct list.
            if (const auto peer = messages_.open_peer(); peer && *peer != self_) {
                auto profile = val::object();
                profile.set("id", active_chat());
                profile.set("name", label(*peer));
                profile.set("muted", messages_.muted(*peer));
                profile.set("blocked", messages_.blocked(*peer));
                profile.set("unread", messages_.unread(*peer));
                profile.set("status", status_name(users_.status(*peer)));
                if (const auto* user = users_.find(*peer)) {
                    decorate_profile(profile, *user);
                    profile.set("username", user->username.value);
                }
                data.set("peer", profile);
            }
            data.set("context", messages_.in_context());
            data.set("messages", std::move(rows));
            data.set("writing", writing_state());
            data.set("more", messages_.has_more());
            data.set("loading", messages_.history() == messages::History::Loading);
            data.set("failed", messages_.history() == messages::History::Failed);
            if (links != message_channels_) {
                message_channels_ = std::move(links);
                load_channel_cards();
            }
            emit("messages", std::move(data));
        }

        account::TokenSession& session_;
        handlers::RestApi& api_;
        handlers::UserId self_;
        std::optional<handlers::ServerId> space_server_;
        std::optional<handlers::ChannelId> space_channel_;
        std::uint64_t active_call_ = 0;
        unsigned user_search_ = 0;
        MessageChannels message_channels_;
        std::deque<std::string> message_invite_cards_;
        bool refresh_pending_ = false;
        std::string group_history_error_;
        std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        bool diagnostic_report_pending_ = false;
        directory::UserCache users_;
        directory::Directory directory_;
        presence::Rooms rooms_;
        spaces::Rosters space_rosters_;
        messages::Messages messages_;
        AccountSettings account_settings_{api_, self_, users_, directory_, messages_};
        calls::Calls calls_;
        Voice& voice_;
        Rooms activities_;
        soundboard::Service board_;
        BrowserSocket socket_;
        gateway::GatewayClient gateway_;
    };

    Chat::Chat(handlers::RestApi& api, account::TokenSession& session, Voice& voice)
        : api_(api)
        , session_(session)
        , voice_(voice) {}

    Chat::~Chat() = default;

    void Chat::start() {
        stop();
        if (!session_.signed_in() || !session_.identity() || !session_.identity()->id) {
            emit("error", val("Sign in before opening chat."));
            return;
        }
        impl_ = std::make_unique<Impl>(api_, session_, voice_);
        impl_->start();
    }

    void Chat::action(std::string name, std::string id, std::string value) {
        if (impl_)
            impl_->action(name, id, value);
    }
    val Chat::pickSpace(val request) const { return impl_ ? impl_->pick_space(request) : val::undefined(); }
    val Chat::reactionPeople(const std::string& id, const std::string& emoji, bool load_missing) {
        return impl_ ? impl_->reaction_people(id, emoji, load_missing) : val::array();
    }
    void
    Chat::mediaRange(std::string id, double start, double end, std::function<void(std::optional<std::string>)> done) {
        if (impl_)
            impl_->media_range(id, start, end, std::move(done));
        else if (done)
            done(std::nullopt);
    }
    void Chat::attach(std::string key, std::string name, double size) {
        if (impl_)
            impl_->attach(key, name, size);
    }
    bool Chat::uploadGif(std::string key, std::string name, double size) {
        return impl_ && impl_->upload_gif(key, name, size);
    }
    void Chat::leave_call() {
        if (impl_)
            impl_->leave_call();
    }

    void Chat::stop() { impl_.reset(); }

    void Chat::selectServer(std::string id) {
        if (impl_)
            impl_->select_server(id);
    }

    void Chat::selectChannel(std::string id) {
        if (impl_)
            impl_->select_channel(id);
    }

    void Chat::older() {
        if (impl_)
            impl_->older();
    }

    void Chat::send(std::string text, bool with_files) {
        if (impl_)
            impl_->send(text, with_files);
    }

} // namespace driscord::web
