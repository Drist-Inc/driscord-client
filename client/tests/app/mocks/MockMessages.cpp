#include "mocks/MockMessages.h"

bool MockMessages::forwarding() const { return forwarding_; }

void MockMessages::setForwarding(const bool& value) {
    forwarding_ = value;
    emit forwardChanged();
}

QString MockMessages::forwardError() const { return forwardError_; }

void MockMessages::setForwardError(const QString& value) {
    forwardError_ = value;
    emit forwardChanged();
}

QVariantMap MockMessages::currentLocation() const { return currentLocation_; }

void MockMessages::setCurrentLocation(const QVariantMap& value) {
    currentLocation_ = value;
    emit placeChanged();
    emit forwardDestinationsChanged();
}

int MockMessages::maxForwardMessages() { return 50; }

QVariantList MockMessages::forwardDestinations() const {
    QVariantList records;
    for (int at = 0; at < conversations_->count(); ++at) {
        const auto row = conversations_->get(at);
        const auto group = row.value(QStringLiteral("groupId")).toInt();
        records.append(QVariantMap{
            {"displayName", row.value(QStringLiteral("displayName"))},
            {"avatarUrl", row.value(QStringLiteral("avatarUrl"))},
            {"kind",
             row.value(QStringLiteral("savedMessages")).toBool() ? QStringLiteral("saved")
             : group > 0                                         ? QStringLiteral("group")
                                                                 : QStringLiteral("direct")},
            {"destination",
             group > 0 ? QVariantMap{{"conversationId", group}}
                       : QVariantMap{{"userId", row.value(QStringLiteral("id"))}}},
        });
    }
    for (int at = 0; at < textChannels_->count(); ++at) {
        const auto row = textChannels_->get(at);
        if (!row.value(QStringLiteral("canSend"), true).toBool())
            continue;
        records.append(QVariantMap{
            {"displayName", row.value(QStringLiteral("name"))},
            {"avatarUrl", QString()},
            {"kind", QStringLiteral("channel")},
            {"destination",
             QVariantMap{{"serverId", currentLocation_.value(QStringLiteral("serverId"), 1)},
                         {"channelId", row.value(QStringLiteral("id"))}}},
        });
    }
    return records;
}

void MockMessages::forward(const QVariantMap& source, const QVariantMap& destination, const QVariantList& ids) {
    if (forwarding_)
        return;

    forwardError_.clear();
    forwarding_ = true;
    record(QStringLiteral("forward"), {source, destination, ids});
    emit forwardChanged();
}

void MockMessages::resetForward() { setForwardError({}); }

void MockMessages::finishForward(const QString& error) {
    if (!forwarding_)
        return;

    forwardError_ = error;
    forwarding_ = false;
    emit forwardChanged();
    if (error.isEmpty())
        emit forwarded();
}

QString MockMessages::projectedSendState(const QVariantMap& message) {
    if (!message.value(QStringLiteral("mine")).toBool() || !message.value(QStringLiteral("kind")).toString().isEmpty())
        return {};
    if (message.value(QStringLiteral("pending")).toBool())
        return QStringLiteral("sending");
    if (message.value(QStringLiteral("id")).toLongLong() <= 0)
        return {};
    const auto read = message.value(QStringLiteral("read"));
    if (!read.isValid() || read.isNull())
        return QStringLiteral("sent");
    return read.toBool() ? QStringLiteral("read") : QStringLiteral("unread");
}
