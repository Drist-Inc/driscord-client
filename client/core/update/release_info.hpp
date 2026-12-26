#pragma once

#include "update/manifest.hpp"
#include "update/minisign.hpp"
#include "update/platform.hpp"
#include "update/releases.hpp"
#include "update/version.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace driscord::update {

    class ReleaseInfoTracker {
    public:
        ReleaseInfoTracker(std::vector<minisign::PublicKey> trusted_keys,
                           ArtifactTarget target,
                           std::string channel,
                           std::string project = "driscord");

        void add(std::uint64_t request, std::string channel, std::string manifest_url, std::optional<Version> version);

        [[nodiscard]] bool waits_for(std::uint64_t request) const;
        [[nodiscard]] bool awaits_signature(std::uint64_t request) const;
        [[nodiscard]] bool of_the_track(std::uint64_t request) const;

        [[nodiscard]] std::string
        manifest_arrived(std::uint64_t request, std::string manifest, std::uint64_t signature_request);
        void signature_arrived(std::uint64_t request, const std::string& signature);
        void failed(std::uint64_t request, const std::string& reason);

        void ask_latest(std::vector<std::string> channels);
        void cancel_latest();
        [[nodiscard]] std::optional<std::string> advance_latest();

        void forget_listed();
        void keep_listed(std::span<const Release> releases);
        void show(const Manifest& manifest);

        [[nodiscard]] const std::string& latest_notes() const noexcept;
        [[nodiscard]] const std::string& notes_version() const noexcept;
        [[nodiscard]] const std::vector<ReleaseNotes>& listed() const noexcept;

    private:
        struct Check {
            enum class Stage
            {
                Manifest,
                Signature,
            };
            Stage stage = Stage::Manifest;
            std::uint64_t request = 0;
            std::string channel;
            std::string manifest_url;
            std::optional<Version> version;
            std::string unverified_manifest;
        };

        [[nodiscard]] std::vector<Check>::iterator find(std::uint64_t request);
        [[nodiscard]] std::vector<Check>::const_iterator find(std::uint64_t request) const;
        void rejected(std::vector<Check>::iterator check, const std::string& reason);
        void list(Manifest manifest);

        const std::vector<minisign::PublicKey> trusted_keys_;
        const ArtifactTarget target_;
        const std::string channel_;
        const std::string project_;

        std::vector<Check> checks_;
        std::vector<std::string> latest_channels_;
        std::vector<Candidate> latest_candidates_;
        std::string latest_notes_;
        std::string notes_version_;
        std::vector<ReleaseNotes> listed_;
    };

} // namespace driscord::update
