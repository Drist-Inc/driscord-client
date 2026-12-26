#pragma once
#include "api/gifs/search.hpp"
#include "data/RecordModel.h"
#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>

namespace driscord::api {
    class Client;
    struct Transfer;
} // namespace driscord::api

// GIF search of the composer's panel, routed through the backend API
// (GET /users/me/gifs/search) with Bearer auth. Media still loads from CDN.
class GifSearch : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("GIF search comes with the messages")
    Q_CLASSINFO("RegisterEnumClassesUnscoped", "false")
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(State state READ state NOTIFY changed)
    Q_PROPERTY(QString query READ query NOTIFY changed)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY changed)
    Q_PROPERTY(RecordModel* results READ results CONSTANT)
public:
    enum class State
    {
        Empty,
        Loading,
        Shown,
        LoadingMore,
        Limited,
        Unavailable,
    };
    Q_ENUM(State)

    // An HTTP status, 0 when no reply came, and what the reply or the network said.
    struct Failed {
        int status = 0;
        QString reason;
    };
    using Body = std::expected<QByteArray, Failed>;
    // Answers asynchronously, once; a newer fetch may abort an older one.
    using Fetch = std::function<void(const QUrl& url, std::function<void(Body)> done)>;

    GifSearch(const QString& locale, Fetch fetch, QObject* parent = nullptr);
    GifSearch(const QString& locale, driscord::api::Client* api, QObject* parent = nullptr);
    ~GifSearch() override;

    // The user's country as an ISO 3166 alpha-2 code, lower case.
    static QString systemLocale();

    bool available() const;
    State state() const;
    QString query() const;
    bool hasMore() const;
    RecordModel* results() const;

    Q_INVOKABLE void find(const QString& query);
    Q_INVOKABLE void more();
    // The message text that shares a result, or empty for an unknown index.
    Q_INVOKABLE QString link(int index) const;
    void end();

    driscord::gifs::Search& core();

signals:
    void changed();

private:
    void show();
    void abortReply();

    const bool m_available;
    const Fetch m_fetch;
    std::shared_ptr<driscord::api::Transfer> m_transfer;
    bool m_ended = false;
    bool m_projecting = false;
    bool m_projectionDirty = false;
    RecordModel* m_results;
    driscord::gifs::Search m_core;
};
