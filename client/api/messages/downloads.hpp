#pragma once

#include "api/client.hpp"
#include "api/gen/operations.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace driscord::messages {

    using FileKey = std::pair<handlers::AttachmentId, bool>;
    using GifKey = std::pair<handlers::GifId, bool>;
    using DownloadKey = std::variant<FileKey, GifKey>;

    class Downloads {
    public:
        using Transfers = std::vector<std::shared_ptr<api::Transfer>>;
        using Start = std::function<void(const DownloadKey& file,
                                         api::SendOptions options,
                                         std::function<void(std::expected<void, api::Failure>)> done)>;

        Downloads(std::function<std::string(const DownloadKey&)> path,
                  std::function<bool(const std::string&)> cached,
                  Start start,
                  std::function<void(const DownloadKey&)> filed,
                  std::function<void(const api::Failure&)> failed);

        void fetch(const DownloadKey& file, bool reportFailure = true);
        void save(const DownloadKey& file, std::string path);
        void cancel(const DownloadKey& file);
        [[nodiscard]] Transfers forget_attachments();
        [[nodiscard]] Transfers clear();

        [[nodiscard]] bool downloading(const DownloadKey& file) const;
        [[nodiscard]] std::optional<double> progress(const DownloadKey& file) const;
        [[nodiscard]] std::string file(const DownloadKey& file) const;

    private:
        struct Download {
            std::uint64_t request = 0;
            std::int64_t done = 0;
            std::int64_t total = 0;
            std::string path;
            bool reportFailure = true;
            std::shared_ptr<api::Transfer> transfer;
        };

        void download(const DownloadKey& file, std::string path, bool reportFailure);
        void moved(const DownloadKey& file, std::uint64_t request, std::int64_t done, std::int64_t total);
        void finished(const DownloadKey& file, std::uint64_t request, const std::expected<void, api::Failure>& result);

        const std::function<std::string(const DownloadKey&)> path_;
        const std::function<bool(const std::string&)> cached_;
        const Start start_;
        const std::function<void(const DownloadKey&)> filed_;
        const std::function<void(const api::Failure&)> failed_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);

        std::map<DownloadKey, Download> downloads_;
        std::uint64_t asked_ = 0;
        std::map<DownloadKey, std::string> files_;
    };

} // namespace driscord::messages
