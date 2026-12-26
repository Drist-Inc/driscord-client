#include "account_settings.hpp"

#include "api/directory/directory.hpp"
#include "api/directory/user_cache.hpp"
#include "api/directory/users.hpp"
#include "api/messages/messages.hpp"
#include "bridge.hpp"

namespace driscord::web {
    using emscripten::val;

    AccountSettings::AccountSettings(handlers::RestApi& api,
                                     handlers::UserId self,
                                     directory::UserCache& users,
                                     directory::Directory& directory,
                                     const messages::Messages& messages)
        : api_(api)
        , self_(self)
        , users_(users)
        , directory_(directory)
        , messages_(messages) {}

    void AccountSettings::show(bool visible) {
        visible_ = visible;
        if (visible_) {
            refresh();
            if (!unlinking_)
                refresh_telegram();
        }
    }

    void AccountSettings::refresh() const {
        if (!visible_)
            return;
        auto data = val::object();
        auto options = val::array();
        unsigned index = 0;
        for (const auto& server : directory_.servers()) {
            if (!server.tag || !*server.tag || (**server.tag).text.empty())
                continue;
            auto option = val::object();
            option.set("id", std::to_string(server.id.value));
            option.set("name", server.name + " - " + (**server.tag).text);
            options.set(index++, option);
        }
        data.set("tags", options);
        data.set("saving", saving_tag_);
        if (const auto* self = users_.find(self_); self && self->server_tag && *self->server_tag) {
            const auto& tag = **self->server_tag;
            auto selected = val::object();
            selected.set("id", std::to_string(tag.server_id.value));
            selected.set("text", tag.text);
            selected.set("icon", tag.icon);
            selected.set("color", tag.color);
            selected.set("server", tag.server_name);
            data.set("selected", selected);
        }
        auto blocked = val::array();
        index = 0;
        for (const auto id : messages_.blocked_users()) {
            auto row = val::object();
            row.set("id", std::to_string(id.value));
            if (const auto* user = users_.find(id)) {
                row.set("name",
                        directory::display_label(user->display_name.as_optional().value_or(""), user->username.value));
                row.set("username", user->username.value);
                row.set("avatar", user->avatar_url.as_optional().value_or(""));
            } else {
                users_.want(id);
            }
            blocked.set(index++, row);
        }
        data.set("blocked", blocked);
        emit("accountSettings", data);
    }

    void AccountSettings::select_tag(std::optional<handlers::ServerId> id) {
        if (!visible_ || saving_tag_)
            return;
        saving_tag_ = true;
        refresh();
        api_.users_me_patch({.body = {.server_tag_server_id = id ? api::Nullable<handlers::ServerId>{*id}
                                                                 : api::Nullable<handlers::ServerId>{}}},
                            [this, alive = std::weak_ptr(alive_)](const auto& result) {
                                if (alive.expired())
                                    return;
                                saving_tag_ = false;
                                if (result)
                                    users_.offer(*result);
                                else
                                    emit("error", val(notice_text("updateServerTag", &result.error())));
                                refresh();
                            });
    }

    void AccountSettings::refresh_telegram() {
        api_.users_me_telegram_get(
            {},
            [this, alive = std::weak_ptr(alive_), request = ++telegram_request_](const auto& result) {
                if (alive.expired() || request != telegram_request_)
                    return;
                if (!result) {
                    if (result.error().status == 404)
                        emit("telegram", val::null());
                    return;
                }
                auto data = val::object();
                data.set("username", result->username.value_or(""));
                data.set("linkedAt", result->linked_at);
                emit("telegram", data);
            });
    }

    void AccountSettings::unlink_telegram() {
        if (!visible_ || unlinking_)
            return;
        unlinking_ = true;
        ++telegram_request_;
        api_.users_me_telegram_delete({}, [this, alive = std::weak_ptr(alive_)](const auto& result) {
            if (alive.expired())
                return;
            unlinking_ = false;
            if (result)
                emit("telegram", val::null());
            else
                emit("error", val(notice_text("unlinkTelegram", &result.error())));
        });
    }
} // namespace driscord::web
