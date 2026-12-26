#include "update/releases.hpp"

#include "utils/log.hpp"

#include <algorithm>
#include <numeric>

namespace driscord::update {

    std::optional<Track> parse_track(std::string_view text) {
        if (text == "stable") {
            return Track::Stable;
        }
        if (text == "beta") {
            return Track::Beta;
        }
        return std::nullopt;
    }

    std::string_view to_string(Track track) {
        switch (track) {
            case Track::Stable:
                return "stable";
            case Track::Beta:
                return "beta";
        }
        LOG_ERROR() << "update: unknown track " << static_cast<int>(track);
        return "stable";
    }

    Track default_track(const Version& current) { return current.is_prerelease() ? Track::Beta : Track::Stable; }

    std::vector<std::string> track_channels(Track track, std::string_view channel, std::string_view beta_channel) {
        switch (track) {
            case Track::Stable:
                return {std::string(channel)};
            case Track::Beta:
                return listed_channels(channel, beta_channel);
        }
        LOG_ERROR() << "update: unknown track " << static_cast<int>(track);
        return {std::string(channel)};
    }

    std::vector<std::string> listed_channels(std::string_view channel, std::string_view beta_channel) {
        if (beta_channel.empty() || beta_channel == channel) {
            return {std::string(channel)};
        }
        return {std::string(channel), std::string(beta_channel)};
    }

    std::optional<Candidate> newest(std::span<const Candidate> candidates) {
        const auto best = std::ranges::max_element(candidates, [](const Candidate& a, const Candidate& b) {
            return a.manifest.version < b.manifest.version;
        });
        if (best == candidates.end()) {
            return std::nullopt;
        }
        return *best;
    }

    std::vector<Version> parse_release_index(std::string_view html) {
        constexpr std::string_view kHref = "href=\"";
        std::vector<Version> versions;
        for (auto start = html.find(kHref); start != std::string_view::npos; start = html.find(kHref, start + 1)) {
            const auto value_start = start + kHref.size();
            const auto value_end = html.find('"', value_start);
            if (value_end == std::string_view::npos) {
                break;
            }
            const auto value = html.substr(value_start, value_end - value_start);
            if (!value.ends_with('/')) {
                continue;
            }
            if (auto version = Version::parse(value.substr(0, value.size() - 1))) {
                versions.push_back(std::move(*version));
            }
        }
        return versions;
    }

    std::vector<Release>
    list_releases(std::span<const ChannelIndex> indexes, const Version& installed, std::size_t limit) {
        std::vector<Release> found;
        for (const auto& index : indexes) {
            for (const auto& version : index.versions) {
                found.push_back({.version = version, .channel = index.channel, .installed = version == installed});
            }
        }
        std::vector<std::size_t> order(found.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::ranges::sort(order, [&](std::size_t a, std::size_t b) {
            if (const auto by_version = found[a].version <=> found[b].version; by_version != 0) {
                return by_version > 0;
            }
            return a < b;
        });
        std::vector<Release> releases;
        for (const auto i : order) {
            if (releases.size() == limit) {
                break;
            }
            if (!releases.empty() && releases.back().version == found[i].version) {
                continue;
            }
            releases.push_back(std::move(found[i]));
        }
        return releases;
    }

    void ReleaseListing::start(Track track, std::span<const std::pair<std::uint64_t, std::string>> requests) {
        track_ = track;
        indexes_.clear();
        waiting_.clear();
        read_ = 0;
        for (const auto& [request, channel] : requests) {
            waiting_.emplace_back(request, indexes_.size());
            indexes_.push_back({.channel = channel, .versions = {}});
        }
    }

    std::optional<std::vector<Release>>
    ReleaseListing::answered(std::uint64_t request, const std::optional<std::string>& index, const Version& installed) {
        const auto found = std::ranges::find(waiting_, request, &std::pair<std::uint64_t, std::size_t>::first);
        if (found == waiting_.end()) {
            return std::nullopt;
        }
        if (index) {
            auto& versions = indexes_[found->second].versions;
            versions = parse_release_index(*index);
            if (track_ == Track::Stable)
                std::erase_if(versions, [](const Version& version) { return version.is_prerelease(); });
            ++read_;
        }
        waiting_.erase(found);
        if (!waiting_.empty() || read_ == 0) {
            return std::nullopt;
        }
        return list_releases(indexes_, installed);
    }

} // namespace driscord::update
