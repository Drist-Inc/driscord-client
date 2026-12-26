#include "app/InviteUrlEvents.h"
#include "driscord/client_build_config.hpp"

#include <QCoreApplication>
#include <QFileOpenEvent>
#include <QTimer>
#include <QUrl>

InviteUrlEvents::InviteUrlEvents(QCoreApplication& application)
    : QObject(&application) {
    application.installEventFilter(this);
}

bool InviteUrlEvents::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() != QEvent::FileOpen)
        return QObject::eventFilter(watched, event);
    const auto& url = static_cast<QFileOpenEvent*>(event)->url();
    if (url.scheme() != QLatin1StringView(driscord::kInviteScheme))
        return false;
    // Launch Services can send the first URL before main connects its listener.
    QTimer::singleShot(0, this, [this, text = url.toString(QUrl::FullyEncoded)] { emit inviteReceived(text); });
    return true;
}
