#include "admin.hpp"
#include "api/directory/directory.hpp"
#include "api/directory/user_cache.hpp"
#include "api/directory/users.hpp"
#include "api/validation.hpp"
#include "bridge.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <emscripten/val.h>
#include <optional>
#include <rfl/json/write.hpp>

namespace driscord::web {
    std::string MemberRoles::color() const { return colored ? *colored->color : std::string{}; }

    MemberRoles member_roles(const handlers::Server& server, const handlers::ServerMember& member) {
        MemberRoles result;
        if (!server.roles || !member.role_ids)
            return result;
        for (const auto& role : *server.roles) {
            if (role.is_everyone || std::ranges::find(*member.role_ids, role.id) == member.role_ids->end())
                continue;
            if (!result.top || role.position > result.top->position)
                result.top = &role;
            if (role.hoist && (!result.hoisted || role.position > result.hoisted->position))
                result.hoisted = &role;
            if (role.color && (!result.colored || role.position > result.colored->position))
                result.colored = &role;
        }
        return result;
    }

    void write_channel_deletion(emscripten::val& data, const directory::Directory& dir) {
        std::string error;
        if (const auto problem = dir.channel_delete_problem()) {
            if (*problem == directory::Problem::DeleteChannelFailed)
                error = "Не удалось удалить канал. Попробуйте ещё раз.";
            else if (*problem == directory::Problem::ChannelDeleteDenied)
                error = "У вас больше нет права удалять этот канал.";
            else if (*problem == directory::Problem::ChannelDeleteRefreshFailed)
                error = "Не удалось обновить список каналов. Откройте сервер снова, чтобы перезагрузить список.";
        }
        data.set("channelDeleting", dir.channel_deleting());
        data.set("channelDeleteError", error);
    }

    void write_voice_regions(emscripten::val& data, const directory::Directory& dir) {
        data.set("regions", emscripten::val::array(dir.voice_regions()));
        data.set("regionsLoading", dir.voice_regions_loading());
        data.set("regionsAvailable", dir.voice_regions_available());
    }

    namespace {
        using namespace handlers;
        using emscripten::val;

        template<class Id>
        Id identifier(const val& value) {
            auto input = value.as<std::string>();
            std::int64_t id = 0;
            auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), id);
            return {error == std::errc{} && end == input.data() + input.size() && id > 0 ? id : 0};
        }

        template<class T>
        val object(const T& value) {
            return val::global("JSON").call<val>("parse", rfl::json::write(value));
        }

        template<class T>
        auto read(const val& arg) {
            return api::parse<T>(val::global("JSON").call<std::string>("stringify", arg));
        }

        void describe(directory::Directory& dir, const directory::UserCache& users, const Server& server) {
            auto data = val::object();
            data.set("server", std::to_string(server.id.value));
            data.set("edit", dir.can_manage_selected_server());
            data.set("rolesEnabled", dir.roles_enabled());
            data.set("version", std::to_string(server.version));
            data.set("nameMaxLength", static_cast<int>(api::kNameMaxLength));
            data.set("tagLimit", static_cast<int>(handlers::limits::kServerTagText.max_length));
            data.set("description", server.description.as_optional().value_or(""));
            data.set("avatar", server.avatar_url.as_optional().value_or(""));
            data.set("username", server.username ? server.username->as_optional().value_or("") : std::string{});
            data.set("accent",
                     server.appearance_accent ? server.appearance_accent->as_optional().value_or("") : std::string{});
            const auto system = server.system_channel_id.value_or(api::Nullable<ChannelId>{}).as_optional();
            data.set("system", system ? std::to_string(system->value) : std::string{});
            data.set("afkTimeoutMinutes", static_cast<int>(server.afk_timeout_minutes.value_or(4320)));
            data.set("manageRoles", dir.can_manage_roles());
            data.set("rolePending", dir.role_pending());
            data.set("roleReordering", dir.role_reordering());
            std::string role_error;
            if (const auto problem = dir.role_problem()) {
                switch (*problem) {
                    case directory::Problem::RolesDenied:
                        role_error =
                            "Ваши права или положение в иерархии ролей больше не позволяют внести это изменение.";
                        break;
                    case directory::Problem::OverwritesFailed:
                        role_error = "Не удалось загрузить права канала.";
                        break;
                    case directory::Problem::RoleChangeFailed:
                        role_error = "Не удалось изменить роли сервера.";
                        break;
                    default:
                        break;
                }
            }
            data.set("roleError", role_error);
            data.set("canApply", dir.can_apply_server_media_template());
            data.set("canEdit", dir.can_edit_server_media_template());
            write_voice_regions(data, dir);
            write_channel_deletion(data, dir);
            if (server.tag && *server.tag)
                data.set("tag", object(**server.tag));
            if (server.channel_media_template)
                data.set("template", object(*server.channel_media_template));
            auto roles = val::array();
            unsigned n = 0;
            if (server.roles) {
                for (const auto& role : *server.roles) {
                    auto item = object(role);
                    item.set("id", std::to_string(role.id.value));
                    const bool editable = dir.can_manage_roles() && dir.can_edit_role(role.id);
                    item.set("edit", editable);
                    item.set("canDelete", editable && !role.is_everyone);
                    item.set("canMoveUp", editable && dir.can_move_role(role.id, 1));
                    item.set("canMoveDown", editable && dir.can_move_role(role.id, -1));
                    roles.set(n++, item);
                }
            }
            data.set("roles", roles);
            struct PermissionOption {
                Permission id;
                const char* label;
                const char* description;
                bool channel = false;
            };
            static constexpr std::array permission_options{
                PermissionOption{Permission::ViewChannel,
                                 "Просмотр каналов",
                                 "Просмотр каналов и их участников.",
                                 true},
                PermissionOption{Permission::Connect, "Подключение", "Вход в голосовые каналы и прослушивание.", true},
                PermissionOption{Permission::Speak,
                                 "Говорить",
                                 "Передача звука с микрофона в голосовых каналах.",
                                 true},
                PermissionOption{Permission::Video,
                                 "Видео",
                                 "Передача изображения с камеры в голосовых каналах.",
                                 true},
                PermissionOption{Permission::Stream, "Трансляция", "Демонстрация экрана и системного звука.", true},
                PermissionOption{Permission::ManageSpaceRooms,
                                 "Управление комнатами Пространства",
                                 "Создание, настройка и удаление комнат и голосовых разговоров."},
                PermissionOption{Permission::EditSpaces,
                                 "Изменение Пространств",
                                 "Изменение ландшафта, мебели и планировки."},
                PermissionOption{Permission::SendMessages,
                                 "Отправка сообщений",
                                 "Отправка сообщений в текстовые каналы.",
                                 true},
                PermissionOption{Permission::AttachFiles,
                                 "Прикрепление файлов",
                                 "Прикрепление файлов к сообщениям. Требуется отправка сообщений.",
                                 true},
                PermissionOption{Permission::ManageMessages,
                                 "Управление сообщениями",
                                 "Удаление чужих сообщений в текстовых каналах.",
                                 true},
                PermissionOption{Permission::CreateInvite, "Создание приглашений", "Создание приглашений на сервер."},
                PermissionOption{Permission::ManageInvites,
                                 "Управление приглашениями",
                                 "Просмотр и отзыв приглашений на сервер."},
                PermissionOption{Permission::ManageChannels,
                                 "Управление каналами",
                                 "Создание, изменение, сортировка и удаление каналов.",
                                 true},
                PermissionOption{Permission::ManageServer,
                                 "Управление сервером",
                                 "Изменение названия, описания и аватара сервера."},
                PermissionOption{Permission::ManageRoles,
                                 "Управление ролями",
                                 "Изменение и назначение ролей ниже вашей высшей роли."},
                PermissionOption{Permission::AddMembers,
                                 "Добавление участников",
                                 "Добавление зарегистрированных пользователей на сервер."},
                PermissionOption{Permission::KickMembers,
                                 "Исключение участников",
                                 "Удаление участников ниже вашей высшей роли с сервера."},
                PermissionOption{Permission::Administrator,
                                 "Администратор",
                                 "Обход переопределений прав каналов. Иерархия ролей сохраняется."},
            };
            auto options = val::array();
            n = 0;
            for (const auto& option : permission_options) {
                auto item = val::object();
                item.set("id", std::string(handlers::to_string(option.id)));
                item.set("label", std::string(option.label));
                item.set("description", std::string(option.description));
                item.set("grantable", dir.has_permission(option.id));
                item.set("channel", option.channel);
                options.set(n++, item);
            }
            data.set("permissionOptions", options);
            auto people = val::array();
            n = 0;
            if (dir.can_manage_roles())
                for (const auto& member : server.members) {
                    if (!member.user.id)
                        continue;
                    auto item = val::object();
                    const auto& profile = directory::newest_profile(member.user, users.find(*member.user.id));
                    item.set("id", std::to_string(member.user.id->value));
                    item.set("name",
                             directory::display_label(profile.display_name.as_optional().value_or(""),
                                                      profile.username.value));
                    item.set("username", profile.username.value);
                    item.set("avatar", profile.avatar_url.as_optional().value_or(""));
                    item.set("owner", server.owner_id == member.user.id);
                    item.set("roleColor", member_roles(server, member).color());
                    auto assigned = val::array();
                    auto editable = val::array();
                    int a = 0, b = 0;
                    if (server.roles)
                        for (const auto& role : *server.roles) {
                            bool has = member.role_ids &&
                                       std::ranges::find(*member.role_ids, role.id) != member.role_ids->end();
                            if (has)
                                assigned.set(a++, std::to_string(role.id.value));
                            if (dir.can_assign_role(*member.user.id, role.id, !has))
                                editable.set(b++, std::to_string(role.id.value));
                        }
                    item.set("assigned", assigned);
                    item.set("editable", editable);
                    people.set(n++, item);
                }
            data.set("people", people);
            auto channels = val::array();
            n = 0;
            for (const auto& channel : dir.channels()) {
                auto item = val::object();
                item.set("id", std::to_string(channel.id.value));
                item.set("name", channel.name);
                item.set("manage", dir.has_permission(Permission::ManageChannels, channel.id));
                item.set("connect", dir.has_permission(Permission::Connect, channel.id));
                item.set("voice", channel.kind == ChannelKind::Voice);
                item.set("text", channel.kind == ChannelKind::Text);
                item.set("accent",
                         channel.appearance_accent ? channel.appearance_accent->as_optional().value_or("")
                                                   : std::string{});
                if (channel.media)
                    item.set("media", object(*channel.media));
                item.set("region", channel.voice_region.value_or(""));
                channels.set(n++, item);
            }
            data.set("channels", channels);
            emit("admin", data);
        }
    } // namespace

    void show_overwrites(directory::Directory& dir) {
        if (!dir.overwrite_channel())
            return;
        auto channel = *dir.overwrite_channel();
        auto data = val::object();
        data.set("channel", std::to_string(channel.value));
        data.set("pending", dir.role_pending());
        data.set("failed", dir.role_problem().has_value());
        if (!dir.channel_overwrites()) {
            emit("overwrites", data);
            return;
        }
        auto rows = val::array();
        int n = 0;
        auto add =
            [&](auto id, const auto& values, auto key, const char* kind, const std::string& label, bool can_edit) {
                auto row = val::object();
                auto at = std::ranges::find(values, id, key);
                row.set("id", std::to_string(id.value));
                row.set("kind", std::string(kind));
                row.set("name", label);
                row.set("canEdit", can_edit);
                row.set("allow", at != values.end() ? object(at->allow) : val::array());
                row.set("deny", at != values.end() ? object(at->deny) : val::array());
                rows.set(n++, row);
            };
        if (const auto* server = dir.document();
            server && dir.can_manage_roles() && dir.has_permission(Permission::ManageChannels, channel)) {
            if (server->roles)
                for (const auto& role : *server->roles)
                    add(role.id,
                        dir.channel_overwrites()->roles,
                        &ChannelRoleOverwrite::role_id,
                        "role",
                        role.name,
                        dir.can_edit_overwrite(channel, role.id, {}));
            for (const auto& member : server->members)
                if (member.user.id)
                    add(*member.user.id,
                        dir.channel_overwrites()->members,
                        &ChannelMemberOverwrite::user_id,
                        "user",
                        directory::display_label(member.user.display_name.as_optional().value_or(""),
                                                 member.user.username.value),
                        dir.can_edit_overwrite(channel, {}, member.user.id));
        }
        data.set("targets", rows);
        emit("overwrites", data);
    }

    void server_action(directory::Directory& dir,
                       const directory::UserCache& users,
                       const std::string& name,
                       const std::string& payload) {
        const auto* server = dir.document();
        if (!server)
            return;
        const auto args = val::global("JSON").call<val>("parse", payload);
        if (args["server"].as<std::string>() != std::to_string(server->id.value))
            return;
        const auto id = identifier<ChannelId>(args["channel"]);
        const auto role = identifier<RoleId>(args["role"]);
        const auto user = identifier<UserId>(args["user"]);
        auto value = args["value"];
        if (name == "describe" || name == "refreshRoles") {
            describe(dir, users, *server);
            if (name == "describe")
                dir.load_voice_regions();
        } else if (name == "deleteServer") {
            if (dir.is_owner() && value.as<std::string>() == server->name)
                dir.delete_server(server->id);
        } else if (name == "activateRoles") {
            if (dir.is_owner() && !dir.roles_enabled() && !dir.role_pending() &&
                value.typeOf().as<std::string>() == "string" &&
                value.as<std::string>() == std::to_string(server->version))
                dir.activate_roles();
            else
                describe(dir, users, *server);
        } else if (name == "tag") {
            if (auto tag = read<ServerTag>(value); tag && dir.can_set_server_tag(tag->text, tag->icon, tag->color))
                dir.set_server_tag(tag->text, tag->icon, tag->color);
            else
                emit("error", val("Проверьте тег сервера."));
        } else if (name == "clearTag")
            dir.clear_server_tag();
        else if (name == "accent" || name == "channelAccent") {
            const auto color = value.as<std::string>();
            const auto accent = color.empty() ? std::nullopt : std::optional(color);
            if (name == "accent")
                dir.set_server_appearance_accent(accent);
            else
                dir.set_channel_appearance_accent(id, accent);
        } else if (name == "username")
            dir.set_server_username(value.as<std::string>());
        else if (name == "system")
            dir.set_system_channel(id.value ? std::optional(id) : std::nullopt);
        else if (name == "afkTimeoutMinutes")
            dir.set_afk_timeout_minutes(value.as<int>());
        else if (name == "avatar") {
            auto bytes = val::global("Uint8Array").new_(value["length"]);
            bytes.call<void>("set", value);
            std::string png(bytes["length"].as<unsigned>(), '\0');
            val(emscripten::typed_memory_view(png.size(), reinterpret_cast<unsigned char*>(png.data())))
                .call<void>("set", bytes);
            dir.set_server_avatar(std::move(png));
        } else if (name == "media") {
            std::optional<ChannelMedia> media;
            if (!value.isNull()) {
                auto parsed = read<ChannelMedia>(value);
                if (!parsed)
                    return;
                media = std::move(*parsed);
            }

            if (!id.value) {
                if (media)
                    dir.set_server_media_template(*media, args["apply"].as<bool>());
            } else if (args["region"].isString() && dir.voice_regions_available()) {
                dir.set_channel_media_and_voice_region(id, media, args["region"].as<std::string>());
            } else if (media) {
                dir.set_channel_media(id, *media);
            }
        } else if (name == "invite") {
            if (auto options = read<InviteCreateOptions>(value)) {
                if (id.value)
                    options->target_channel_id = api::Nullable<ChannelId>{id};
                dir.server_invites().create(*options);
            }
        } else if (name == "loadInvites") {
            dir.server_invites().load();
            dir.server_invites().load_own();
        } else if (name == "loadInviteTemplate")
            dir.server_invites().load_template();
        else if (name == "inviteTemplate" || name == "inviteEdit") {
            const auto greeting = value["greeting"].as<std::string>();
            const auto accent = value["appearance_accent"].as<std::string>();
            auto decorations = read<InviteAppearanceUpdate>(value["decorations"]);
            if (name == "inviteTemplate")
                dir.server_invites().update_template(greeting, accent, decorations.value_or(InviteAppearanceUpdate{}));
            else
                dir.server_invites().update_appearance(args["code"].as<std::string>(),
                                                       greeting,
                                                       accent,
                                                       decorations.value_or(InviteAppearanceUpdate{}));
        } else if (name == "removeInviteCover") {
            if (args["template"].as<bool>())
                dir.server_invites().remove_template_cover();
            else
                dir.server_invites().remove_cover(args["code"].as<std::string>());
        } else if (name == "uploadInviteCover" || name == "uploadInviteTemplateCover") {
            const auto source = value["bytes"];
            auto bytes = val::global("Uint8Array").new_(source["length"]);
            bytes.call<void>("set", source);
            std::string content(bytes["length"].as<unsigned>(), '\0');
            val(emscripten::typed_memory_view(content.size(), reinterpret_cast<unsigned char*>(content.data())))
                .call<void>("set", bytes);
            const auto content_type = value["contentType"].as<std::string>();
            if (name == "uploadInviteTemplateCover")
                dir.server_invites().upload_template_cover(std::move(content), content_type);
            else
                dir.server_invites().upload_cover(args["code"].as<std::string>(), std::move(content), content_type);
        } else if (name == "createRole") {
            if (auto body = read<ServerRoleCreate>(value))
                dir.create_role(*body);
        } else if (name == "editRole") {
            if (auto body = read<ServerRoleUpdate>(value))
                dir.update_role(role, *body);
        } else if (name == "deleteRole")
            dir.delete_role(role);
        else if (name == "moveRole")
            dir.move_role(role, value.as<int>());
        else if (name == "moveRoleTo") {
            const auto target = identifier<RoleId>(value["target"]);
            const auto before = value["before"].as<bool>();
            if (dir.can_move_role_to(role, target, before))
                dir.move_role_to(role, target, before);
        } else if (name == "assign")
            dir.set_member_role(user, role, value.as<bool>());
        else if (name == "access")
            dir.load_channel_overwrites(id);
        else if (name == "overwrite") {
            if (auto body = read<ChannelOverwriteUpdate>(value)) {
                const bool clear = body->allow.empty() && body->deny.empty();
                if (role.value) {
                    if (clear)
                        dir.delete_channel_overwrite(id, role);
                    else
                        dir.set_channel_overwrite(id, role, *body);
                } else if (user.value) {
                    if (clear)
                        dir.delete_channel_overwrite(id, user);
                    else
                        dir.set_channel_overwrite(id, user, *body);
                }
            }
        }
    }
} // namespace driscord::web
