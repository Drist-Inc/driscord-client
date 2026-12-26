#include "app/LocalProfile.h"
#include "driscord/client_build_config.hpp"

#include <QCoreApplication>
#include <QRegularExpression>

bool selectLocalProfile(const QString& name) {
    static const QRegularExpression validName(QStringLiteral("\\A[a-z0-9][a-z0-9_-]{0,63}\\z"));
    if (!name.isEmpty() && !validName.match(name).hasMatch())
        return false;

    const auto applicationName = QString::fromLatin1(driscord::kApplicationName);
    QCoreApplication::setApplicationName(name.isEmpty() ? applicationName
                                                        : applicationName + QStringLiteral("-profile-") + name);
    return true;
}
