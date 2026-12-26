#pragma once

#include "api/gen/operations.hpp"
#include "api/spaces/scene/catalog.hpp"
#include <functional>
#include <map>

namespace driscord::spaces {
    struct ResourceImage {
        std::string hash;
        std::size_t bytes;
        // On a cache probe, only these images need to be read from disk.
        // Optional images already in memory can still populate the palette.
        bool required = false;
    };
    struct ResourceBytes {
        ResourceImage image;
        std::string bytes;
    };
    using ResourceFiles = std::map<std::string, std::string>;
    class ResourceCache {
    public:
        virtual ~ResourceCache() = default;
        virtual void inspect(std::vector<ResourceImage>,
                             std::function<void(std::expected<ResourceFiles, std::string>)>) = 0;
        virtual void store(std::vector<ResourceBytes>,
                           std::function<void(std::expected<ResourceFiles, std::string>)>) = 0;
        virtual void pin(std::vector<std::string>) = 0;
    };
    struct ResourceSnapshot {
        std::int64_t revision;
        handlers::SpaceDocument document;
        std::shared_ptr<const Catalog> catalog;
        std::vector<handlers::SpaceNavigationFloor> navigation{};
    };
    class Resources {
    public:
        enum class Phase
        {
            Idle,
            Manifest,
            Cache,
            Downloading,
            Ready,
            Failed
        };
        Resources(handlers::RestApi rest, ResourceCache& cache, std::function<void()> changed);
        void load(handlers::ServerId,
                  handlers::ChannelId,
                  bool full,
                  std::function<void(std::expected<ResourceSnapshot, std::string>)>,
                  std::string pack = "preview-version");
        void cancel();
        void retain(const Catalog* catalog);
        [[nodiscard]] Phase phase() const;
        [[nodiscard]] std::size_t completed() const;
        [[nodiscard]] std::size_t total() const;

    private:
        void manifest(handlers::SpaceResourcePack);
        void download();
        void finish();
        void fail(std::string);
        void pin();
        handlers::RestApi rest_;
        ResourceCache& cache_;
        std::function<void()> changed_;
        std::function<void(std::expected<ResourceSnapshot, std::string>)> done_;
        std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        std::uint64_t generation_ = 0;
        Phase phase_ = Phase::Idle;
        bool full_request_ = false;
        std::string requested_pack_;
        handlers::SpaceResourcePack pack_;
        ResourceFiles files_;
        std::map<std::string, std::size_t> images_;
        std::vector<std::string> missing_;
        std::vector<std::string> retained_;
        std::vector<std::string> accepted_;
        handlers::ServerId server_{};
        handlers::ChannelId channel_{};
        std::shared_ptr<const Catalog> available_;
        ResourceFiles available_files_;
        std::size_t completed_ = 0, total_ = 0;
        std::size_t batch_limit_ = 64, request_attempts_ = 0, request_limit_ = 0;
    };
} // namespace driscord::spaces
