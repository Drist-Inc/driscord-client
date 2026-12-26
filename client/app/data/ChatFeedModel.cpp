#include "data/ChatFeedModel.h"
#include <QTimer>
#include <algorithm>

ChatFeedModel::ChatFeedModel(QObject* parent)
    : RecordModel({"id",
                   "targetId",
                   "server",
                   "groupId",
                   "savedMessages",
                   "displayName",
                   "avatarUrl",
                   "preview",
                   "author",
                   "timestamp",
                   "lastMessageId",
                   "unread"},
                  parent)
    , m_refresh(new QTimer(this)) {
    m_refresh->setSingleShot(true);
    m_refresh->setInterval(0);
    connect(m_refresh, &QTimer::timeout, this, &ChatFeedModel::refresh);
}

RecordModel* ChatFeedModel::conversations() const { return m_conversations; }
RecordModel* ChatFeedModel::servers() const { return m_servers; }
QVariantMap ChatFeedModel::serverPreviews() const { return m_previews; }
QVariantMap ChatFeedModel::unreadServers() const { return m_unread; }
QString ChatFeedModel::search() const { return m_search; }

void ChatFeedModel::setConversations(RecordModel* source) {
    if (m_conversations == source)
        return;
    m_conversations = source;
    watchSources();
}

void ChatFeedModel::setServers(RecordModel* source) {
    if (m_servers == source)
        return;
    m_servers = source;
    watchSources();
}

void ChatFeedModel::setServerPreviews(const QVariantMap& previews) {
    if (m_previews == previews)
        return;
    m_previews = previews;
    m_refresh->start();
    emit previewsChanged();
}

void ChatFeedModel::setUnreadServers(const QVariantMap& unread) {
    if (m_unread == unread)
        return;
    m_unread = unread;
    m_refresh->start();
    emit previewsChanged();
}

void ChatFeedModel::setSearch(const QString& search) {
    if (m_search == search)
        return;
    m_search = search;
    refresh();
    emit searchChanged();
}

void ChatFeedModel::watchSources() {
    for (const auto& connection : m_connections) disconnect(connection);
    m_connections.clear();
    for (auto* source : {m_conversations.data(), m_servers.data()}) {
        if (!source)
            continue;
        const auto changed = [this] { m_refresh->start(); };
        m_connections.append(connect(source, &QAbstractItemModel::dataChanged, this, changed));
        m_connections.append(connect(source, &QAbstractItemModel::rowsInserted, this, changed));
        m_connections.append(connect(source, &QAbstractItemModel::rowsRemoved, this, changed));
        m_connections.append(connect(source, &QAbstractItemModel::rowsMoved, this, changed));
        m_connections.append(connect(source, &QAbstractItemModel::modelReset, this, changed));
        m_connections.append(connect(source, &QObject::destroyed, this, changed));
    }
    refresh();
    emit sourcesChanged();
}

void ChatFeedModel::refresh() {
    QVariantList records;
    for (auto* source : {m_conversations.data(), m_servers.data()}) {
        if (!source)
            continue;
        const bool server = source == m_servers;
        for (int i = 0; i < source->count(); ++i) {
            const auto original = source->get(i);
            const auto id = original.value(QStringLiteral("id")).toInt();
            auto row = server ? m_previews.value(QString::number(id)).toMap() : original;
            row.insert(QStringLiteral("id"),
                       (server ? QStringLiteral("server:") : QStringLiteral("chat:")) + QString::number(id));
            row.insert(QStringLiteral("targetId"), id);
            row.insert(QStringLiteral("server"), server);
            row.insert(QStringLiteral("groupId"), server ? -1 : original.value(QStringLiteral("groupId"), -1).toInt());
            row.insert(QStringLiteral("savedMessages"),
                       !server && original.value(QStringLiteral("savedMessages")).toBool());
            row.insert(QStringLiteral("displayName"),
                       original.value(server ? QStringLiteral("name") : QStringLiteral("displayName"), QString()));
            row.insert(QStringLiteral("avatarUrl"), original.value(QStringLiteral("avatarUrl"), QString()));
            row.insert(QStringLiteral("unread"),
                       server ? m_unread.value(QString::number(id)).toBool()
                              : original.value(QStringLiteral("unread")).toBool());
            for (const auto* field : {"preview", "author", "timestamp"}) {
                if (!row.contains(QLatin1StringView(field)))
                    row.insert(QLatin1StringView(field), QString());
            }
            if (!row.contains(QStringLiteral("lastMessageId")))
                row.insert(QStringLiteral("lastMessageId"), 0);
            const auto query = m_search.trimmed();
            if (query.isEmpty() ||
                row.value(QStringLiteral("displayName")).toString().contains(query, Qt::CaseInsensitive))
                records.append(row);
        }
    }
    std::ranges::stable_sort(records, [](const QVariant& one, const QVariant& two) {
        const auto a = one.toMap();
        const auto b = two.toMap();
        if (a.value(QStringLiteral("savedMessages")).toBool() != b.value(QStringLiteral("savedMessages")).toBool())
            return a.value(QStringLiteral("savedMessages")).toBool();
        return a.value(QStringLiteral("lastMessageId")).toLongLong() >
               b.value(QStringLiteral("lastMessageId")).toLongLong();
    });
    setRecords(records);
}
