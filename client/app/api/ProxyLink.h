#pragma once

#include <QByteArray>
#include <QString>

namespace proxy_link {
    bool valid(const QString& uri);

    // Contains credentials. Pass only via stdin, never through argv, files or logs.
    QByteArray config(const QString& uri, quint16 port, const QString& username, const QString& password);
} // namespace proxy_link
