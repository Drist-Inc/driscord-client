#include "api/messages/downloads.hpp"

#include <algorithm>
#include <utility>

namespace driscord::messages {

    Downloads::Downloads(std::function<std::string(const DownloadKey&)> path,
                         std::function<bool(const std::string&)> cached,
                         Start start,
                         std::function<void(const DownloadKey&)> filed,
                         std::function<void(const api::Failure&)> failed)
        : path_(std::move(path))
        , cached_(std::move(cached))
        , start_(std::move(start))
        , filed_(std::move(filed))
        , failed_(std::move(failed)) {}

    void Downloads::fetch(const DownloadKey& file, bool reportFailure) {
        if (downloads_.contains(file))
            return;
        auto path = path_(file);
        if (!cached_(path)) {
            files_.erase(file);
            download(file, std::move(path), reportFailure);
            return filed_(file);
        }
        const auto [held, added] = files_.try_emplace(file, path);
        if (!added && held->second == path)
            return;
        held->second = std::move(path);
        filed_(file);
    }

    void Downloads::save(const DownloadKey& file, std::string path) {
        if (path.empty() || downloads_.contains(file))
            return;
        download(file, std::move(path), true);
        filed_(file);
    }

    void Downloads::download(const DownloadKey& file, std::string path, bool reportFailure) {
        const auto request = ++asked_;
        auto transfer = std::make_shared<api::Transfer>();
        downloads_.insert_or_assign(file,
                                    Download{.request = request,
                                             .done = 0,
                                             .total = 0,
                                             .path = path,
                                             .reportFailure = reportFailure,
                                             .transfer = transfer});
        api::SendOptions options{
            .bearer_token = std::nullopt,
            .progress =
                [this, alive = std::weak_ptr(alive_), file, request](std::int64_t done, std::int64_t total) {
                    if (!alive.expired())
                        moved(file, request, done, total);
                },
            .save_to = std::move(path),
            .transfer = std::move(transfer)};
        start_(file,
               std::move(options),
               [this, alive = std::weak_ptr(alive_), file, request](std::expected<void, api::Failure> result) {
                   if (!alive.expired())
                       finished(file, request, result);
               });
    }

    void Downloads::moved(const DownloadKey& file, std::uint64_t request, std::int64_t done, std::int64_t total) {
        const auto held = downloads_.find(file);
        if (held == downloads_.end() || held->second.request != request ||
            (held->second.done == done && held->second.total == total))
            return;
        held->second.done = done;
        held->second.total = total;
        filed_(file);
    }

    void Downloads::finished(const DownloadKey& file,
                             std::uint64_t request,
                             const std::expected<void, api::Failure>& result) {
        const auto held = downloads_.find(file);
        if (held == downloads_.end() || held->second.request != request)
            return;
        if (result && held->second.path == path_(file))
            files_.insert_or_assign(file, std::move(held->second.path));
        const bool reportFailure = held->second.reportFailure;
        downloads_.erase(held);
        filed_(file);
        if (!result && reportFailure)
            failed_(result.error());
    }

    void Downloads::cancel(const DownloadKey& file) {
        const auto held = downloads_.extract(file);
        if (held.empty())
            return;
        if (const auto& transfer = held.mapped().transfer; transfer && transfer->abort)
            transfer->abort();
        filed_(file);
    }

    Downloads::Transfers Downloads::forget_attachments() {
        Transfers transfers;
        for (auto it = downloads_.begin(); it != downloads_.end();) {
            if (std::holds_alternative<FileKey>(it->first)) {
                transfers.push_back(std::move(it->second.transfer));
                it = downloads_.erase(it);
            } else {
                ++it;
            }
        }
        std::erase_if(files_, [](const auto& entry) { return std::holds_alternative<FileKey>(entry.first); });
        return transfers;
    }

    Downloads::Transfers Downloads::clear() {
        Transfers transfers;
        for (auto& [file, download] : downloads_) transfers.push_back(std::move(download.transfer));
        downloads_.clear();
        files_.clear();
        return transfers;
    }

    bool Downloads::downloading(const DownloadKey& file) const { return downloads_.contains(file); }

    std::optional<double> Downloads::progress(const DownloadKey& file) const {
        const auto held = downloads_.find(file);
        if (held == downloads_.end())
            return std::nullopt;
        const auto& download = held->second;
        if (download.total <= 0)
            return 0.0;
        return std::clamp(static_cast<double>(download.done) / static_cast<double>(download.total), 0.0, 1.0);
    }

    std::string Downloads::file(const DownloadKey& file) const {
        const auto held = files_.find(file);
        return held == files_.end() ? std::string() : held->second;
    }

} // namespace driscord::messages
