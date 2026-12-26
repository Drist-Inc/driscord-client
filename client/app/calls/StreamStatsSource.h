#pragma once
#include "media/stats.hpp"
#include <QObject>
#include <QString>

class StreamStatsSource {
public:
    virtual ~StreamStatsSource() = default;

    [[nodiscard]] virtual driscord::media::ScreenStreamStats screenStats(const QString& key) const = 0;
};

Q_DECLARE_INTERFACE(StreamStatsSource, "driscord.StreamStatsSource")
