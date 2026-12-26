#pragma once

#include "update/manifest.hpp"
#include "update/version.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace driscord::update {

    enum class Track
    {
        Stable,
        Beta,
    };

    [[nodiscard]] std::optional<Track> parse_track(std::string_view text);
    [[nodiscard]] std::string_view to_string(Track track);
    [[nodiscard]] Track default_track(const Version& current);

    [[nodiscard]] std::vector<std::string>
    track_channels(Track track, std::string_view channel, std::string_view beta_channel);
    [[nodiscard]] std::vector<std::string> listed_channels(std::string_view channel, std::string_view beta_channel);

    struct Candidate {
        Manifest manifest;
        std::string manifest_url;
    };

    [[nodiscard]] std::optional<Candidate> newest(std::span<const Candidate> candidates);

    inline constexpr std::size_t kMaxListedReleases = 50;

    struct ChannelIndex {
        std::string channel;
        std::vector<Version> versions;
    };

    struct Release {
        Version version;
        std::string channel;
        bool installed = false;

        bool operator==(const Release&) const = default;
    };

    struct ReleaseNotes {
        Version version;
        std::string channel;
        std::string notes;

        bool operator==(const ReleaseNotes&) const = default;
    };

    [[nodiscard]] std::vector<Version> parse_release_index(std::string_view html);
    [[nodiscard]] std::vector<Release> list_releases(std::span<const ChannelIndex> indexes,
                                                     const Version& installed,
                                                     std::size_t limit = kMaxListedReleases);

    // The builds of the selected track for the update page: one index request a
    // channel, answered in any order. A new listing replaces the one under way.
    class ReleaseListing {
    public:
        void start(Track track, std::span<const std::pair<std::uint64_t, std::string>> requests);
        [[nodiscard]] bool started() const { return !indexes_.empty(); }
        // The listed releases once the last index has answered, if any index
        // could be read; otherwise nothing, and an answer to no request of
        // this listing is ignored.
        [[nodiscard]] std::optional<std::vector<Release>>
        answered(std::uint64_t request, const std::optional<std::string>& index, const Version& installed);

    private:
        Track track_ = Track::Stable;
        std::vector<ChannelIndex> indexes_;
        std::vector<std::pair<std::uint64_t, std::size_t>> waiting_;
        std::size_t read_ = 0;
    };

} // namespace driscord::update
