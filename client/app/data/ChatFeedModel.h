#pragma once

#include "data/RecordModel.h"
#include <QPointer>

class QTimer;

class ChatFeedModel : public RecordModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(RecordModel* conversations READ conversations WRITE setConversations NOTIFY sourcesChanged)
    Q_PROPERTY(RecordModel* servers READ servers WRITE setServers NOTIFY sourcesChanged)
    Q_PROPERTY(QVariantMap serverPreviews READ serverPreviews WRITE setServerPreviews NOTIFY previewsChanged)
    Q_PROPERTY(QVariantMap unreadServers READ unreadServers WRITE setUnreadServers NOTIFY previewsChanged)
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY searchChanged)

public:
    explicit ChatFeedModel(QObject* parent = nullptr);
    RecordModel* conversations() const;
    RecordModel* servers() const;
    QVariantMap serverPreviews() const;
    QVariantMap unreadServers() const;
    QString search() const;
    void setConversations(RecordModel* source);
    void setServers(RecordModel* source);
    void setServerPreviews(const QVariantMap& previews);
    void setUnreadServers(const QVariantMap& unread);
    void setSearch(const QString& search);

signals:
    void sourcesChanged();
    void previewsChanged();
    void searchChanged();

private:
    void watchSources();
    void refresh();
    QPointer<RecordModel> m_conversations;
    QPointer<RecordModel> m_servers;
    QVariantMap m_previews;
    QVariantMap m_unread;
    QString m_search;
    QVariantList m_records;
    QList<QMetaObject::Connection> m_connections;
    QTimer* m_refresh;
};
