#include "data/GifSearch.h"
#include "api/client.hpp"
#include "config.hpp"
#include "utils/log.hpp"
#include <QLocale>
#include <QPointer>
#include <QVariantList>
#include <QVariantMap>
#include <algorithm>
#include <memory>
#include <string>
#include <utility>

namespace api = driscord::api;
namespace gifs = driscord::gifs;
namespace gif_config = driscord::gif_config;

namespace {
    QString text(const std::string& value) { return QString::fromStdString(value); }

    // Enough of an error reply to tell a rate limit by its words.
    constexpr std::size_t kErrorBytes = 512;

    GifSearch::Body replyBody(const api::Reply& reply) {
        if (reply.body.size() > gif_config::kSearchReplyBytes)
            return std::unexpected(GifSearch::Failed{0, QStringLiteral("oversized reply")});
        if (reply.status && *reply.status == 200)
            return QByteArray::fromStdString(reply.body);
        if (reply.status) {
            const auto snippetLen = std::min(reply.body.size(), kErrorBytes);
            return std::unexpected(
                GifSearch::Failed{*reply.status,
                                  QString::fromUtf8(reply.body.data(), static_cast<qsizetype>(snippetLen))});
        }
        QString reason;
        if (reply.failure) {
            reason =
                QString::fromStdString(reply.failure->message.empty() ? reply.failure->code : reply.failure->message);
        }
        return std::unexpected(GifSearch::Failed{0, reason});
    }
} // namespace

GifSearch::GifSearch(const QString& locale, Fetch fetch, QObject* parent)
    : QObject(parent)
    , m_available(static_cast<bool>(fetch))
    , m_fetch(std::move(fetch))
    , m_results(new RecordModel({"id", "title", "still", "motion", "width", "height"}, this))
    , m_core(
          std::make_unique<gifs::Klipy>(locale.toStdString()),
          [this](std::uint64_t request, std::string url) {
              if (m_ended || !m_fetch)
                  return;
              m_fetch(QUrl(text(url)), [self = QPointer(this), request](Body answer) {
                  if (!self || self->m_ended)
                      return;
                  if (answer)
                      self->m_core.fetched(request, answer->toStdString());
                  else
                      self->m_core.fetched(request,
                                           std::unexpected(gifs::http_failure(answer.error().status,
                                                                              answer.error().reason.toStdString())));
              });
          },
          [this] {
              if (m_ended)
                  return;
              show();
          }) {}

GifSearch::GifSearch(const QString& locale, api::Client* client, QObject* parent)
    : GifSearch(locale,
                client ? Fetch([this, client](const QUrl& url, std::function<void(Body)> done) {
                    abortReply();
                    if (m_ended)
                        return;
                    auto transfer = std::make_shared<api::Transfer>();
                    m_transfer = transfer;
                    const api::Request request{
                        .method = api::Method::Get,
                        .path = url.toString().toStdString(),
                        .auth = api::Auth::Bearer,
                        .retry_safe = true,
                    };
                    api::SendOptions options;
                    options.transfer = transfer;
                    client->send(
                        request,
                        [self = QPointer(this), transfer, done = std::move(done)](api::Reply reply) {
                            if (!self || self->m_ended)
                                return;
                            if (self->m_transfer == transfer)
                                self->m_transfer.reset();
                            done(replyBody(reply));
                        },
                        std::move(options));
                })
                       : Fetch{},
                parent) {}

GifSearch::~GifSearch() { end(); }

void GifSearch::abortReply() {
    if (auto old = std::exchange(m_transfer, {})) {
        if (old->abort)
            old->abort();
    }
}

void GifSearch::end() {
    if (m_ended)
        return;
    m_ended = true;
    abortReply();
    m_core.end();
    if (m_projecting) {
        m_projectionDirty = true;
        return;
    }
    if (m_results->count() > 0) {
        m_projecting = true;
        const QPointer<GifSearch> alive(this);
        m_results->setRecords({});
        if (alive)
            m_projecting = false;
    }
}

QString GifSearch::systemLocale() {
    const auto territory = QLocale::system().territory();
    return territory == QLocale::AnyTerritory ? QString() : QLocale::territoryToCode(territory).toLower();
}

bool GifSearch::available() const { return m_available; }

GifSearch::State GifSearch::state() const {
    switch (m_core.state()) {
        case gifs::Search::State::Empty:
            return State::Empty;
        case gifs::Search::State::Loading:
            return State::Loading;
        case gifs::Search::State::Shown:
            return State::Shown;
        case gifs::Search::State::LoadingMore:
            return State::LoadingMore;
        case gifs::Search::State::Limited:
            return State::Limited;
        case gifs::Search::State::Unavailable:
            return State::Unavailable;
    }
    LOG_ERROR() << "[gifs] an unknown search state" << static_cast<int>(m_core.state());
    return State::Empty;
}

QString GifSearch::query() const { return text(m_core.query()); }

bool GifSearch::hasMore() const { return m_core.more_available(); }

RecordModel* GifSearch::results() const { return m_results; }

void GifSearch::find(const QString& query) {
    if (m_ended || !m_available)
        return;
    m_core.find(query.toStdString());
    if (m_core.state() == gifs::Search::State::Empty)
        abortReply();
}

void GifSearch::more() {
    if (!m_ended)
        m_core.more();
}

QString GifSearch::link(int index) const {
    const auto& found = m_core.found();
    if (index < 0 || static_cast<std::size_t>(index) >= found.size())
        return {};
    return text(gifs::link_text(found[static_cast<std::size_t>(index)]));
}

gifs::Search& GifSearch::core() { return m_core; }

void GifSearch::show() {
    if (m_projecting) {
        m_projectionDirty = true;
        return;
    }
    if (m_ended)
        return;
    m_projecting = true;
    const QPointer<GifSearch> alive(this);
    bool notify = false;
    for (;;) {
        m_projectionDirty = false;
        if (m_ended) {
            if (m_results->count() > 0)
                m_results->setRecords({});
            if (!alive)
                return;
            break;
        }
        QVariantList records;
        const auto& found = m_core.found();
        records.reserve(static_cast<qsizetype>(found.size()));
        for (std::size_t at = 0; at < found.size(); ++at) {
            const auto& gif = found[at];
            // The tile keeps the shape of the clip it plays.
            const auto& sized = gif.motion.width > 0 && gif.motion.height > 0 ? gif.motion : gif.shared;
            records.append(QVariantMap{
                {"id", static_cast<int>(at)},
                {"title", text(gif.title)},
                {"still", text(gif.still.url)},
                {"motion", text(gif.motion.url)},
                {"width", sized.width},
                {"height", sized.height},
            });
        }
        m_results->setRecords(records);
        if (!alive)
            return;
        notify = true;
        if (m_ended) {
            if (m_results->count() > 0)
                m_results->setRecords({});
            if (!alive)
                return;
            break;
        }
        if (!m_projectionDirty)
            break;
    }
    m_projecting = false;
    if (notify && !m_ended)
        emit changed();
}
