#pragma once

#include <QHash>
#include <QPointer>
#include <QString>

#include <chrono>
#include <cstdint>
#include <optional>

namespace driscord::telemetry {
    class Uploader;
}

class Call;

class MediaDiagnostics final {
public:
    MediaDiagnostics() = default;
    void sample(Call* call,
                driscord::telemetry::Uploader& uploader,
                std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

private:
    struct StreamState {
        bool watching = false;
        bool streaming = false;
        bool self = false;
        bool paused = false;
        bool waiting = false;
        bool first_frame = false;
        std::int64_t id = 0;
        std::uint64_t seen_generation = 0;
    };

    void record(driscord::telemetry::Uploader& uploader,
                const char* event,
                const char* source,
                const char* direction,
                std::int64_t stream = 0);
    QPointer<Call> call_;
    QHash<QString, StreamState> streams_;
    std::chrono::steady_clock::time_point last_sample_{};
    std::int64_t call_id_ = 0;
    std::int64_t next_stream_id_ = 0;
    std::uint64_t scan_generation_ = 0;
    std::optional<std::int64_t> last_packets_lost_;
    bool active_ = false;
    bool reconnecting_ = false;
};
