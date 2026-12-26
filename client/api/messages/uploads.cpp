#include "api/messages/messages.hpp"

#include "api/messages/text.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace driscord::messages {
    namespace {
        char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

        Messages::Problem upload_problem(const api::Failure& failure) {
            if (failure.status != 413)
                return Messages::Problem::UploadFailed;
            return failure.code == "upload_quota_exceeded" ? Messages::Problem::UploadQuota
                                                           : Messages::Problem::UploadTooLarge;
        }
    } // namespace

    const std::vector<Messages::Upload>& Messages::Uploads::items(const Timeline& place) const noexcept {
        static const std::vector<Upload> kEmpty;
        const auto at = by_place_.find(place);
        return at == by_place_.end() ? kEmpty : at->second;
    }

    bool Messages::Uploads::contains(std::uint64_t id) const { return place_of_.contains(id); }

    bool Messages::Uploads::empty(const Timeline& place) const noexcept { return items(place).empty(); }
    std::size_t Messages::Uploads::size(const Timeline& place) const noexcept { return items(place).size(); }
    std::uint64_t Messages::Uploads::last_id() const noexcept { return last_id_; }

    bool Messages::Uploads::any_uploading(const Timeline& place) const {
        const auto& list = items(place);
        return std::ranges::find(list, UploadState::Uploading, &Upload::state) != list.end();
    }

    std::size_t Messages::Uploads::ready_count(const Timeline& place) const {
        const auto& list = items(place);
        return static_cast<std::size_t>(std::ranges::count(list, UploadState::Ready, &Upload::state));
    }

    std::optional<std::vector<handlers::AttachmentId>>
    Messages::Uploads::ready_attachment_ids(const Timeline& place) const {
        std::optional<std::vector<handlers::AttachmentId>> ids;
        for (const auto& upload : items(place)) {
            if (upload.state != UploadState::Ready || !upload.attachment)
                continue;
            if (!ids)
                ids.emplace();
            ids->push_back(upload.attachment->id);
        }
        return ids;
    }

    void Messages::Uploads::collect_attachments(const Timeline& place,
                                                const std::vector<handlers::AttachmentId>& ids,
                                                std::vector<handlers::Attachment>& out) const {
        for (const auto& upload : items(place)) {
            if (upload.attachment && std::ranges::find(ids, upload.attachment->id) != ids.end())
                out.push_back(*upload.attachment);
        }
    }

    Messages::Uploads::Started
    Messages::Uploads::begin(const Timeline& place, const std::string& name, std::int64_t size, bool fits) {
        const auto id = ++last_id_;
        by_place_[place].push_back({
            .id = id,
            .name = name,
            .size = size,
            .sent = 0,
            .state = fits ? UploadState::Uploading : UploadState::Failed,
            .attachment = std::nullopt,
        });
        place_of_.emplace(id, place);
        std::shared_ptr<api::Transfer> transfer;
        if (fits) {
            transfer = std::make_shared<api::Transfer>();
            transfers_.emplace(id, transfer);
        }
        return Started{
            .id = id,
            .transfer = std::move(transfer),
        };
    }

    std::optional<Messages::Timeline> Messages::Uploads::progress(std::uint64_t id, std::int64_t sent) {
        const auto place_it = place_of_.find(id);
        if (place_it == place_of_.end())
            return std::nullopt;
        const auto list_it = by_place_.find(place_it->second);
        if (list_it == by_place_.end())
            return std::nullopt;
        const auto held = std::ranges::find(list_it->second, id, &Upload::id);
        if (held == list_it->second.end() || held->state != UploadState::Uploading)
            return std::nullopt;
        sent = std::clamp<std::int64_t>(sent, 0, held->size);
        if (std::exchange(held->sent, sent) == sent)
            return std::nullopt;
        return place_it->second;
    }

    Messages::Uploads::Finished Messages::Uploads::finish(std::uint64_t id,
                                                          const api::Answer<handlers::AttachmentsCreate>& reply) {
        const auto place_it = place_of_.find(id);
        if (place_it == place_of_.end())
            return {};
        const Timeline place = place_it->second;
        const auto list_it = by_place_.find(place);
        if (list_it == by_place_.end())
            return {};
        const auto held = std::ranges::find(list_it->second, id, &Upload::id);
        if (held == list_it->second.end())
            return {};
        transfers_.erase(id);
        if (reply) {
            held->state = UploadState::Ready;
            held->sent = held->size;
            held->attachment = *reply;
            return Finished{
                .status = Completed::Ready,
                .place = place,
            };
        }
        held->state = UploadState::Failed;
        return Finished{
            .status = Completed::Failed,
            .place = place,
        };
    }

    Messages::Uploads::Detached Messages::Uploads::detach(std::uint64_t id) {
        const auto place_it = place_of_.find(id);
        if (place_it == place_of_.end())
            return {};
        const Timeline place = place_it->second;
        place_of_.erase(place_it);
        auto transfer = transfers_.extract(id);
        if (const auto list_it = by_place_.find(place); list_it != by_place_.end()) {
            std::erase_if(list_it->second, [id](const Upload& upload) { return upload.id == id; });
            if (list_it->second.empty())
                by_place_.erase(list_it);
        }
        return Detached{
            .removed = true,
            .place = place,
            .transfer = transfer.empty() ? nullptr : std::move(transfer.mapped()),
        };
    }

    void Messages::Uploads::remove_through(const Timeline& place, std::uint64_t through) {
        const auto list_it = by_place_.find(place);
        if (list_it == by_place_.end())
            return;
        std::erase_if(list_it->second, [this, through](const Upload& upload) {
            if (upload.id > through)
                return false;
            place_of_.erase(upload.id);
            transfers_.erase(upload.id);
            return true;
        });
        if (list_it->second.empty())
            by_place_.erase(list_it);
    }

    Messages::Transfers Messages::Uploads::extract_and_erase_if(const std::function<bool(const Timeline&)>& pred) {
        Transfers extracted;
        for (auto it = by_place_.begin(); it != by_place_.end();) {
            if (!pred(it->first)) {
                ++it;
                continue;
            }
            for (const auto& upload : it->second) {
                place_of_.erase(upload.id);
                if (auto transfer = transfers_.extract(upload.id); !transfer.empty())
                    extracted.push_back(std::move(transfer.mapped()));
            }
            it = by_place_.erase(it);
        }
        return extracted;
    }

    Messages::Transfers Messages::Uploads::extract_and_clear() {
        Transfers extracted;
        extracted.reserve(transfers_.size());
        for (auto& [id, transfer] : transfers_) extracted.push_back(std::move(transfer));
        transfers_.clear();
        by_place_.clear();
        place_of_.clear();
        return extracted;
    }

    void Messages::attach(const std::string& path, const std::string& name, std::int64_t size) {
        if (!live() || restored())
            return;
        if (current_.kind == Place::None || uploads_.size(current_) >= kMaxUploads)
            return;
        const bool fits = size > 0 && size <= message_config::kFileBytes;
        auto started = uploads_.begin(current_, name, size, fits);
        if (!fits) {
            say(listener_.composer);
            return notice(size > 0 ? Problem::UploadTooLarge : Problem::UploadFailed);
        }
        ask(&handlers::RestApi::attachments_create,
            handlers::AttachmentsCreate{.file = {.name = name,
                                                 .bytes = {},
                                                 .mime_type = "application/octet-stream",
                                                 .field_name = "file",
                                                 .path = path}},
            [this, upload = started.id](const api::Answer<handlers::AttachmentsCreate>& reply) {
                uploaded(upload, reply);
            },
            {.bearer_token = std::nullopt,
             .progress =
                 [this, alive = std::weak_ptr(alive_), upload = started.id](std::int64_t sent, std::int64_t) {
                     if (!alive.expired())
                         uploading(upload, sent);
                 },
             .save_to = {},
             .transfer = std::move(started.transfer)});
        say(listener_.composer);
    }

    void Messages::uploading(std::uint64_t upload, std::int64_t sent) {
        if (!live())
            return;
        if (const auto place = uploads_.progress(upload, sent); place && *place == current_)
            say(listener_.composer);
    }

    void Messages::uploaded(std::uint64_t upload, const api::Answer<handlers::AttachmentsCreate>& reply) {
        const auto finished = uploads_.finish(upload, reply);
        switch (finished.status) {
            case Uploads::Completed::Missing:
                return;
            case Uploads::Completed::Ready:
                if (finished.place == current_)
                    say(listener_.composer);
                return;
            case Uploads::Completed::Failed:
                if (finished.place == current_)
                    say(listener_.composer);
                return notice(upload_problem(reply.error()), reply.error());
        }
        LOG_ERROR() << "Messages: unknown upload completion state " << static_cast<int>(finished.status);
    }

    void Messages::detach(std::uint64_t upload) {
        if (ended_)
            return;
        const auto detached = uploads_.detach(upload);
        if (!detached.removed)
            return;
        abort_transfer(detached.transfer);
        if (detached.place == current_)
            say(listener_.composer);
    }

    const std::vector<Messages::Upload>& Messages::uploads() const noexcept { return uploads_.items(current_); }
    bool Messages::has_upload(std::uint64_t id) const { return uploads_.contains(id); }

    void Messages::send_report(api::File file,
                               const std::string& description,
                               std::function<void(std::expected<void, api::Failure>)> done) {
        const auto refused = [](const char* code) {
            return std::unexpected(api::Failure{.fault = api::Fault::Refused, .code = code});
        };
        if (!live()) {
            done(std::unexpected(api::Failure{.fault = api::Fault::Unauthorized}));
            return;
        }
        if (report_transfer_) {
            done(refused("log_report_busy"));
            return;
        }
        if (!sendable(description, 1)) {
            done(refused("log_report_description_too_long"));
            return;
        }
        report_transfer_ = std::make_shared<api::Transfer>();
        done = [this, done = std::move(done)](std::expected<void, api::Failure> result) {
            report_transfer_.reset();
            done(std::move(result));
        };
        ask(&handlers::RestApi::users_list,
            handlers::UsersList{.body = {.query = "admin", .limit = 100}},
            [this, file = std::move(file), description, done = std::move(done), refused](
                const api::Answer<handlers::UsersList>& users) {
                if (!users) {
                    LOG_WARNING() << "[log_report] stage=lookup status=" << users.error().status.value_or(0)
                                  << " code=" << users.error().code;
                    done(std::unexpected(users.error()));
                    return;
                }
                const auto admin = std::ranges::find_if(*users, [](const auto& user) {
                    return std::ranges::equal(user.username.value, std::string_view("admin"), {}, lower) && user.id &&
                           user.id->value > 0;
                });
                if (admin == users->end()) {
                    done(refused("log_report_admin_missing"));
                    return;
                }
                if (blocked_.contains(*admin->id)) {
                    done(refused("log_report_admin_blocked"));
                    return;
                }
                ask(&handlers::RestApi::log_reports_create,
                    handlers::LogReportsCreate{.file = file},
                    [this, peer = *admin->id, description, done, refused](
                        const api::Answer<handlers::LogReportsCreate>& upload) {
                        if (!upload) {
                            LOG_WARNING() << "[log_report] stage=upload status=" << upload.error().status.value_or(0)
                                          << " code=" << upload.error().code;
                            done(std::unexpected(upload.error()));
                            return;
                        }
                        if (blocked_.contains(peer)) {
                            done(refused("log_report_admin_blocked"));
                            return;
                        }
                        ask(&handlers::RestApi::dm_messages_create,
                            handlers::DmMessagesCreate{
                                .user_id = peer,
                                .body = {.content = description, .attachment_ids = std::vector{upload->id}}},
                            [this, done](const api::Answer<handlers::DmMessagesCreate>& reply) {
                                if (reply) {
                                    received(*reply);
                                    done({});
                                } else {
                                    LOG_WARNING()
                                        << "[log_report] stage=send status=" << reply.error().status.value_or(0)
                                        << " code=" << reply.error().code;
                                    done(std::unexpected(reply.error()));
                                }
                            },
                            {.bearer_token = std::nullopt, .transfer = report_transfer_});
                    },
                    {.bearer_token = std::nullopt, .transfer = report_transfer_});
            },
            {.bearer_token = std::nullopt, .transfer = report_transfer_});
    }

    void Messages::upload_gif(const std::string& path, const std::string& name, std::int64_t size) {
        if (!live() || restored())
            return;
        if (gif_upload_ == GifUpload::Uploading)
            return;
        gif_upload_size_ = 0;
        gif_upload_sent_ = 0;
        std::string extension;
        const auto dot = name.find_last_of('.');
        if (dot != std::string::npos) {
            extension = name.substr(dot);
            std::ranges::transform(extension, extension.begin(), lower);
        }
        if (extension != ".gif" && extension != ".mp4") {
            gif_upload_ = GifUpload::Unsupported;
            return say(listener_.gif_upload);
        }
        if (path.empty() || size <= 0 || size > message_config::kFileBytes) {
            gif_upload_ = size > message_config::kFileBytes ? GifUpload::TooLarge : GifUpload::Failed;
            return say(listener_.gif_upload);
        }
        gif_upload_ = GifUpload::Uploading;
        gif_upload_size_ = size;
        const auto request = ++gif_upload_asked_;
        gif_upload_transfer_ = std::make_shared<api::Transfer>();
        handlers::UploadGif op;
        op.file = {.name = name,
                   .bytes = {},
                   .mime_type = extension == ".mp4" ? "video/mp4" : "image/gif",
                   .field_name = "file",
                   .path = path};
        ask(&handlers::RestApi::upload_gif,
            op,
            [this, request](const api::Answer<handlers::UploadGif>& reply) {
                if (request != gif_upload_asked_ || gif_upload_ != GifUpload::Uploading)
                    return;
                gif_upload_transfer_.reset();
                if (reply) {
                    gif_upload_ = GifUpload::Idle;
                    gif_upload_sent_ = gif_upload_size_;
                    const bool superseded = std::exchange(gifs_loading_, false);
                    ++gifs_asked_;
                    gif_saved(*reply);
                    if (superseded || !gifs_loaded_)
                        refresh_gifs();
                } else if (reply.error().status == 409) {
                    gif_upload_ = GifUpload::Full;
                } else if (reply.error().status == 413) {
                    gif_upload_ =
                        upload_problem(reply.error()) == Problem::UploadQuota ? GifUpload::Quota : GifUpload::TooLarge;
                } else if (reply.error().status == 415 || reply.error().status == 422) {
                    gif_upload_ = GifUpload::Unsupported;
                } else {
                    gif_upload_ = GifUpload::Failed;
                }
                say(listener_.gif_upload);
            },
            {.bearer_token = std::nullopt,
             .progress =
                 [this, alive = std::weak_ptr(alive_), request](std::int64_t sent, std::int64_t) {
                     if (alive.expired() || ended_ || request != gif_upload_asked_ ||
                         gif_upload_ != GifUpload::Uploading)
                         return;
                     sent = std::clamp<std::int64_t>(sent, 0, gif_upload_size_);
                     if (std::exchange(gif_upload_sent_, sent) != sent)
                         say(listener_.gif_upload);
                 },
             .save_to = {},
             .transfer = gif_upload_transfer_});
        say(listener_.gif_upload);
    }

    void Messages::cancel_gif_upload() {
        if (ended_ || gif_upload_ == GifUpload::Idle)
            return;
        ++gif_upload_asked_;
        gif_upload_ = GifUpload::Idle;
        gif_upload_size_ = 0;
        gif_upload_sent_ = 0;
        const auto transfer = std::exchange(gif_upload_transfer_, {});
        abort_transfer(transfer);
        say(listener_.gif_upload);
    }

    Messages::GifUpload Messages::gif_upload() const noexcept { return gif_upload_; }

    double Messages::gif_upload_progress() const noexcept {
        return gif_upload_size_ > 0 ? static_cast<double>(gif_upload_sent_) / static_cast<double>(gif_upload_size_) : 0;
    }
} // namespace driscord::messages
