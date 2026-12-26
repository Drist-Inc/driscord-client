#pragma once

#include "../../core/media/call_proxy.hpp"

#include <QNetworkProxy>
#include <QUrl>

namespace call_proxy {
    driscord::media::CallProxy resolve(const QUrl& origin, driscord::media::CallProxy proxy);
    QNetworkProxy tunnel(const driscord::media::CallProxy& proxy);
    bool valid(const driscord::media::CallProxy& proxy);
} // namespace call_proxy
