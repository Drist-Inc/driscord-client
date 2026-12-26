#include "api/directory/directory.hpp"

#include "api/gen/operations.hpp"
#include "api/text.hpp"
#include "api/validation.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <iterator>
#include <limits>
#include <map>
#include <span>
#include <type_traits>
#include <utility>

namespace driscord::directory {

    namespace {

        handlers::ServerSummary summary_of(const handlers::Server& server) {
            handlers::ServerSummary summary{
                .id = server.id,
                .name = server.name,
                .username = server.username,
                .role = server.role,
                .owner_id = server.owner_id,
                .authorization_mode = server.authorization_mode,
                .permissions = server.permissions,
                .avatar_url = server.avatar_url,
                .version = server.version,
                .tag = server.tag,
            };
            summary.appearance_accent = server.appearance_accent;
            return summary;
        }

        const std::vector<handlers::Channel> kNoChannels;

        handlers::ServerTag server_tag(std::string_view text, std::string_view icon, std::string_view color) {
            std::string normalized_color(color);
            std::ranges::transform(normalized_color, normalized_color.begin(), [](char c) {
                return c >= 'a' && c <= 'f' ? char(c - 'a' + 'A') : c;
            });
            return {.text = std::string(text), .icon = std::string(icon), .color = std::move(normalized_color)};
        }

        std::optional<std::string_view> origin_path(std::string_view input, std::string_view api_origin) {
            api_origin = api::trimmed(api_origin);
            if (api_origin.ends_with('/'))
                api_origin.remove_suffix(1);
            const auto scheme_size = api_origin.starts_with("https://")  ? 8u
                                     : api_origin.starts_with("http://") ? 7u
                                                                         : 0u;
            if (scheme_size == 0)
                return {};
            const auto authority = api_origin.substr(scheme_size);
            if (authority.empty() || authority.find_first_of("/?#@\\ \t\r\n") != std::string_view::npos ||
                !input.starts_with(api_origin))
                return {};
            return input.substr(api_origin.size());
        }

        constexpr std::array<std::string_view, 2> kTestingInviteOrigins{"https://testing.web.driscord.org",
                                                                        "https://api-testing.driscord.org"};
        constexpr std::array<std::string_view, 3> kProductionInviteOrigins{"https://web.driscord.org",
                                                                           "https://beta.web.driscord.org",
                                                                           "https://api.driscord.org"};

        std::string_view without_trailing_slash(std::string_view origin) {
            origin = api::trimmed(origin);
            if (origin.ends_with('/'))
                origin.remove_suffix(1);
            return origin;
        }

        std::span<const std::string_view> invite_origins(std::string_view origin) {
            const auto normalized = without_trailing_slash(origin);
            if (std::ranges::find(kProductionInviteOrigins, normalized) != kProductionInviteOrigins.end())
                return kProductionInviteOrigins;
            if (std::ranges::find(kTestingInviteOrigins, normalized) != kTestingInviteOrigins.end())
                return kTestingInviteOrigins;
            return {};
        }

        std::optional<std::string_view> invite_path(std::string_view input, std::string_view api_origin) {
            if (const auto path = origin_path(input, api_origin))
                return path;
            for (const auto origin : invite_origins(api_origin)) {
                if (!input.starts_with(origin))
                    continue;
                const auto path = input.substr(origin.size());
                if (path.starts_with("/invites/"))
                    return path;
            }
            return {};
        }

        std::string invite_origin(std::string_view api_origin) {
            if (const auto origins = invite_origins(api_origin); !origins.empty())
                return std::string(origins.front());
            return std::string(without_trailing_slash(api_origin));
        }

        std::optional<std::int64_t> take_id(std::string_view& path) {
            const auto digits = path.substr(0, path.find('/'));
            std::int64_t value = 0;
            const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
            if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size() || value <= 0)
                return {};
            path.remove_prefix(digits.size());
            return value;
        }

    } // namespace

    Directory::Directory(handlers::UserId user_id, handlers::RestApi api, UserCache& users, Listener listener)
        : user_id_(user_id)
        , api_(api)
        , users_(users)
        , listener_(std::move(listener))
        , invites_(
              user_id,
              api,
              [this] {
                  return state_ == State::Live && selection_.server && confirmed(*selection_.server) ? selection_.server
                                                                                                     : std::nullopt;
              },
              [this](handlers::Permission permission) { return has_permission(permission); },
              [this](const handlers::User& user) { users_.offer(user); },
              [this](handlers::ServerId server) { reload_selected_server(server); },
              [this] {
                  if (listener_.invites)
                      listener_.invites();
              },
              [this] {
                  if (listener_.invite_template)
                      listener_.invite_template();
              },
              [this](std::string_view code) { invite_cards_.refresh(code); })
        , invite_preview_(api,
                          [this] {
                              if (listener_.invite_preview)
                                  listener_.invite_preview();
                          })
        , invite_cards_(api, [this] {
            if (listener_.invite_cards)
                listener_.invite_cards();
        }) {}

    template<class Op, class Answered>
    void Directory::ask(void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                        const Op& op,
                        Answered answered) {
        if (state_ != State::Live)
            return;
        (api_.*method)(
            op,
            [this, alive = std::weak_ptr(alive_), generation = requests_generation_, answered = std::move(answered)](
                const api::Answer<Op>& reply) {
                if (alive.expired() || state_ != State::Live || generation != requests_generation_)
                    return;
                if (!reply && api::unreadable(reply.error().fault)) {
                    LOG_WARNING() << "Directory: unreadable reply: " << api::to_string(reply.error().fault);
                }
                answered(reply);
            },
            {});
    }

    void Directory::end() {
        if (state_ == State::Ended)
            return;
        state_ = State::Ended;
        ++requests_generation_;
        ++user_invites_generation_;
        ++server_media_template_asked_;
        const bool media_template_was_saving = std::exchange(server_media_template_saving_, false);
        const bool voice_regions_was_loading = std::exchange(voice_regions_loading_, false);
        channel_cache_.clear();
        wanted_invite_cards_.clear();
        wanted_invite_preview_.reset();
        wanted_servers_.clear();
        user_invites_.clear();
        ++channel_deletes_asked_;
        deleting_channel_.reset();
        channel_delete_problem_.reset();
        const auto canceled_overwrite = reset_role_mutations();
        invites_.stop();
        invite_preview_.stop();
        invite_cards_.end();

        notify_overwrite_finished(canceled_overwrite, false);
        if (media_template_was_saving && listener_.server_media_template)
            listener_.server_media_template(false);
        if (voice_regions_was_loading && listener_.voice_regions)
            listener_.voice_regions();
        if (listener_.invite_template)
            listener_.invite_template();
        if (listener_.invites)
            listener_.invites();
        if (listener_.invite_preview)
            listener_.invite_preview();
        notify_channel_deletion();
    }

    void Directory::pause() {
        if (state_ != State::Live)
            return;
        state_ = State::Paused;
        const auto generation = ++requests_generation_;
        ++user_invites_generation_;
        ++server_media_template_asked_;
        const bool media_template_was_saving = std::exchange(server_media_template_saving_, false);
        const bool voice_regions_was_loading = std::exchange(voice_regions_loading_, false);
        live_servers_.clear();
        if (server_list_state_ == ServerListState::Live)
            server_list_state_ = ServerListState::Restored;
        for (auto& [id, snapshot] : channel_cache_) {
            snapshot.authority = Authority::Restored;
            snapshot.member_requests.clear();
        }
        preview_requests_.clear();
        permission_requests_.clear();
        permission_failures_.clear();
        server_loads_.clear();
        discovery_state_ = DiscoveryState::Idle;
        const auto canceled_overwrite = reset_role_mutations();
        kicking_member_.reset();
        user_invites_.clear();
        for (auto& code : invite_cards_.cancel_pending()) {
            wanted_invite_cards_.insert(std::move(code));
            while (wanted_invite_cards_.size() > InviteCards::kInviteCardLimit)
                wanted_invite_cards_.erase(wanted_invite_cards_.begin());
        }
        invites_.clear();
        invite_preview_.clear();
        ++channel_deletes_asked_;
        deleting_channel_.reset();
        channel_delete_problem_.reset();

        const auto still_paused = [this, generation] {
            return state_ == State::Paused && requests_generation_ == generation;
        };
        // Deliver invalidation notifications for cleared state even if a listener
        // synchronously resumes, stopping only if Directory has been ended.
        if (canceled_overwrite) {
            notify_overwrite_finished(canceled_overwrite, false);
            if (state_ == State::Ended)
                return;
        }
        if (media_template_was_saving && listener_.server_media_template) {
            listener_.server_media_template(false);
            if (state_ == State::Ended)
                return;
        }
        if (voice_regions_was_loading && listener_.voice_regions) {
            listener_.voice_regions();
            if (state_ == State::Ended)
                return;
        }
        if (listener_.invite_template) {
            listener_.invite_template();
            if (state_ == State::Ended)
                return;
        }
        if (listener_.invites) {
            listener_.invites();
            if (state_ == State::Ended)
                return;
        }
        if (listener_.invite_preview) {
            listener_.invite_preview();
            if (state_ == State::Ended)
                return;
        }
        notify_channel_deletion();
        if (!still_paused())
            return;
        listener_.channels();
        if (!still_paused())
            return;
        notify_roles();
    }

    void Directory::resume() {
        if (state_ != State::Paused)
            return;
        state_ = State::Live;
        // Membership and cached permissions remain unconfirmed until the
        // caller's next live server list. Its selected document is then fetched
        // or confirmed by version through listed().
        listener_.channels();
        if (state_ != State::Live)
            return;
        notify_roles();
        if (state_ != State::Live)
            return;
        const auto cards = std::exchange(wanted_invite_cards_, {});
        for (auto it = cards.begin(); it != cards.end(); ++it) {
            if (state_ != State::Live) {
                if (state_ == State::Paused) {
                    for (; it != cards.end(); ++it) {
                        wanted_invite_cards_.insert(*it);
                        while (wanted_invite_cards_.size() > InviteCards::kInviteCardLimit)
                            wanted_invite_cards_.erase(wanted_invite_cards_.begin());
                    }
                }
                return;
            }
            invite_cards_.load(*it);
        }
        if (state_ == State::Live) {
            if (const auto preview = std::exchange(wanted_invite_preview_, std::nullopt))
                invite_preview_.show(false, *preview);
        }
    }

    void Directory::load_servers() {
        if (state_ != State::Live)
            return;
        const auto request = ++servers_asked_;
        ask(&handlers::RestApi::servers_list,
            handlers::ServersList{},
            [this, request](const api::Answer<handlers::ServersList>& reply) {
                if (request == servers_asked_ && reply)
                    listed(*reply);
            });
    }

    bool Directory::restore_servers(std::vector<handlers::ServerSummary> servers) {
        if (state_ == State::Ended || server_list_state_ != ServerListState::Empty || !servers_.empty())
            return false;
        std::set<handlers::ServerId> ids;
        for (const auto& server : servers)
            if (server.id.value <= 0 || server.version < 0 || !ids.insert(server.id).second)
                return false;
        server_list_state_ = ServerListState::Restored;
        servers_ = std::move(servers);
        listener_.servers();
        return true;
    }

    bool Directory::restore_server(const handlers::Server& restored) {
        const auto* summary = server(restored.id);
        if (state_ == State::Ended || invalidated_servers_.contains(restored.id) || !summary ||
            restored.version != summary->version)
            return false;
        const auto held = channel_cache_.find(restored.id);
        if (held != channel_cache_.end() && held->second.authority == Authority::Live)
            return false;
        const auto authority = live_servers_.contains(restored.id) ? Authority::Live : Authority::Restored;
        channel_cache_.insert_or_assign(
            restored.id,
            ChannelSnapshot{restored.version, restored.channels, restored, {}, {}, authority});
        for (const auto& member : restored.members) {
            users_.restore(member.user);
            if (authority == Authority::Live && member.user.id)
                users_.want(*member.user.id);
        }
        if (selection_.server == restored.id)
            show(restored);
        if (preview_server_ == restored.id && listener_.preview)
            listener_.preview();
        if (listener_.server_loaded)
            listener_.server_loaded();
        return true;
    }

    bool Directory::restored() const noexcept {
        if (state_ == State::Paused)
            return true;
        if (selection_.server) {
            if (invalidated_servers_.contains(*selection_.server))
                return true;
            const auto cached = channel_cache_.find(*selection_.server);
            if (cached != channel_cache_.end() && cached->second.authority == Authority::Restored)
                return true;
            if (live_servers_.contains(*selection_.server))
                return false;
            if (server(*selection_.server))
                return true;
        }
        return server_list_state_ == ServerListState::Restored;
    }

    bool Directory::confirmed(handlers::ServerId id) const noexcept {
        if (state_ != State::Live || invalidated_servers_.contains(id) || !live_servers_.contains(id))
            return false;
        const auto cached = channel_cache_.find(id);
        return cached == channel_cache_.end() || cached->second.authority == Authority::Live;
    }

    void Directory::listed(const std::vector<handlers::ServerSummary>& servers) {
        if (state_ != State::Live) {
            return;
        }
        const auto initial_server = selection_.server;
        const auto initial_server_generation = server_selection_generation_;
        const bool selected_was_confirmed = selection_.server && confirmed(*selection_.server);
        const bool list_was_restored = server_list_state_ == ServerListState::Restored;
        const bool servers_changed = servers != servers_;
        const auto previous_document =
            selection_.server ? channel_cache_.find(*selection_.server) : channel_cache_.end();
        const bool selected_was_restored =
            (previous_document != channel_cache_.end() && previous_document->second.authority == Authority::Restored) ||
            (selection_.server && server(*selection_.server) && !live_servers_.contains(*selection_.server));
        server_list_state_ = ServerListState::Live;
        live_servers_.clear();
        for (const auto& summary : servers) live_servers_.insert(summary.id);
        ++servers_asked_;
        const bool retry_permissions = !permission_failures_.empty();
        permission_failures_.clear();
        const auto* previous_preview = preview_server_ ? server(*preview_server_) : nullptr;
        const auto preview_version = previous_preview ? previous_preview->version : -1;
        if (servers_changed) {
            std::vector<handlers::ServerSummary> gone;
            std::ranges::copy_if(servers_, std::back_inserter(gone), [&servers](const auto& held) {
                return std::ranges::find(servers, held.id, &handlers::ServerSummary::id) == servers.end();
            });
            servers_ = servers;
            std::erase_if(preview_requests_, [this](const auto& item) {
                const auto* held = server(item.first);
                return held == nullptr || held->version > item.second.version;
            });
            listener_.servers();
            if (state_ != State::Live)
                return;
            for (const auto& held : gone) {
                invalidate(held.id);
                if (state_ != State::Live)
                    return;
                removed(held);
                if (state_ != State::Live)
                    return;
            }
        }
        for (auto it = channel_cache_.begin(); it != channel_cache_.end();) {
            const auto* summary = server(it->first);
            if (!summary || summary->version > it->second.version ||
                (it->second.authority == Authority::Restored && summary->version != it->second.version)) {
                it = channel_cache_.erase(it);
            } else {
                if (summary->version == it->second.version)
                    it->second.authority = Authority::Live;
                if (it->second.authority == Authority::Live && it->second.document)
                    for (const auto& member : it->second.document->members)
                        if (member.user.id)
                            users_.want(*member.user.id);
                ++it;
            }
        }
        if (list_was_restored && !servers_changed) {
            listener_.servers();
            if (state_ != State::Live)
                return;
        }
        if (selection_.server && server(*selection_.server) == nullptr) {
            select(std::nullopt);
            if (state_ != State::Live)
                return;
        }
        if (selection_.server) {
            const auto selected = *selection_.server;
            const auto selected_generation = server_selection_generation_;
            const bool same_initial =
                selected_generation == initial_server_generation && selection_.server == initial_server;
            const bool was_confirmed = same_initial && selected_was_confirmed;
            const bool was_restored = same_initial && selected_was_restored;
            const auto still_live_selected = [this, selected, selected_generation] {
                return state_ == State::Live && server_selection_generation_ == selected_generation &&
                       selection_.server == selected;
            };
            const auto* summary = server(selected);
            // A profile update can advance the summary before the watched document arrives.
            // Keep the active view in that gap while its server-level rights still agree.
            const bool keep_view = was_confirmed && document_ && summary && document_->role == summary->role &&
                                   document_->owner_id == summary->owner_id &&
                                   document_->authorization_mode == summary->authorization_mode &&
                                   document_->permissions == summary->permissions;
            bool active = true;
            if (document_ && !channel_cache_.contains(selected) && !keep_view) {
                document_.reset();
                channel_members_.reset();
                channel_overwrites_.reset();
                overwrite_channel_.reset();
                ++channel_members_asked_;
                ++overwrites_asked_;
                const auto canceled_overwrite = reset_role_mutations();
                role_problem_.reset();
                notify_overwrite_finished(canceled_overwrite, false);
                active = still_live_selected();
                if (active) {
                    listener_.channels();
                    active = still_live_selected();
                }
                if (active) {
                    notify_roles();
                    active = still_live_selected();
                }
            }
            if (active && was_restored && !was_confirmed && confirmed(selected)) {
                listener_.subscribe(selected);
                active = still_live_selected();
                if (active) {
                    listener_.channels();
                    active = still_live_selected();
                }
                if (active) {
                    notify_roles();
                    active = still_live_selected();
                }
                if (active) {
                    load_channel_members();
                    active = still_live_selected();
                }
            }
            if (active && was_restored && !channel_cache_.contains(selected))
                load_server(selected);
        }
        if (state_ != State::Live)
            return;
        if (preview_server_) {
            const auto* held = server(*preview_server_);
            if (held == nullptr) {
                preview_server(std::nullopt);
            } else if (held->version > preview_version || !channel_cache_.contains(*preview_server_)) {
                const auto preview = preview_server_;
                preview_server(std::nullopt);
                preview_server(preview);
            }
        }
        if (retry_permissions)
            notify_roles();
        const auto wanted = std::exchange(wanted_servers_, {});
        for (const auto id : wanted)
            if (server(id))
                load_server(id);
    }

    void Directory::received(const handlers::Server& server) {
        if (state_ == State::Live) {
            take(server);
        }
    }

    void Directory::deleted(handlers::ServerId server) {
        if (state_ != State::Ended) {
            drop(server);
        }
    }

    void Directory::take(const handlers::Server& server) {
        const bool managed_invites = has_permission(handlers::Permission::ManageInvites);
        for (const auto& member : server.members) {
            users_.offer(member.user);
        }
        const auto* held = this->server(server.id);
        if (held != nullptr && held->version > server.version) {
            return;
        }
        const auto cached = channel_cache_.find(server.id);
        if (cached != channel_cache_.end() && cached->second.version > server.version) {
            return;
        }
        const bool authority_changed = !confirmed(server.id);
        const bool selected_was_restored = selection_.server == server.id && restored();
        const auto server_generation = server_selection_generation_;
        invalidated_servers_.erase(server.id);
        live_servers_.insert(server.id);
        const bool preview_changed =
            preview_server_ == server.id &&
            (cached == channel_cache_.end() || cached->second.channels != server.channels || preview_loading());
        if (cached == channel_cache_.end() || cached->second.document != server || authority_changed) {
            channel_cache_.insert_or_assign(server.id,
                                            ChannelSnapshot{server.version, server.channels, server, {}, {}});
            if (listener_.server_loaded)
                listener_.server_loaded();
        }
        if (state_ == State::Ended)
            return;
        preview_requests_.erase(server.id);
        list(summary_of(server));
        if (state_ == State::Ended)
            return;
        if (preview_changed) {
            if (listener_.preview)
                listener_.preview();
            if (state_ == State::Ended)
                return;
        }
        show(server, authority_changed, managed_invites);
        if (state_ == State::Live && selected_was_restored && server_selection_generation_ == server_generation &&
            selection_.server == server.id && confirmed(server.id))
            listener_.subscribe(server.id);
    }

    void Directory::show(const handlers::Server& server,
                         bool authority_changed,
                         std::optional<bool> previous_invite_rights) {
        const bool managed_invites =
            previous_invite_rights.value_or(!authority_changed && has_permission(handlers::Permission::ManageInvites));
        if (selection_.server != server.id || (document_ && document_->version > server.version)) {
            return;
        }
        if (document_ == server && !authority_changed) {
            return;
        }
        const auto server_generation = server_selection_generation_;
        const auto still_showing = [this, id = server.id, server_generation] {
            return state_ != State::Ended && server_selection_generation_ == server_generation &&
                   selection_.server == id && document_ && document_->id == id;
        };
        document_ = server;
        if (!has_permission(handlers::Permission::CreateInvite))
            cancel_user_invites();
        if (!still_showing())
            return;
        invites_.rights_changed(managed_invites);
        if (!still_showing())
            return;
        const bool channel_dropped =
            selection_.channel && (channel(*selection_.channel) == nullptr ||
                                   !has_permission(handlers::Permission::ViewChannel, *selection_.channel));
        if (channel_dropped) {
            selection_.channel.reset();
            ++channel_members_asked_;
        }
        std::optional<std::uint64_t> canceled_overwrite;
        if (overwrite_channel_ && channel(*overwrite_channel_) == nullptr) {
            channel_overwrites_.reset();
            overwrite_channel_.reset();
            ++overwrites_asked_;
            canceled_overwrite = take_pending_overwrite();
        } else if (pending_overwrite_ &&
                   (pending_overwrite_->server != server.id || !can_manage_roles() ||
                    !has_permission(handlers::Permission::ManageChannels, pending_overwrite_->channel))) {
            canceled_overwrite = take_pending_overwrite();
        }
        if (!selection_.channel || !roles_supported()) {
            channel_members_.reset();
        } else if (channel_members_) {
            // Keep the permitted roster during a same-channel refresh, using the
            // new document's profiles and assignments and removing departures.
            std::map<handlers::UserId, const handlers::ServerMember*> current;
            for (const auto& member : document_->members) {
                if (member.user.id)
                    current.emplace(*member.user.id, &member);
            }
            std::erase_if(*channel_members_, [&current](const auto& member) {
                return !member.user.id || !current.contains(*member.user.id);
            });
            for (auto& member : *channel_members_) member = *current.at(*member.user.id);
        }
        if (channel_dropped) {
            listener_.selection(false);
            if (!still_showing())
                return;
        }
        notify_overwrite_finished(canceled_overwrite, false);
        if (!still_showing())
            return;
        listener_.channels();
        if (!still_showing())
            return;
        notify_roles();
        if (!still_showing())
            return;
        load_channel_members();
        if (!still_showing())
            return;
        show_users();
    }

    void Directory::list(handlers::ServerSummary summary) {
        ++servers_asked_;
        server_list_state_ = ServerListState::Live;
        live_servers_.insert(summary.id);
        const auto it = std::ranges::find(servers_, summary.id, &handlers::ServerSummary::id);
        if (it != servers_.end()) {
            if (*it == summary) {
                return;
            }
            servers_.erase(it);
        }
        const auto at = std::ranges::upper_bound(servers_, summary.name, {}, &handlers::ServerSummary::name);
        servers_.insert(at, std::move(summary));
        listener_.servers();
    }

    void Directory::drop(handlers::ServerId server) {
        ++servers_asked_;
        server_list_state_ = ServerListState::Live;
        // Revoke authority before notifying the view, while preserving the
        // established servers -> selection -> channels projection order.
        invalidated_servers_.insert(server);
        live_servers_.erase(server);
        channel_cache_.erase(server);
        preview_requests_.erase(server);
        const auto held = std::ranges::find(servers_, server, &handlers::ServerSummary::id);
        const auto gone = held != servers_.end() ? std::optional(*held) : std::nullopt;
        if (gone) {
            servers_.erase(held);
            listener_.servers();
        }
        if (selection_.server == server) {
            select(std::nullopt);
        }
        if (preview_server_ == server)
            preview_server(std::nullopt);
        invalidate(server);
        if (gone)
            removed(*gone);
    }

    void Directory::invalidate(handlers::ServerId server) {
        invalidated_servers_.insert(server);
        live_servers_.erase(server);
        channel_cache_.erase(server);
        preview_requests_.erase(server);
        server_loads_.erase(server);
        permission_requests_.erase(server);
        if (selection_.server == server) {
            reset_server_media_template();
            ++selection_generation_;
            const auto server_generation = ++server_selection_generation_;
            cancel_user_invites();
            document_.reset();
            channel_members_.reset();
            channel_overwrites_.reset();
            overwrite_channel_.reset();
            ++channel_members_asked_;
            ++overwrites_asked_;
            const auto canceled_overwrite = reset_role_mutations();
            role_problem_.reset();
            invites_.reset();
            const auto still_invalidated_selected = [this, server, server_generation] {
                return state_ != State::Ended && server_selection_generation_ == server_generation &&
                       selection_.server == server;
            };
            notify_overwrite_finished(canceled_overwrite, false);
            if (still_invalidated_selected())
                listener_.channels();
            if (still_invalidated_selected())
                notify_roles();
        }
        if (preview_server_ == server && listener_.preview)
            listener_.preview();
        if (listener_.invalidated)
            listener_.invalidated(server);
    }

    void Directory::removed(const handlers::ServerSummary& server) {
        if (!departing_.contains(server.id) && listener_.removed)
            listener_.removed(server.name);
    }

    void Directory::select_server(std::optional<handlers::ServerId> server) {
        if (state_ == State::Ended || server == selection_.server) {
            return;
        }
        select(server);
    }

    void Directory::select_channel(std::optional<handlers::ChannelId> channel) {
        if (state_ == State::Ended || channel == selection_.channel) {
            return;
        }
        const auto server = selection_.server;
        const auto sel_generation = ++selection_generation_;
        const auto server_generation = server_selection_generation_;
        const bool had_overwrites = channel_overwrites_.has_value() || overwrite_channel_.has_value();
        selection_.channel = channel;
        channel_overwrites_.reset();
        overwrite_channel_.reset();
        ++overwrites_asked_;
        ++channel_members_asked_;

        // Pre-populate cached channel members before selection() so warm channel
        // switches never flash an empty roster or wipe MessageTimeline's mention cache.
        bool had_cached_members = false;
        if (state_ == State::Live && roles_supported() && channel && document_) {
            const auto cached = channel_cache_.find(document_->id);
            if (cached != channel_cache_.end() && cached->second.version == document_->version) {
                if (const auto members = cached->second.members.find(*channel);
                    members != cached->second.members.end()) {
                    channel_members_ = members->second;
                    had_cached_members = true;
                }
            }
        }
        if (!had_cached_members) {
            channel_members_.reset();
        }

        const auto canceled_overwrite = take_pending_overwrite();
        const auto still_current = [this, server, channel, sel_generation, server_generation] {
            return state_ != State::Ended && selection_generation_ == sel_generation &&
                   server_selection_generation_ == server_generation && selection_.server == server &&
                   selection_.channel == channel;
        };
        notify_overwrite_finished(canceled_overwrite, false);
        if (!still_current())
            return;
        listener_.selection(false);
        if (!still_current())
            return;
        if (had_overwrites || !listener_.channel_members) {
            notify_roles();
            if (!still_current())
                return;
        }
        if (!had_cached_members)
            load_channel_members();
    }

    void Directory::preview_server(std::optional<handlers::ServerId> server_id) {
        if (state_ == State::Ended || server_id == preview_server_) {
            return;
        }
        if (server_id && server(*server_id) == nullptr) {
            return;
        }
        preview_server_ = server_id;
        if (server_id && !live_servers_.contains(*server_id) && !invalidated_servers_.contains(*server_id)) {
            if (listener_.preview)
                listener_.preview();
            return;
        }
        if (!server_id || channel_cache_.contains(*server_id) || preview_requests_.contains(*server_id)) {
            if (listener_.preview)
                listener_.preview();
            return;
        }
        if (state_ != State::Live)
            return;
        const auto request = ++preview_asked_;
        preview_requests_.emplace(*server_id, PreviewRequest{request, server(*server_id)->version});
        if (listener_.preview)
            listener_.preview();
        ask(&handlers::RestApi::servers_get,
            handlers::ServersGet{.server_id = *server_id},
            [this, server_id = *server_id, request](const api::Answer<handlers::ServersGet>& reply) {
                const auto pending = preview_requests_.find(server_id);
                if (pending == preview_requests_.end() || pending->second.serial != request) {
                    return;
                }
                if (!reply && reply.error().fault == api::Fault::NotFound) {
                    // A failed preview revokes its document, while the live
                    // membership list still owns whether the server is listed.
                    invalidate(server_id);
                    return;
                }
                if (!reply && reply.error().fault == api::Fault::Forbidden) {
                    invalidate(server_id);
                    return;
                }
                if (!reply || reply->id != server_id || server(server_id) == nullptr ||
                    reply->version < server(server_id)->version) {
                    preview_requests_.erase(pending);
                    if (preview_server_ == server_id && listener_.preview)
                        listener_.preview();
                    return;
                }
                take(*reply);
            });
    }

    void Directory::load_server(handlers::ServerId server_id) {
        if (state_ == State::Paused && server(server_id))
            wanted_servers_.insert(server_id);
        if (state_ != State::Live)
            return;

        const auto* summary = server(server_id);
        if (summary == nullptr || !live_servers_.contains(server_id))
            return;
        const auto version = summary->version;
        const auto cached = channel_cache_.find(server_id);
        if (cached != channel_cache_.end() && cached->second.version >= version)
            return;
        const auto asked = server_loads_.find(server_id);
        if (asked != server_loads_.end() && asked->second >= version)
            return;
        server_loads_.insert_or_assign(server_id, version);
        ask(&handlers::RestApi::servers_get,
            handlers::ServersGet{.server_id = server_id},
            [this, server_id, version](const api::Answer<handlers::ServersGet>& reply) {
                const auto asked = server_loads_.find(server_id);
                if (asked == server_loads_.end() || asked->second != version)
                    return;
                const auto* latest = server(server_id);
                if (!latest || latest->version > version)
                    return;
                if (!reply && reply.error().fault == api::Fault::NotFound) {
                    drop(server_id);
                    return;
                }
                if (!reply && reply.error().fault == api::Fault::Forbidden) {
                    invalidate(server_id);
                    return;
                }
                // The entry stays: a failed version is not asked again, a newer one is.
                if (reply && reply->id == server_id && server(server_id) != nullptr) {
                    take(*reply);
                    return;
                }
                if (listener_.server_loaded)
                    listener_.server_loaded();
            });
    }

    void Directory::select(std::optional<handlers::ServerId> server) {
        reset_server_media_template();
        ++selection_generation_;
        const auto server_generation = ++server_selection_generation_;
        const bool had_user_invites = !user_invites_.empty();
        cancel_user_invites();
        selection_ = {.server = server, .channel = std::nullopt};
        const bool had_document = document_.has_value();
        document_.reset();
        channel_members_.reset();
        channel_overwrites_.reset();
        overwrite_channel_.reset();
        ++overwrites_asked_;
        ++channel_members_asked_;
        const auto canceled_overwrite = reset_role_mutations();
        role_problem_.reset();
        kicking_member_.reset();
        kick_problem_.reset();
        ++kicks_asked_;
        invites_.reset();
        reset_channel_deletion();
        const auto still_selected = [this, server, server_generation] {
            return state_ != State::Ended && server_selection_generation_ == server_generation &&
                   selection_.server == server;
        };
        notify_overwrite_finished(canceled_overwrite, false);
        if (!still_selected())
            return;
        listener_.selection(true);
        if (!still_selected())
            return;
        bool showed_document = false;
        if (server) {
            const auto cached = channel_cache_.find(*server);
            if (cached != channel_cache_.end() && cached->second.document) {
                const auto document = *cached->second.document;
                const auto before_invitable = invitable_;
                show(document);
                showed_document = true;
                if (!still_selected())
                    return;
                if (had_user_invites && !invitable_.empty() && invitable_ == before_invitable) {
                    listener_.users();
                    if (!still_selected())
                        return;
                }
            }
        }
        if (!showed_document) {
            notify_roles();
            if (!still_selected())
                return;
            if (had_document && !document_) {
                listener_.channels();
                if (!still_selected())
                    return;
            }
            show_users(!invitable_.empty() && had_user_invites);
            if (!still_selected())
                return;
        }
        if (state_ == State::Live && (!server || !restored()))
            listener_.subscribe(server);
    }

    bool Directory::can_create_server(std::string_view name, std::string_view description, std::string_view username) {
        return api::valid_name(name) && api::valid_description(description) && valid_server_username(username);
    }

    bool Directory::can_rename_server(std::string_view name) const {
        const auto* selected = selected_server();
        return selected != nullptr && has_permission(handlers::Permission::ManageServer) && api::valid_name(name) &&
               api::trimmed(name) != selected->name;
    }

    bool Directory::can_create_channel(std::string_view name) { return api::valid_name(name); }

    bool Directory::can_rename_channel(handlers::ChannelId channel, std::string_view name) const {
        const auto* known = this->channel(channel);
        return !restored() && api::valid_name(name) && (known == nullptr || api::trimmed(name) != known->name);
    }

    std::optional<std::string_view> Directory::invite_code(std::string_view input, std::string_view api_origin) {
        input = api::trimmed(input);
        if (api::valid_invite_code(input))
            return input;
        const auto found = invite_path(input, api_origin);
        if (!found || !found->starts_with("/invites/"))
            return {};
        auto path = found->substr(std::string_view("/invites/").size());
        if (path.ends_with('/'))
            path.remove_suffix(1);
        if (path.ends_with("/accept"))
            path.remove_suffix(std::string_view("/accept").size());
        if (path != api::trimmed(path) || !api::valid_invite_code(path))
            return {};
        return path;
    }

    std::string Directory::invite_link(std::string_view code, std::string_view api_origin) {
        code = api::trimmed(code);
        if (!api::valid_invite_code(code))
            return {};
        const auto origin = invite_origin(api_origin);
        if (origin.empty())
            return {};
        return origin + "/invites/" + std::string(code);
    }

    bool Directory::can_accept_invite(std::string_view input, std::string_view api_origin) {
        return invite_code(input, api_origin).has_value();
    }

    std::optional<std::pair<handlers::ServerId, handlers::ChannelId>>
    Directory::channel_link(std::string_view input, std::string_view api_origin) {
        auto path = origin_path(api::trimmed(input), api_origin);
        if (!path || !path->starts_with("/servers/"))
            return {};
        path->remove_prefix(std::string_view("/servers/").size());
        const auto server = take_id(*path);
        if (!server || !path->starts_with("/channels/"))
            return {};
        path->remove_prefix(std::string_view("/channels/").size());
        const auto channel = take_id(*path);
        if (!channel || (!path->empty() && *path != "/"))
            return {};
        return std::pair{handlers::ServerId{*server}, handlers::ChannelId{*channel}};
    }

    std::optional<Directory::SpaceRoomLink> Directory::space_room_link(std::string_view input,
                                                                       std::string_view api_origin) {
        auto path = origin_path(api::trimmed(input), api_origin);
        if (!path || !path->starts_with("/servers/"))
            return {};
        path->remove_prefix(std::string_view("/servers/").size());
        const auto server = take_id(*path);
        if (!server || !path->starts_with("/channels/"))
            return {};
        path->remove_prefix(std::string_view("/channels/").size());
        const auto channel = take_id(*path);
        if (!channel || !path->starts_with("/floors/"))
            return {};
        path->remove_prefix(std::string_view("/floors/").size());
        const auto digits = path->substr(0, path->find('/'));
        int floor = 0;
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), floor);
        if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size())
            return {};
        path->remove_prefix(digits.size());
        if (!path->starts_with("/rooms/"))
            return {};
        path->remove_prefix(std::string_view("/rooms/").size());
        const auto room = take_id(*path);
        if (!room || *room > std::numeric_limits<int>::max() || (!path->empty() && *path != "/"))
            return {};
        return SpaceRoomLink{{*server}, {*channel}, static_cast<int>(*room), floor};
    }

    void Directory::notice(Problem problem, const api::Failure& failure) const {
        if (state_ == State::Ended)
            return;
        if (listener_.failed)
            listener_.failed(problem, failure);
        else if (listener_.notice)
            listener_.notice(problem);
    }

    void Directory::create_server(std::string_view name, std::string_view description, std::string_view username) {
        if (state_ != State::Live || !can_create_server(name, description, username)) {
            return;
        }
        const auto described = api::trimmed(description);
        ask(&handlers::RestApi::servers_create,
            handlers::ServersCreate{
                .body =
                    handlers::ServerCreate{
                        .name = std::string(api::trimmed(name)),
                        .description = described.empty() ? std::nullopt : std::optional(std::string(described)),
                        .username = server_username(username).empty()
                                        ? std::nullopt
                                        : std::optional(api::Nullable<std::string>{server_username(username)}),
                    }},
            [this](const api::Answer<handlers::ServersCreate>& created) {
                if (!created) {
                    const auto& failure = created.error();
                    notice(failure.status == 409 && failure.code == "server_username_taken"
                               ? Problem::UsernameTaken
                               : Problem::CreateServerFailed,
                           failure);
                    return;
                }
                list(summary_of(*created));
                if (selection_.server != created->id) {
                    select(created->id);
                }
                take(*created);
                if (listener_.server_created && state_ == State::Live && selection_.server == created->id &&
                    document_ && document_->id == created->id)
                    listener_.server_created();
            });
    }

    std::string Directory::server_username(std::string_view input) {
        input = api::trimmed(input);
        if (input.starts_with('@'))
            input.remove_prefix(1);
        std::string value(input);
        std::ranges::transform(value, value.begin(), [](char c) {
            return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
        });
        return value;
    }

    bool Directory::valid_server_username(std::string_view input) {
        const auto value = server_username(input);
        if (value.empty())
            return api::trimmed(input).empty();
        return value.size() >= handlers::limits::kServerUsername.min_length &&
               value.size() <= handlers::limits::kServerUsername.max_length && std::ranges::all_of(value, [](char c) {
                   return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
               });
    }

    bool Directory::can_set_server_username(std::string_view input) const {
        return document_ && has_permission(handlers::Permission::ManageServer) && valid_server_username(input) &&
               server_username(input) !=
                   document_->username.value_or(api::Nullable<std::string>{}).as_optional().value_or("");
    }

    void Directory::set_server_username(std::string_view input) {
        if (state_ != State::Live || !can_set_server_username(input))
            return;
        const auto value = server_username(input);
        update_server({.username = value.empty() ? api::Nullable<std::string>{} : api::Nullable<std::string>{value}});
    }

    bool Directory::valid_server_tag(std::string_view text, std::string_view icon, std::string_view color) {
        constexpr std::array<std::string_view, 42> icons{
            "star",    "heart",         "bolt",   "shield",      "crown",        "gem",       "star-six",
            "menorah", "scroll",        "shofar", "pomegranate", "olive-branch", "sword",     "dragon",
            "potion",  "staff",         "castle", "rune",        "leaf",         "tree",      "mountain",
            "wave",    "snowflake",     "flame",  "planet",      "comet",        "rocket",    "satellite",
            "moon",    "constellation", "chip",   "terminal",    "gear",         "robot",     "circuit",
            "antenna", "pizza",         "burger", "sushi",       "donut",        "ice-cream", "coffee"};
        return text.size() >= handlers::limits::kServerTagText.min_length &&
               text.size() <= handlers::limits::kServerTagText.max_length &&
               std::ranges::all_of(
                   text,
                   [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }) &&
               std::ranges::find(icons, icon) != icons.end() && color.size() == 7 && color.front() == '#' &&
               std::ranges::all_of(color.substr(1), [](char c) {
                   return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
               });
    }

    bool Directory::can_set_server_tag(std::string_view text, std::string_view icon, std::string_view color) const {
        if (state_ == State::Ended || !document_ || !has_permission(handlers::Permission::ManageServer) ||
            !valid_server_tag(text, icon, color))
            return false;
        return document_->tag.value_or(api::Nullable<handlers::ServerTag>{}).as_optional() !=
               std::optional(server_tag(text, icon, color));
    }

    void Directory::set_server_tag(std::string_view text, std::string_view icon, std::string_view color) {
        if (state_ != State::Live)
            return;

        if (!can_set_server_tag(text, icon, color))
            return;
        update_server({.tag = api::Nullable<handlers::ServerTag>{server_tag(text, icon, color)}});
    }

    void Directory::clear_server_tag() {
        if (state_ != State::Live || !document_ || !has_permission(handlers::Permission::ManageServer) ||
            !document_->tag || !document_->tag->as_optional())
            return;
        update_server({.tag = api::Nullable<handlers::ServerTag>{}});
    }

    void Directory::search_servers(std::string_view input) {
        if (state_ != State::Live)
            return;
        const auto request = ++discovery_asked_;
        public_servers_.clear();
        discovery_problem_.reset();
        discovery_state_ = DiscoveryState::Idle;
        const auto query = server_username(input);
        if (query.empty() || query.size() > handlers::limits::kServerUsername.max_length ||
            !std::ranges::all_of(query,
                                 [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; })) {
            if (listener_.discovery)
                listener_.discovery();
            return;
        }
        discovery_state_ = DiscoveryState::Searching;
        if (listener_.discovery)
            listener_.discovery();
        ask(&handlers::RestApi::servers_search,
            handlers::ServersSearch{.body = {.query = query}},
            [this, request](const api::Answer<handlers::ServersSearch>& reply) {
                if (request != discovery_asked_)
                    return;
                discovery_state_ = DiscoveryState::Idle;
                if (reply)
                    public_servers_ = *reply;
                else
                    discovery_problem_ = Problem::SearchServersFailed;
                if (listener_.discovery)
                    listener_.discovery();
            });
    }

    void Directory::join_server(handlers::ServerId server) {
        if (state_ != State::Live || discovery_busy() ||
            std::ranges::find(public_servers_, server, &handlers::PublicServer::id) == public_servers_.end())
            return;
        const auto request = ++discovery_asked_;
        discovery_state_ = DiscoveryState::Joining;
        discovery_problem_.reset();
        if (listener_.discovery)
            listener_.discovery();
        ask(&handlers::RestApi::servers_join,
            handlers::ServersJoin{.server_id = server},
            [this, request](const api::Answer<handlers::ServersJoin>& reply) {
                if (request != discovery_asked_)
                    return;
                discovery_state_ = DiscoveryState::Idle;
                if (!reply) {
                    discovery_problem_ = reply.error().status == 404   ? Problem::PublicServerUnavailable
                                         : reply.error().status == 409 ? Problem::MembershipLimit
                                                                       : Problem::JoinServerFailed;
                    if (listener_.discovery)
                        listener_.discovery();
                    return;
                }
                list(summary_of(*reply));
                select(reply->id);
                take(*reply);
                if (listener_.discovery)
                    listener_.discovery();
                if (listener_.public_joined)
                    listener_.public_joined();
            });
    }

    const std::vector<handlers::PublicServer>& Directory::public_servers() const noexcept { return public_servers_; }
    bool Directory::discovery_busy() const noexcept { return discovery_state_ != DiscoveryState::Idle; }
    std::optional<Directory::Problem> Directory::discovery_problem() const noexcept { return discovery_problem_; }

    void Directory::rename_server(std::string_view name) {
        if (state_ != State::Live || !selection_.server || !can_rename_server(name)) {
            return;
        }
        ask(&handlers::RestApi::servers_patch,
            handlers::ServersPatch{.server_id = *selection_.server,
                                   .body = handlers::ServerUpdate{.name = std::string(api::trimmed(name)),
                                                                  .description = std::nullopt,
                                                                  .system_channel_id = std::nullopt}},
            [this](const api::Answer<handlers::ServersPatch>& server) {
                if (!server) {
                    notice(Problem::RenameServerFailed, server.error());
                    return;
                }
                take(*server);
            });
    }

    bool Directory::can_describe_server(std::string_view description) const {
        return document_ && has_permission(handlers::Permission::ManageServer) && api::valid_description(description) &&
               api::trimmed(description) != document_->description.as_optional().value_or(std::string());
    }

    void Directory::set_server_appearance_accent(std::optional<std::string> accent) {
        if (state_ != State::Live || !document_ || !has_permission(handlers::Permission::ManageServer))
            return;

        const api::Nullable<std::string> next{std::move(accent)};
        if (document_->appearance_accent.value_or(api::Nullable<std::string>{}) == next)
            return;

        ask(&handlers::RestApi::servers_appearance_patch,
            handlers::ServersAppearancePatch{.server_id = document_->id, .body = {.appearance_accent = next}},
            [this](const api::Answer<handlers::ServersAppearancePatch>& server) {
                if (!server) {
                    notice(Problem::UpdateServerFailed, server.error());
                    return;
                }
                take(*server);
            });
    }

    void Directory::describe_server(std::string_view description) {
        if (state_ != State::Live || !can_describe_server(description)) {
            return;
        }
        const auto described = api::trimmed(description);
        update_server({.name = std::nullopt,
                       .description = described.empty() ? api::Nullable<std::string>{}
                                                        : api::Nullable<std::string>{std::string(described)},
                       .system_channel_id = std::nullopt});
    }

    void Directory::set_system_channel(std::optional<handlers::ChannelId> channel) {
        if (state_ != State::Live || !document_ || !has_permission(handlers::Permission::ManageServer)) {
            return;
        }
        if (channel) {
            const auto* text = this->channel(*channel);
            if (text == nullptr || text->kind != handlers::ChannelKind::Text) {
                return;
            }
        }
        const api::Nullable<handlers::ChannelId> next(channel);
        if (document_->system_channel_id.value_or(api::Nullable<handlers::ChannelId>{}) == next) {
            return;
        }
        update_server({.name = std::nullopt, .description = std::nullopt, .system_channel_id = next});
    }

    bool Directory::can_set_afk_timeout_minutes(int minutes) const {
        return state_ == State::Live && document_ && has_permission(handlers::Permission::ManageServer) &&
               minutes >= 1 && minutes <= 4320 && minutes != document_->afk_timeout_minutes.value_or(4320);
    }

    void Directory::set_afk_timeout_minutes(int minutes) {
        if (!can_set_afk_timeout_minutes(minutes))
            return;

        update_server({.name = std::nullopt,
                       .description = std::nullopt,
                       .system_channel_id = std::nullopt,
                       .afk_timeout_minutes = minutes});
    }

    void Directory::update_server(const handlers::ServerUpdate& body) {
        if (state_ != State::Live)
            return;

        ask(&handlers::RestApi::servers_patch,
            handlers::ServersPatch{.server_id = document_->id, .body = body},
            [this](const api::Answer<handlers::ServersPatch>& server) {
                if (!server) {
                    notice(server.error().status == 409 ? Problem::UsernameTaken : Problem::UpdateServerFailed,
                           server.error());
                    return;
                }
                take(*server);
            });
    }

    void Directory::set_server_avatar(std::string png) {
        if (state_ != State::Live || !selection_.server || png.empty() ||
            !has_permission(handlers::Permission::ManageServer)) {
            return;
        }
        ask(&handlers::RestApi::servers_avatar_put,
            handlers::ServersAvatarPut{
                .server_id = *selection_.server,
                .file = {.name = "avatar.png", .bytes = std::move(png), .mime_type = "image/png"}},
            [this](const api::Answer<handlers::ServersAvatarPut>& server) {
                if (!server) {
                    notice(Problem::ServerAvatarFailed, server.error());
                    return;
                }
                take(*server);
            });
    }

    void Directory::read_server_avatar(std::function<void(const std::string&)> taken) {
        if (state_ != State::Live)
            return;

        const auto* selected = selected_server();
        if (restored() || selected == nullptr || !selected->avatar_url.as_optional()) {
            return;
        }
        // The URL ends with the revision: /servers/{id}/avatar/{sha256}.
        const std::string& url = *selected->avatar_url.as_optional();
        ask(&handlers::RestApi::servers_avatar_revision_get,
            handlers::ServersAvatarRevisionGet{.server_id = selected->id, .revision = url.substr(url.rfind('/') + 1)},
            [taken = std::move(taken)](const api::Answer<handlers::ServersAvatarRevisionGet>& avatar) {
                taken(avatar ? avatar->bytes : std::string());
            });
    }

    void Directory::create_channel(std::string_view name, handlers::ChannelKind kind) {
        if (state_ != State::Live || restored() || !selection_.server || !can_create_channel(name)) {
            return;
        }
        ask(&handlers::RestApi::servers_channels_create,
            handlers::ServersChannelsCreate{.server_id = *selection_.server,
                                            .body = handlers::ChannelCreate{.name = std::string(api::trimmed(name)),
                                                                            .kind = kind,
                                                                            .position = std::nullopt}},
            [this](const api::Answer<handlers::ServersChannelsCreate>& server) {
                if (!server) {
                    notice(Problem::CreateChannelFailed, server.error());
                    return;
                }
                take(*server);
            });
    }

    void Directory::rename_channel(handlers::ChannelId channel, std::string_view name) {
        if (state_ != State::Live || !selection_.server || !can_rename_channel(channel, name)) {
            return;
        }
        ask(&handlers::RestApi::servers_channels_patch,
            handlers::ServersChannelsPatch{.server_id = *selection_.server,
                                           .channel_id = channel,
                                           .body = handlers::ChannelUpdate{.name = std::string(api::trimmed(name)),
                                                                           .position = std::nullopt,
                                                                           .media = std::nullopt}},
            [this](const api::Answer<handlers::ServersChannelsPatch>& server) {
                if (!server) {
                    notice(Problem::RenameChannelFailed, server.error());
                    return;
                }
                take(*server);
            });
    }

    void Directory::set_channel_media(handlers::ChannelId channel, const handlers::ChannelMedia& media) {
        if (state_ != State::Live)
            return;

        const auto* found = this->channel(channel);
        if (restored() || !selection_.server || !found ||
            (found->kind != handlers::ChannelKind::Voice && found->kind != handlers::ChannelKind::Space)) {
            return;
        }
        ask(&handlers::RestApi::servers_channels_patch,
            handlers::ServersChannelsPatch{
                .server_id = *selection_.server,
                .channel_id = channel,
                .body = handlers::ChannelUpdate{.name = std::nullopt, .position = std::nullopt, .media = media}},
            [this](const api::Answer<handlers::ServersChannelsPatch>& server) {
                if (!server) {
                    notice(Problem::ChannelMediaFailed, server.error());
                    return;
                }
                take(*server);
            });
    }

    void Directory::set_channel_media_and_voice_region(handlers::ChannelId channel,
                                                       std::optional<handlers::ChannelMedia> media,
                                                       std::string_view voice_region) {
        if (state_ != State::Live)
            return;

        const auto* found = this->channel(channel);
        if (restored() || !selection_.server || !found || found->kind != handlers::ChannelKind::Voice ||
            !has_permission(handlers::Permission::ManageChannels, channel))
            return;

        const std::string selected_region{voice_region};
        if (!selected_region.empty() && std::ranges::find(voice_regions_, selected_region) == voice_regions_.end())
            return;
        const api::Nullable<std::string> region =
            selected_region.empty() ? api::Nullable<std::string>{} : api::Nullable<std::string>{selected_region};

        ask(&handlers::RestApi::servers_channels_patch,
            handlers::ServersChannelsPatch{.server_id = *selection_.server,
                                           .channel_id = channel,
                                           .body =
                                               handlers::ChannelUpdate{
                                                   .name = std::nullopt,
                                                   .position = std::nullopt,
                                                   .media = std::move(media),
                                                   .voice_region = region,
                                               }},
            [this](const api::Answer<handlers::ServersChannelsPatch>& server) {
                if (!server) {
                    notice(Problem::ChannelMediaFailed, server.error());
                    return;
                }
                take(*server);
            });
    }

    void Directory::load_voice_regions() {
        if (state_ != State::Live || voice_regions_loading_)
            return;

        voice_regions_loading_ = true;
        const auto request = ++voice_regions_asked_;
        if (listener_.voice_regions)
            listener_.voice_regions();

        ask(&handlers::RestApi::servers_voice_regions_list,
            handlers::ServersVoiceRegionsList{},
            [this, request](const api::Answer<handlers::ServersVoiceRegionsList>& reply) {
                if (request != voice_regions_asked_)
                    return;

                voice_regions_loading_ = false;
                if (reply) {
                    voice_regions_ = reply->regions;
                    voice_regions_loaded_ = true;
                }
                if (listener_.voice_regions)
                    listener_.voice_regions();
            });
    }

    const std::vector<std::string>& Directory::voice_regions() const noexcept { return voice_regions_; }

    bool Directory::voice_regions_loading() const noexcept { return voice_regions_loading_; }

    bool Directory::voice_regions_available() const noexcept { return voice_regions_loaded_; }

    std::string Directory::channel_voice_region(handlers::ChannelId channel) const {
        const auto* found = this->channel(channel);
        return found && found->voice_region ? *found->voice_region : std::string{};
    }

    bool Directory::is_ordinary_voice_channel(handlers::ChannelId channel) const {
        const auto* found = this->channel(channel);
        return found && found->kind == handlers::ChannelKind::Voice;
    }

    bool Directory::can_edit_server_media_template() const {
        return state_ == State::Live && document_ && selection_.server == document_->id &&
               has_permission(handlers::Permission::ManageServer);
    }

    bool Directory::can_apply_server_media_template() const {
        if (!can_edit_server_media_template())
            return false;

        return std::ranges::all_of(document_->channels, [this](const auto& channel) {
            return channel.kind != handlers::ChannelKind::Voice ||
                   has_permission(handlers::Permission::ManageChannels, channel.id);
        });
    }

    bool Directory::server_media_template_saving() const noexcept { return server_media_template_saving_; }

    std::optional<handlers::ChannelMedia> Directory::selected_server_media_template() const {
        if (!document_ || selection_.server != document_->id)
            return std::nullopt;
        return document_->channel_media_template;
    }

    void Directory::set_server_media_template(const handlers::ChannelMedia& media, bool apply_to_existing) {
        if (server_media_template_saving_ || !can_edit_server_media_template() ||
            (apply_to_existing && !can_apply_server_media_template()))
            return;

        const auto server = *selection_.server;
        const auto generation = selection_generation_;
        const auto request = ++server_media_template_asked_;
        server_media_template_saving_ = true;
        if (listener_.server_media_template)
            listener_.server_media_template(false);

        ask(&handlers::RestApi::servers_patch,
            handlers::ServersPatch{
                .server_id = server,
                .body =
                    handlers::ServerUpdate{
                        .channel_media_template =
                            handlers::ServerChannelMediaTemplateUpdate{
                                .media = media,
                                .apply_to_existing = apply_to_existing ? std::optional(true) : std::nullopt,
                            },
                    },
            },
            [this, server, generation, request](const api::Answer<handlers::ServersPatch>& answer) {
                if (request != server_media_template_asked_)
                    return;

                server_media_template_saving_ = false;
                if (listener_.server_media_template)
                    listener_.server_media_template(false);

                if (state_ != State::Live || selection_.server != server || selection_generation_ != generation)
                    return;
                if (!answer) {
                    notice(Problem::UpdateServerFailed, answer.error());
                    return;
                }

                take(*answer);
                if (listener_.server_media_template)
                    listener_.server_media_template(true);
            });
    }

    void Directory::reset_server_media_template() {
        ++server_media_template_asked_;
        if (!server_media_template_saving_)
            return;

        server_media_template_saving_ = false;
        if (listener_.server_media_template)
            listener_.server_media_template(false);
    }

    bool Directory::can_delete_channel(handlers::ChannelId channel) const {
        return selection_.server && has_permission(handlers::Permission::ManageChannels, channel);
    }

    void Directory::set_channel_appearance_accent(handlers::ChannelId channel, std::optional<std::string> accent) {
        const auto* found = this->channel(channel);
        if (state_ != State::Live || restored() || !selection_.server || !found ||
            !has_permission(handlers::Permission::ManageChannels, channel))
            return;

        const api::Nullable<std::string> next{std::move(accent)};
        if (found->appearance_accent.value_or(api::Nullable<std::string>{}) == next)
            return;

        ask(&handlers::RestApi::servers_channels_appearance_patch,
            handlers::ServersChannelsAppearancePatch{.server_id = *selection_.server,
                                                     .channel_id = channel,
                                                     .body = {.appearance_accent = next}},
            [this](const api::Answer<handlers::ServersChannelsAppearancePatch>& server) {
                if (!server) {
                    notice(Problem::UpdateChannelAppearanceFailed, server.error());
                    return;
                }
                take(*server);
            });
    }

    bool Directory::channel_deleting() const noexcept {
        return state_ != State::Ended && deleting_channel_.has_value();
    }

    std::optional<Directory::Problem> Directory::channel_delete_problem() const noexcept {
        return channel_delete_problem_;
    }

    void Directory::notify_channel_deletion() {
        if (listener_.channel_deletion)
            listener_.channel_deletion();
    }

    void Directory::reset_channel_deletion() {
        ++channel_deletes_asked_;
        deleting_channel_.reset();
        channel_delete_problem_.reset();
        notify_channel_deletion();
    }

    void Directory::delete_channel(handlers::ChannelId channel) {
        if (state_ != State::Live)
            return;

        if (channel_deleting() || !can_delete_channel(channel))
            return;
        const auto server = *selection_.server;
        const auto serial = ++channel_deletes_asked_;
        deleting_channel_ = channel;
        channel_delete_problem_.reset();
        notify_channel_deletion();
        ask(&handlers::RestApi::servers_channels_delete,
            handlers::ServersChannelsDelete{.server_id = server, .channel_id = channel},
            [this, server, channel, serial](const auto& reply) {
                if (serial != channel_deletes_asked_ || selection_.server != server)
                    return;
                deleting_channel_.reset();
                if (!reply) {
                    channel_delete_problem_ = reply.error().fault == api::Fault::Forbidden
                                                  ? Problem::ChannelDeleteDenied
                                                  : Problem::DeleteChannelFailed;
                    notice(*channel_delete_problem_, reply.error());
                }
                if (reply || reply.error().fault == api::Fault::Forbidden ||
                    reply.error().fault == api::Fault::NotFound) {
                    ask(&handlers::RestApi::servers_get,
                        handlers::ServersGet{.server_id = server},
                        [this, server, serial, deleted = reply.has_value()](const auto& document) {
                            if (serial != channel_deletes_asked_ || selection_.server != server)
                                return;
                            if (document)
                                take(*document);
                            else if (document.error().fault == api::Fault::NotFound)
                                drop(server);
                            else if (deleted) {
                                channel_delete_problem_ = Problem::ChannelDeleteRefreshFailed;
                                notice(*channel_delete_problem_, document.error());
                                notify_channel_deletion();
                            }
                        });
                }
                notify_channel_deletion();
                if (reply && listener_.channel_deleted)
                    listener_.channel_deleted(channel);
            });
    }

    void Directory::preview_invite(std::string_view input, std::string_view api_origin) {
        if (state_ == State::Paused) {
            const auto code = invite_code(input, api_origin);
            wanted_invite_preview_ = code ? std::optional(std::string(*code)) : std::nullopt;
            invite_preview_.reset();
            return;
        }
        if (state_ != State::Live)
            return;

        wanted_invite_preview_.reset();
        const auto code = invite_code(input, api_origin);
        const bool closed = api::trimmed(input).empty();
        // The dialog also clears its preview after submitting a join.
        if (!closed && (!code || *code != invite_preview_.code()))
            ++invite_accept_asked_;
        invite_preview_.show(closed, code ? std::optional(std::string(*code)) : std::nullopt);
    }

    void Directory::load_invite_card(std::string_view code) {
        if (state_ == State::Paused) {
            if (api::valid_invite_code(code)) {
                wanted_invite_cards_.insert(std::string(code));
                while (wanted_invite_cards_.size() > InviteCards::kInviteCardLimit)
                    wanted_invite_cards_.erase(wanted_invite_cards_.begin());
            }
            return;
        }
        if (state_ != State::Live)
            return;
        invite_cards_.load(code);
    }

    const InviteCards::Card* Directory::invite_card(std::string_view code) const { return invite_cards_.card(code); }

    const std::optional<handlers::InvitePreview>& Directory::invite_preview() const noexcept {
        return invite_preview_.preview();
    }
    const std::string& Directory::invite_preview_code() const noexcept { return invite_preview_.code(); }
    bool Directory::invite_preview_loading() const noexcept { return invite_preview_.loading(); }
    std::optional<Directory::InvitePreviewProblem> Directory::invite_preview_problem() const noexcept {
        return invite_preview_.problem();
    }

    void Directory::accept_invite(std::string_view input, std::string_view api_origin) {
        if (state_ != State::Live)
            return;

        const auto code = invite_code(input, api_origin);
        if (!code) {
            return;
        }
        const auto request = ++invite_accept_asked_;
        const auto selected = selection_generation_;
        const auto account = requests_generation_;
        ask(&handlers::RestApi::invites_accept_context,
            handlers::InvitesAcceptContext{.code = std::string(*code)},
            [this, request, selected, account](const api::Answer<handlers::InvitesAcceptContext>& reply) {
                if (request != invite_accept_asked_ || selected != selection_generation_)
                    return;
                if (!reply) {
                    auto problem = Problem::AcceptInviteFailed;
                    if (reply.error().code == "invite_invalid")
                        problem = Problem::InvalidInvite;
                    else if (reply.error().code == "invite_expired")
                        problem = Problem::ExpiredInvite;
                    else if (reply.error().code == "invite_exhausted")
                        problem = Problem::ExhaustedInvite;
                    else if (reply.error().fault == api::Fault::NotFound)
                        problem = Problem::InvalidInvite;
                    notice(problem, reply.error());
                    return;
                }
                // Cache the complete document before selecting it. Selection listeners
                // can then resolve the target without racing a second document GET.
                take(reply->server);
                if (state_ != State::Live || account != requests_generation_ || request != invite_accept_asked_ ||
                    selected != selection_generation_)
                    return;
                const auto expected = selected + (selection_.server != reply->server.id ? 1 : 0);
                if (selection_.server != reply->server.id)
                    select(reply->server.id);
                if (state_ != State::Live || account != requests_generation_ || request != invite_accept_asked_ ||
                    selection_generation_ != expected || selection_.server != reply->server.id)
                    return;
                if (listener_.invite_accepted)
                    listener_.invite_accepted(reply->server.id, reply->target_channel_id.as_optional(), request);
            });
    }

    ServerInvites& Directory::server_invites() & noexcept { return invites_; }
    const ServerInvites& Directory::server_invites() const& noexcept { return invites_; }

    void Directory::search_users(std::string_view query) {
        if (state_ != State::Live)
            return;
        const auto asked = ++users_asked_;
        query_ = std::string(api::trimmed(query));
        found_.clear();
        if (query_.empty() || api::length(query_) > api::kUserQueryMaxLength) {
            show_users(true);
            return;
        }
        ask(&handlers::RestApi::users_list,
            handlers::UsersList{.body = handlers::UserFilter{.ids = std::nullopt,
                                                             .query = query_,
                                                             .limit = handlers::defaults::kUserFilterLimit}},
            [this, asked](const api::Answer<handlers::UsersList>& users) {
                if (asked != users_asked_) {
                    return;
                }
                if (!users) {
                    notice(Problem::UsersFailed, users.error());
                    return;
                }
                users_.offer(*users);
                found_ = *users;
                show_users(true);
            });
    }

    bool Directory::cancel_user_search() {
        if (state_ == State::Ended)
            return false;
        ++users_asked_;
        const bool had_results = !query_.empty() || !found_.empty() || !invitable_.empty();
        query_.clear();
        found_.clear();
        if (!had_results)
            return false;
        invitable_.clear();
        listener_.users();
        return true;
    }

    bool Directory::user_invite_pending(handlers::UserId user) const {
        if (!selection_.server)
            return false;
        const auto it = user_invites_.find({*selection_.server, user});
        return it != user_invites_.end() && it->second.state != UserInviteState::Sent;
    }

    bool Directory::user_invite_sent(handlers::UserId user) const {
        if (!selection_.server)
            return false;
        const auto it = user_invites_.find({*selection_.server, user});
        return it != user_invites_.end() && it->second.state == UserInviteState::Sent;
    }

    void Directory::cancel_user_invites() {
        ++user_invites_generation_;
        const auto removed = std::erase_if(user_invites_, [](const auto& entry) {
            return entry.second.state == UserInviteState::Creating;
        });
        if (removed)
            listener_.users();
    }

    void Directory::invite_user(handlers::UserId user, std::string_view api_origin) {
        if (state_ != State::Live || selected_server() == nullptr || user.value <= 0 || user == user_id_ ||
            !has_permission(handlers::Permission::CreateInvite) || user_invite_pending(user) ||
            user_invite_sent(user)) {
            return;
        }
        if (document_ &&
            std::ranges::any_of(document_->members, [user](const auto& member) { return member.user.id == user; }))
            return;
        auto origin = std::string(api::trimmed(api_origin));
        while (origin.ends_with('/')) origin.pop_back();
        if (!origin_path(origin, origin))
            return;
        const auto server = *selection_.server;
        const auto key = std::pair{server, user};
        const auto generation = user_invites_generation_;
        const auto request = ++user_invites_asked_;
        user_invites_.emplace(key, UserInvite{.state = UserInviteState::Creating, .request = request});
        listener_.users();
        if (generation != user_invites_generation_ || state_ != State::Live)
            return;
        ask(&handlers::RestApi::servers_invites_create_configured,
            handlers::ServersInvitesCreateConfigured{.server_id = server, .body = {}},
            [this, server, user, key, generation, request, origin = std::move(origin)](
                const api::Answer<handlers::ServersInvitesCreateConfigured>& invite) {
                if (generation != user_invites_generation_)
                    return;
                if (selection_.server != server || !has_permission(handlers::Permission::CreateInvite)) {
                    cancel_user_invites();
                    return;
                }
                // The default DM code joins history without becoming a sharing-create result.
                invites_.refresh();
                if (generation != user_invites_generation_)
                    return;
                if (!invite) {
                    user_invites_.erase(key);
                    listener_.users();
                    if (generation == user_invites_generation_ && selection_.server == server &&
                        !user_invites_.contains(key))
                        notice(invite.error().fault == api::Fault::Conflict ? Problem::InviteLimitReached
                                                                            : Problem::SendInviteFailed,
                               invite.error());
                    return;
                }
                // Closing can cancel creation, but an issued DM keeps its repeat guard
                // and account-valid acknowledgment independently of dialog presentation.
                user_invites_.at(key).state = UserInviteState::Delivering;
                ask(&handlers::RestApi::dm_messages_create,
                    handlers::DmMessagesCreate{.user_id = user,
                                               .body = {.content = invite_link(invite->code, origin),
                                                        .attachment_ids = std::nullopt,
                                                        .gif_id = std::nullopt}},
                    [this, key, generation, request](const api::Answer<handlers::DmMessagesCreate>& message) {
                        const auto entry = user_invites_.find(key);
                        if (entry == user_invites_.end() || entry->second.request != request ||
                            entry->second.state != UserInviteState::Delivering)
                            return;
                        if (message)
                            entry->second.state = UserInviteState::Sent;
                        else
                            user_invites_.erase(entry);
                        listener_.users();
                        if (!message && generation == user_invites_generation_ && selection_.server == key.first &&
                            !user_invites_.contains(key))
                            notice(Problem::SendInviteFailed, message.error());
                    });
            });
    }

    void Directory::leave_server(handlers::ServerId server) {
        if (state_ != State::Live || !confirmed(server) || this->server(server) == nullptr) {
            return;
        }
        departing_.insert(server);
        ask(&handlers::RestApi::servers_leave,
            handlers::ServersLeave{.server_id = server},
            [this, server](const api::Answer<handlers::ServersLeave>& left) {
                if (!left) {
                    departing_.erase(server);
                    notice(Problem::LeaveServerFailed, left.error());
                    return;
                }
                drop(server);
                departing_.erase(server);
            });
    }

    void Directory::delete_server(handlers::ServerId server) {
        if (state_ != State::Live)
            return;

        const auto* held = this->server(server);
        if (!confirmed(server) || held == nullptr) {
            return;
        }
        if (held->authorization_mode == handlers::AuthorizationMode::Roles ? held->owner_id != user_id_
                                                                           : !owner(held->role)) {
            listener_.notice(Problem::NotOwner);
            return;
        }
        departing_.insert(server);
        ask(&handlers::RestApi::servers_delete,
            handlers::ServersDelete{.server_id = server},
            [this, server](const api::Answer<handlers::ServersDelete>& deleted) {
                if (!deleted) {
                    departing_.erase(server);
                    notice(Problem::DeleteServerFailed, deleted.error());
                    return;
                }
                drop(server);
                departing_.erase(server);
            });
    }

    bool Directory::can_kick_member(handlers::UserId user) const { return rights().can_kick_member(user); }

    bool Directory::member_kicking() const noexcept { return state_ != State::Ended && kicking_member_.has_value(); }
    std::optional<Directory::Problem> Directory::kick_problem() const noexcept { return kick_problem_; }

    void Directory::kick_member(handlers::UserId user) {
        if (state_ != State::Live)
            return;

        if (member_kicking() || !can_kick_member(user))
            return;
        const auto server = document_->id;
        const auto serial = ++kicks_asked_;
        kicking_member_ = user;
        kick_problem_.reset();
        notify_roles();
        ask(&handlers::RestApi::servers_members_kick,
            handlers::ServersMembersKick{.server_id = server, .user_id = user},
            [this, server, serial](const auto& reply) {
                if (serial != kicks_asked_ || selection_.server != server)
                    return;
                kicking_member_.reset();
                if (reply) {
                    reload_selected_server(server);
                } else {
                    kick_problem_ =
                        reply.error().fault == api::Fault::Forbidden ? Problem::KickDenied : Problem::KickMemberFailed;
                    notice(*kick_problem_, reply.error());
                    if (reply.error().fault == api::Fault::Forbidden || reply.error().fault == api::Fault::NotFound)
                        reload_selected_server(server);
                }
                notify_roles();
            });
    }

    const std::vector<handlers::Channel>& Directory::channels() const noexcept {
        return document_ ? document_->channels : kNoChannels;
    }

    const handlers::ServerSummary* Directory::server(handlers::ServerId id) const {
        const auto it = std::ranges::find(servers_, id, &handlers::ServerSummary::id);
        return it != servers_.end() ? &*it : nullptr;
    }

    const handlers::ServerSummary* Directory::selected_server() const {
        return selection_.server ? server(*selection_.server) : nullptr;
    }

    const handlers::Channel* Directory::channel(handlers::ChannelId id) const {
        const auto& held = channels();
        const auto it = std::ranges::find(held, id, &handlers::Channel::id);
        return it != held.end() ? &*it : nullptr;
    }

    const handlers::Channel* Directory::server_channel(handlers::ServerId server, handlers::ChannelId id) const {
        const auto cached = channel_cache_.find(server);
        if (cached == channel_cache_.end())
            return nullptr;
        const auto it = std::ranges::find(cached->second.channels, id, &handlers::Channel::id);
        return it != cached->second.channels.end() ? &*it : nullptr;
    }

    bool Directory::is_voice_channel(handlers::ChannelId id) const {
        const auto* found = channel(id);
        if (found == nullptr) {
            return false;
        }
        switch (found->kind) {
            case handlers::ChannelKind::Voice:
                return true;
            case handlers::ChannelKind::Text:
            case handlers::ChannelKind::Space:
            case handlers::ChannelKind::Unknown:
                return false;
        }
        LOG_ERROR() << "Directory: unknown channel kind " << static_cast<int>(found->kind);
        return false;
    }

    std::vector<handlers::ChannelId> Directory::voice_channel_ids() const {
        std::vector<handlers::ChannelId> ids;
        for (const auto& channel : channels()) {
            if (is_voice_channel(channel.id)) {
                ids.push_back(channel.id);
            }
        }
        return ids;
    }

    bool Directory::can_manage_selected_server() const {
        return selected_server() && has_permission(handlers::Permission::ManageChannels);
    }

    std::optional<std::vector<handlers::Permission>> Directory::channel_permissions(handlers::ServerId id,
                                                                                    handlers::ChannelId channel) const {
        const auto* summary = server(id);
        if (summary && !confirmed(id))
            return std::vector<handlers::Permission>{};
        if (!summary || !summary->permissions)
            return std::nullopt;
        const auto cache = channel_cache_.find(id);
        if (cache == channel_cache_.end() || cache->second.version != summary->version)
            return std::nullopt;
        const auto found = std::ranges::find(cache->second.channels, channel, &handlers::Channel::id);
        if (found == cache->second.channels.end())
            return std::vector<handlers::Permission>{};
        return found->permissions;
    }

    void Directory::refresh_permissions(handlers::ServerId id, bool retry) {
        if (state_ != State::Live)
            return;

        const auto* summary = server(id);
        if (!live_servers_.contains(id) || !summary || !summary->permissions)
            return;
        const auto cache = channel_cache_.find(id);
        if (cache != channel_cache_.end() && cache->second.version == summary->version)
            return;
        if (retry)
            permission_failures_.erase(id);
        if (permission_failures_.contains(id) && permission_failures_.at(id) == summary->version)
            return;
        if (permission_requests_.contains(id) && permission_requests_.at(id) == summary->version)
            return;
        permission_requests_[id] = summary->version;
        ask(&handlers::RestApi::servers_get,
            handlers::ServersGet{.server_id = id},
            [this, id, version = summary->version](const auto& reply) {
                const auto pending = permission_requests_.find(id);
                if (pending == permission_requests_.end() || pending->second != version)
                    return;
                permission_requests_.erase(pending);
                const auto* latest = server(id);
                if (!latest || latest->version > version)
                    return;
                if (reply) {
                    if (reply->version < latest->version) {
                        permission_failures_[id] = version;
                        return;
                    }
                    permission_failures_.erase(id);
                    take(*reply);
                } else if (reply.error().fault == api::Fault::NotFound) {
                    drop(id);
                } else if (reply.error().fault == api::Fault::Forbidden) {
                    invalidate(id);
                } else {
                    permission_failures_[id] = version;
                    return;
                }
                notify_roles();
            });
    }

    Rights Directory::rights() const {
        if (state_ != State::Live || restored())
            return {user_id_, nullptr, nullptr};
        return {user_id_, document_ ? &*document_ : nullptr, selected_server()};
    }

    bool Directory::roles_supported() const { return rights().roles_supported(); }
    bool Directory::roles_enabled() const { return rights().roles_enabled(); }
    bool Directory::is_owner() const { return rights().is_owner(); }

    bool Directory::has_permission(handlers::Permission permission, std::optional<handlers::ChannelId> id) const {
        if (restored()) {
            if (state_ == State::Ended || permission != handlers::Permission::ViewChannel)
                return false;
            return Rights(user_id_, document_ ? &*document_ : nullptr, selected_server())
                .has_permission(permission, id);
        }
        return rights().has_permission(permission, id);
    }

    int Directory::highest_role_position(handlers::UserId user) const { return rights().highest_role_position(user); }

    bool Directory::can_edit_role(handlers::RoleId id) const { return rights().can_edit_role(id); }
    bool Directory::can_manage_roles() const { return rights().can_manage_roles(); }

    Directory::RoleAssignment
    Directory::role_assignment(handlers::UserId user, handlers::RoleId id, bool assigned) const {
        return rights().role_assignment(user, id, assigned);
    }

    bool Directory::can_assign_role(handlers::UserId user, handlers::RoleId id, bool assigned) const {
        return role_assignment(user, id, assigned) == RoleAssignment::Allowed;
    }

    bool Directory::can_edit_overwrite(handlers::ChannelId channel,
                                       std::optional<handlers::RoleId> role,
                                       std::optional<handlers::UserId> user) const {
        return rights().can_edit_overwrite(channel, role, user);
    }

    bool Directory::role_pending() const noexcept {
        return role_mutation_state_ != RoleMutationState::Idle || pending_overwrite_.has_value();
    }
    bool Directory::role_reordering() const noexcept { return role_mutation_state_ == RoleMutationState::Reordering; }
    std::optional<Directory::Problem> Directory::role_problem() const noexcept { return role_problem_; }
    const std::optional<handlers::ChannelOverwrites>& Directory::channel_overwrites() const noexcept {
        return channel_overwrites_;
    }
    std::optional<handlers::ChannelId> Directory::overwrite_channel() const noexcept { return overwrite_channel_; }
    const std::optional<std::vector<handlers::ServerMember>>& Directory::channel_members() const noexcept {
        return channel_members_;
    }

    void Directory::notify_roles() {
        if (listener_.roles)
            listener_.roles();
    }

    std::optional<std::uint64_t> Directory::take_pending_overwrite() {
        if (!pending_overwrite_)
            return std::nullopt;
        const auto request = pending_overwrite_->request;
        pending_overwrite_.reset();
        return request;
    }

    std::optional<std::uint64_t> Directory::reset_role_mutations() {
        role_mutation_state_ = RoleMutationState::Idle;
        role_mutation_server_.reset();
        ++role_mutation_asked_;
        return take_pending_overwrite();
    }

    void Directory::notify_overwrite_finished(std::optional<std::uint64_t> request, bool applied) const {
        if (request && listener_.channel_overwrite_finished)
            listener_.channel_overwrite_finished(*request, applied);
    }

    void Directory::reload_selected_server(handlers::ServerId server) {
        if (state_ != State::Live)
            return;

        ask(&handlers::RestApi::servers_get,
            handlers::ServersGet{.server_id = server},
            [this, server](const auto& reply) {
                if (selection_.server != server)
                    return;
                if (reply)
                    take(*reply);
                else if (reply.error().fault == api::Fault::NotFound)
                    drop(server);
                else if (reply.error().fault == api::Fault::Forbidden)
                    invalidate(server);
            });
    }

    template<class Op>
    std::uint64_t Directory::write_roles(void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                                         const Op& op,
                                         std::optional<handlers::ChannelId> overwrite_channel) {
        if (state_ != State::Live || role_pending() || !roles_supported())
            return 0;

        role_mutation_state_ = std::is_same_v<Op, handlers::ServersRolesOrder> ? RoleMutationState::Reordering
                                                                               : RoleMutationState::Editing;
        role_mutation_server_ = op.server_id;
        const auto request = ++role_mutation_asked_;
        std::uint64_t overwrite_request = 0;
        if (overwrite_channel) {
            if (++overwrite_write_asked_ == 0)
                ++overwrite_write_asked_;
            overwrite_request = overwrite_write_asked_;
            pending_overwrite_ = PendingOverwrite{
                .request = overwrite_request,
                .server = op.server_id,
                .channel = *overwrite_channel,
                .reload_serial = 0,
            };
        }
        role_problem_.reset();
        notify_roles();
        if (state_ != State::Live || role_mutation_asked_ != request || selection_.server != op.server_id)
            return 0;
        if (overwrite_request != 0 && (!pending_overwrite_ || pending_overwrite_->request != overwrite_request)) {
            role_mutation_state_ = RoleMutationState::Idle;
            role_mutation_server_.reset();
            ++role_mutation_asked_;
            notify_roles();
            return 0;
        }

        ask(method, op, [this, server = op.server_id, request, overwrite_request](const api::Answer<Op>& reply) {
            const bool current =
                request == role_mutation_asked_ && role_mutation_server_ == server && selection_.server == server;
            if (!current) {
                if (reply)
                    take(*reply);
                return;
            }
            role_mutation_state_ = RoleMutationState::Idle;
            role_mutation_server_.reset();
            if (reply) {
                take(*reply);
                if (state_ != State::Live || selection_.server != server)
                    return;
                if (overwrite_request != 0 && pending_overwrite_ && pending_overwrite_->request == overwrite_request) {
                    const auto target = pending_overwrite_->channel;
                    if (overwrite_channel_ == target && can_manage_roles() &&
                        has_permission(handlers::Permission::ManageChannels, target)) {
                        load_channel_overwrites(target, true);
                    } else {
                        const auto canceled = take_pending_overwrite();
                        notify_overwrite_finished(canceled, false);
                    }
                } else if (overwrite_channel_) {
                    load_channel_overwrites(*overwrite_channel_, false);
                }
                if (state_ != State::Live || selection_.server != server)
                    return;
            } else {
                const auto problem =
                    reply.error().fault == api::Fault::Forbidden ? Problem::RolesDenied : Problem::RoleChangeFailed;
                role_problem_ = problem;
                const auto failed_overwrite =
                    overwrite_request != 0 && pending_overwrite_ && pending_overwrite_->request == overwrite_request
                        ? take_pending_overwrite()
                        : std::nullopt;
                notify_overwrite_finished(failed_overwrite, false);
                if (state_ != State::Live || selection_.server != server)
                    return;
                notice(problem, reply.error());
                if (state_ != State::Live || selection_.server != server)
                    return;
                if (reply.error().fault == api::Fault::Forbidden || reply.error().fault == api::Fault::NotFound)
                    reload_selected_server(server);
                if (state_ != State::Live || selection_.server != server)
                    return;
            }
            notify_roles();
        });
        return overwrite_request;
    }

    void Directory::create_role(const handlers::ServerRoleCreate& body) {
        if (state_ != State::Live)
            return;

        if (!can_manage_roles() || !api::valid_name(body.name))
            return;
        write_roles(&handlers::RestApi::servers_roles_create,
                    handlers::ServersRolesCreate{.server_id = document_->id, .body = body});
    }
    void Directory::update_role(handlers::RoleId role, const handlers::ServerRoleUpdate& body) {
        if (state_ != State::Live)
            return;

        if (!can_edit_role(role))
            return;
        write_roles(&handlers::RestApi::servers_roles_patch,
                    handlers::ServersRolesPatch{.server_id = document_->id, .role_id = role, .body = body});
    }
    void Directory::delete_role(handlers::RoleId role) {
        if (state_ != State::Live)
            return;

        if (!can_edit_role(role))
            return;
        const auto found = std::ranges::find(*document_->roles, role, &handlers::ServerRole::id);
        if (found->is_everyone)
            return;
        write_roles(&handlers::RestApi::servers_roles_delete,
                    handlers::ServersRolesDelete{.server_id = document_->id, .role_id = role});
    }
    bool Directory::can_move_role(handlers::RoleId role, int direction) const {
        return rights().role_move_target(role, direction) != nullptr;
    }
    void Directory::move_role(handlers::RoleId role, int direction) {
        if (state_ != State::Live)
            return;

        if (const auto* target = rights().role_move_target(role, direction))
            move_role_to(role, target->id, direction > 0);
    }
    bool Directory::can_move_role_to(handlers::RoleId role, handlers::RoleId target, bool before) const {
        return !role_pending() && rights().moved_role_order(role, target, before).has_value();
    }
    void Directory::move_role_to(handlers::RoleId role, handlers::RoleId target, bool before) {
        if (state_ != State::Live)
            return;

        if (role_pending())
            return;
        if (auto ids = rights().moved_role_order(role, target, before))
            write_roles(&handlers::RestApi::servers_roles_order,
                        handlers::ServersRolesOrder{.server_id = document_->id, .body = {.role_ids = std::move(*ids)}});
    }
    void Directory::set_member_role(handlers::UserId user, handlers::RoleId role, bool assigned) {
        if (state_ != State::Live)
            return;

        if (!can_assign_role(user, role, assigned))
            return;
        if (assigned)
            write_roles(&handlers::RestApi::servers_members_roles_put,
                        handlers::ServersMembersRolesPut{.server_id = document_->id, .user_id = user, .role_id = role});
        else
            write_roles(
                &handlers::RestApi::servers_members_roles_delete,
                handlers::ServersMembersRolesDelete{.server_id = document_->id, .user_id = user, .role_id = role});
    }
    void Directory::load_channel_overwrites(handlers::ChannelId channel) { load_channel_overwrites(channel, false); }

    void Directory::load_channel_overwrites(handlers::ChannelId channel, bool keep_pending_overwrite) {
        if (state_ != State::Live || !roles_supported() || !has_permission(handlers::Permission::ManageRoles) ||
            !has_permission(handlers::Permission::ManageChannels, channel))
            return;
        const auto server = document_->id;
        const auto canceled_overwrite = keep_pending_overwrite ? std::nullopt : take_pending_overwrite();
        const auto serial = ++overwrites_asked_;
        overwrite_channel_ = channel;
        channel_overwrites_.reset();
        role_problem_.reset();
        if (keep_pending_overwrite && pending_overwrite_ && pending_overwrite_->server == server &&
            pending_overwrite_->channel == channel)
            pending_overwrite_->reload_serial = serial;
        notify_overwrite_finished(canceled_overwrite, false);
        if (state_ != State::Live || serial != overwrites_asked_ || selection_.server != server ||
            overwrite_channel_ != channel || !document_ || document_->id != server ||
            !has_permission(handlers::Permission::ManageRoles) ||
            !has_permission(handlers::Permission::ManageChannels, channel))
            return;
        notify_roles();
        if (state_ != State::Live || serial != overwrites_asked_ || selection_.server != server ||
            overwrite_channel_ != channel || !document_ || document_->id != server)
            return;
        ask(&handlers::RestApi::servers_channels_overwrites_list,
            handlers::ServersChannelsOverwritesList{.server_id = server, .channel_id = channel},
            [this, server, channel, serial](const auto& reply) {
                if (serial != overwrites_asked_ || selection_.server != server || overwrite_channel_ != channel)
                    return;
                std::optional<std::uint64_t> finished_overwrite;
                bool applied = false;
                if (pending_overwrite_ && pending_overwrite_->server == server &&
                    pending_overwrite_->channel == channel && pending_overwrite_->reload_serial == serial) {
                    finished_overwrite = take_pending_overwrite();
                    applied = reply.has_value() && can_manage_roles() &&
                              has_permission(handlers::Permission::ManageChannels, channel);
                }
                const auto fault = reply ? std::optional<api::Fault>{} : std::optional{reply.error().fault};
                if (reply)
                    channel_overwrites_ = *reply;
                else
                    role_problem_ = fault == api::Fault::Forbidden ? Problem::RolesDenied : Problem::OverwritesFailed;
                notify_overwrite_finished(finished_overwrite, applied);
                if (state_ != State::Live || selection_.server != server)
                    return;
                if (fault == api::Fault::Forbidden || fault == api::Fault::NotFound)
                    reload_selected_server(server);
                if (state_ != State::Live || selection_.server != server)
                    return;
                notify_roles();
            });
    }
    std::uint64_t Directory::set_channel_overwrite(handlers::ChannelId channel,
                                                   handlers::RoleId role,
                                                   const handlers::ChannelOverwriteUpdate& body) {
        if (state_ != State::Live || !can_edit_overwrite(channel, role, {}))
            return 0;
        return write_roles(&handlers::RestApi::servers_channels_role_overwrites_put,
                           handlers::ServersChannelsRoleOverwritesPut{.server_id = document_->id,
                                                                      .channel_id = channel,
                                                                      .role_id = role,
                                                                      .body = body},
                           channel);
    }
    std::uint64_t Directory::set_channel_overwrite(handlers::ChannelId channel,
                                                   handlers::UserId user,
                                                   const handlers::ChannelOverwriteUpdate& body) {
        if (state_ != State::Live || !can_edit_overwrite(channel, {}, user))
            return 0;
        return write_roles(&handlers::RestApi::servers_channels_member_overwrites_put,
                           handlers::ServersChannelsMemberOverwritesPut{.server_id = document_->id,
                                                                        .channel_id = channel,
                                                                        .user_id = user,
                                                                        .body = body},
                           channel);
    }
    std::uint64_t Directory::delete_channel_overwrite(handlers::ChannelId channel, handlers::RoleId role) {
        if (state_ != State::Live || !can_edit_overwrite(channel, role, {}))
            return 0;
        return write_roles(&handlers::RestApi::servers_channels_role_overwrites_delete,
                           handlers::ServersChannelsRoleOverwritesDelete{.server_id = document_->id,
                                                                         .channel_id = channel,
                                                                         .role_id = role},
                           channel);
    }
    std::uint64_t Directory::delete_channel_overwrite(handlers::ChannelId channel, handlers::UserId user) {
        if (state_ != State::Live || !can_edit_overwrite(channel, {}, user))
            return 0;
        return write_roles(&handlers::RestApi::servers_channels_member_overwrites_delete,
                           handlers::ServersChannelsMemberOverwritesDelete{.server_id = document_->id,
                                                                           .channel_id = channel,
                                                                           .user_id = user},
                           channel);
    }
    void Directory::activate_roles() {
        if (state_ != State::Live)
            return;

        if (is_owner() && !roles_enabled())
            write_roles(&handlers::RestApi::servers_permissions_activate,
                        handlers::ServersPermissionsActivate{.server_id = document_->id});
    }
    void Directory::transfer_ownership(handlers::UserId user) {
        if (state_ != State::Live)
            return;

        if (is_owner() && user != user_id_ &&
            std::ranges::any_of(document_->members, [user](const auto& m) { return m.user.id == user; }))
            write_roles(&handlers::RestApi::servers_owner_put,
                        handlers::ServersOwnerPut{.server_id = document_->id, .body = {.user_id = user}});
    }
    void Directory::load_channel_members() {
        if (state_ != State::Live)
            return;

        if (!roles_supported() || !selection_.channel)
            return;
        const auto server = document_->id;
        const auto channel = *selection_.channel;
        const auto version = document_->version;
        const auto cached = channel_cache_.find(server);
        if (cached != channel_cache_.end() && cached->second.version == version) {
            const auto members = cached->second.members.find(channel);
            if (members != cached->second.members.end()) {
                channel_members_ = members->second;
                if (listener_.channel_members) {
                    listener_.channel_members();
                } else {
                    listener_.channels();
                    notify_roles();
                }
                return;
            }
            if (cached->second.member_requests.contains(channel))
                return;
        }
        const auto serial = ++channel_members_asked_;
        if (cached != channel_cache_.end() && cached->second.version == version)
            cached->second.member_requests.insert_or_assign(channel, serial);
        ask(&handlers::RestApi::servers_channels_members_list,
            handlers::ServersChannelsMembersList{.server_id = server, .channel_id = channel},
            [this, server, channel, version, serial](const auto& reply) {
                const auto cached = channel_cache_.find(server);
                if (cached == channel_cache_.end() || cached->second.version != version)
                    return;
                const auto pending = cached->second.member_requests.find(channel);
                if (pending == cached->second.member_requests.end() || pending->second != serial)
                    return;
                cached->second.member_requests.erase(pending);
                if (reply) {
                    cached->second.members.insert_or_assign(channel, *reply);
                    for (const auto& member : *reply) users_.offer(member.user);
                }
                if (selection_.server != server || selection_.channel != channel || !document_ ||
                    document_->version != version)
                    return;
                if (reply) {
                    channel_members_ = *reply;
                } else {
                    channel_members_ = std::vector<handlers::ServerMember>{};
                    if (reply.error().fault == api::Fault::Forbidden || reply.error().fault == api::Fault::NotFound)
                        reload_selected_server(server);
                }
                if (listener_.channel_members) {
                    listener_.channel_members();
                } else {
                    listener_.channels();
                    notify_roles();
                }
            });
    }

    void Directory::show_users(bool searched) {
        std::vector<handlers::User> invitable;
        for (const auto& user : found_) {
            const bool member =
                document_ && std::ranges::any_of(document_->members, [&user](const handlers::ServerMember& m) {
                    return m.user.id == user.id;
                });
            if (user.id != user_id_ && !member) {
                invitable.push_back(user);
            }
        }
        if (invitable == invitable_ && !searched) {
            return;
        }
        invitable_ = std::move(invitable);
        listener_.users();
    }

    bool Directory::ended() const noexcept { return state_ == State::Ended; }

    const std::vector<handlers::ServerSummary>& Directory::servers() const noexcept { return servers_; }

    const handlers::Server* Directory::document() const noexcept { return document_ ? &*document_ : nullptr; }

    const handlers::Server* Directory::document(handlers::ServerId server) const noexcept {
        const auto found = channel_cache_.find(server);
        return found != channel_cache_.end() && found->second.document ? &*found->second.document : nullptr;
    }

    std::optional<handlers::ServerId> Directory::preview_server() const noexcept { return preview_server_; }

    bool Directory::preview_loading() const noexcept {
        return preview_server_ && preview_requests_.contains(*preview_server_);
    }

    const std::vector<handlers::Channel>& Directory::preview_channels() const noexcept {
        const auto found = preview_server_ ? channel_cache_.find(*preview_server_) : channel_cache_.end();
        return found != channel_cache_.end() ? found->second.channels : kNoChannels;
    }

    const Directory::Selection& Directory::selection() const noexcept { return selection_; }

    const std::vector<handlers::User>& Directory::invitable() const noexcept { return invitable_; }

    bool Directory::searched() const noexcept { return !query_.empty(); }

} // namespace driscord::directory
