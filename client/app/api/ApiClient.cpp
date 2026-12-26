#include "api/ApiClient.h"
#include "api/ServerRoute.h"
#include "config.hpp"
#include "driscord/version.hpp"
#include "storage/DocumentFiles.h"
#include "utils/log.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QSaveFile>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>

namespace {
    constexpr int kTimeoutMs = driscord::client_config::kRequestTimeoutMs;
    constexpr qint64 kStreamBufferHighWaterBytes = 4 * 1024 * 1024;
    constexpr qint64 kStreamBufferLowWaterBytes = 1 * 1024 * 1024;
    namespace api = driscord::api;

    QByteArray rangeBounds(const api::ByteRange& range) {
        return QByteArray::number(static_cast<qint64>(range.offset)) + "-" +
               QByteArray::number(static_cast<qint64>(range.offset + range.length - 1));
    }

    QByteArray contentRange(const api::ByteRange& range) {
        return "bytes " + rangeBounds(range) + "/" + QByteArray::number(static_cast<qint64>(range.total));
    }

    std::optional<int> statusOf(const QNetworkReply* reply) {
        const QVariant status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
        if (!status.isValid())
            return std::nullopt;
        const int code = status.toInt();
        if (reply->error() == QNetworkReply::NoError || code >= 400)
            return code;
        return std::nullopt;
    }

    QByteArray verbFor(api::Method method) { return QByteArray::fromStdString(std::string(api::to_string(method))); }

    QString quoted(const std::string& text) {
        QString out;
        for (const QChar c : QString::fromStdString(text)) {
            if (c.unicode() < 0x20 || c.unicode() == 0x7f)
                continue;
            if (c == QLatin1Char('"') || c == QLatin1Char('\\'))
                out += QLatin1Char('\\');
            out += c;
        }
        return out;
    }

    bool isSuccess(const QNetworkReply* reply) {
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        return code >= 200 && code < 300;
    }

    class AsyncFileSink final : public std::enable_shared_from_this<AsyncFileSink> {
    public:
        explicit AsyncFileSink(QString path)
            : m_path(std::move(path)) {}

        [[nodiscard]] bool started() const {
            std::scoped_lock lock(m_mutex);
            return m_started;
        }

        [[nodiscard]] bool failed() const {
            std::scoped_lock lock(m_mutex);
            return m_failed;
        }

        bool pauseIfBackpressured(std::function<void()> onResume) {
            std::scoped_lock lock(m_mutex);
            if (m_aborted || m_failed || m_finishing)
                return true;
            if (m_queuedBytes < kStreamBufferHighWaterBytes)
                return false;
            if (onResume)
                m_onResume = std::move(onResume);
            m_resumePending = true;
            return true;
        }

        void enqueue(QByteArray chunk, std::function<void()> onError) {
            bool launch = false;
            {
                std::scoped_lock lock(m_mutex);
                if (m_aborted || m_failed || m_finishing)
                    return;
                m_started = true;
                if (!m_onError && onError)
                    m_onError = std::move(onError);
                m_queuedBytes += chunk.size();
                m_chunks.push_back(std::move(chunk));
                if (!m_draining) {
                    m_draining = true;
                    launch = true;
                }
            }
            if (launch)
                scheduleDrain();
        }

        void finish(QByteArray tail, std::function<void(bool)> done) {
            bool launch = false;
            {
                std::scoped_lock lock(m_mutex);
                m_started = true;
                if (!tail.isEmpty() && !m_aborted && !m_failed) {
                    m_queuedBytes += tail.size();
                    m_chunks.push_back(std::move(tail));
                }
                m_finishing = true;
                m_resumePending = false;
                m_onResume = {};
                m_onFinished = std::move(done);
                if (!m_draining) {
                    m_draining = true;
                    launch = true;
                }
            }
            if (launch)
                scheduleDrain();
        }

        void cancel() {
            std::scoped_lock lock(m_mutex);
            m_aborted = true;
            m_chunks.clear();
            m_queuedBytes = 0;
            m_resumePending = false;
            m_onResume = {};
        }

        void abortAndNotify(std::function<void()> done) {
            bool launch = false;
            bool immediate = false;
            {
                std::scoped_lock lock(m_mutex);
                m_aborted = true;
                m_chunks.clear();
                m_queuedBytes = 0;
                m_resumePending = false;
                m_onResume = {};
                if (!m_started && !m_draining && !m_file) {
                    immediate = true;
                } else {
                    m_finishing = true;
                    m_onFinished = [done = std::move(done)](bool) {
                        if (done)
                            done();
                    };
                    if (!m_draining) {
                        m_draining = true;
                        launch = true;
                    }
                }
            }
            if (immediate) {
                if (done)
                    done();
                return;
            }
            if (launch)
                scheduleDrain();
        }

    private:
        void scheduleDrain() {
            QThreadPool::globalInstance()->start([self = shared_from_this()] { self->drainLoop(); });
        }

        static void postUi(std::function<void()> task) {
            if (!task)
                return;
            if (auto* app = QCoreApplication::instance())
                QMetaObject::invokeMethod(app, std::move(task), Qt::QueuedConnection);
        }

        void drainLoop() {
            for (;;) {
                QByteArray chunk;
                bool hasChunk = false;
                bool doFinish = false;
                bool isAborted = false;
                bool isFailed = false;
                {
                    std::scoped_lock lock(m_mutex);
                    isAborted = m_aborted;
                    isFailed = m_failed;
                    if (isAborted) {
                        m_chunks.clear();
                        m_queuedBytes = 0;
                        m_resumePending = false;
                        m_onResume = {};
                        doFinish = true;
                    } else if (!isFailed && !m_chunks.empty()) {
                        chunk = std::move(m_chunks.front());
                        m_chunks.pop_front();
                        hasChunk = true;
                    } else if (m_finishing) {
                        doFinish = true;
                    } else {
                        m_draining = false;
                        return;
                    }
                }

                if (hasChunk) {
                    const qint64 chunkBytes = chunk.size();
                    bool writeError = false;
                    if (!m_file) {
                        auto opened = document_files::openSave(m_path);
                        if (!opened)
                            writeError = true;
                        else
                            m_file = std::move(*opened);
                    }
                    if (!writeError && !chunk.isEmpty() && m_file->write(chunk) != chunk.size()) {
                        m_file.reset();
                        writeError = true;
                    }
                    chunk.clear();
                    if (writeError) {
                        std::function<void()> errorCb;
                        {
                            std::scoped_lock lock(m_mutex);
                            m_failed = true;
                            m_chunks.clear();
                            m_queuedBytes = 0;
                            m_resumePending = false;
                            m_onResume = {};
                            errorCb = std::exchange(m_onError, {});
                        }
                        postUi(std::move(errorCb));
                    } else {
                        std::function<void()> resumeCb;
                        {
                            std::scoped_lock lock(m_mutex);
                            m_queuedBytes = std::max<qint64>(0, m_queuedBytes - chunkBytes);
                            if (m_resumePending && !m_aborted && !m_failed && !m_finishing &&
                                m_queuedBytes <= kStreamBufferLowWaterBytes) {
                                m_resumePending = false;
                                resumeCb = m_onResume;
                            }
                        }
                        if (resumeCb)
                            postUi(std::move(resumeCb));
                    }
                    continue;
                }

                if (doFinish) {
                    bool ok = false;
                    if (!isAborted && !isFailed) {
                        if (!m_file) {
                            if (auto opened = document_files::openSave(m_path))
                                m_file = std::move(*opened);
                        }
                        if (m_file && document_files::finishSave(*m_file).has_value())
                            ok = true;
                    }
                    m_file.reset();
                    std::function<void(bool)> finishCb;
                    {
                        std::scoped_lock lock(m_mutex);
                        if (!ok && !isAborted)
                            m_failed = true;
                        m_draining = false;
                        m_queuedBytes = 0;
                        m_resumePending = false;
                        m_onResume = {};
                        finishCb = std::exchange(m_onFinished, {});
                        m_onError = {};
                    }
                    if (finishCb)
                        postUi([cb = std::move(finishCb), ok] { cb(ok); });
                    return;
                }
            }
        }

        const QString m_path;
        mutable std::mutex m_mutex;
        std::deque<QByteArray> m_chunks;
        qint64 m_queuedBytes = 0;
        std::unique_ptr<QFileDevice> m_file;
        bool m_started = false;
        bool m_draining = false;
        bool m_finishing = false;
        bool m_aborted = false;
        bool m_failed = false;
        bool m_resumePending = false;
        std::function<void()> m_onResume;
        std::function<void()> m_onError;
        std::function<void(bool)> m_onFinished;
    };

    void abortLater(QNetworkReply* reply) {
        QTimer::singleShot(0, reply, [reply] { reply->abort(); });
    }
} // namespace

namespace {
    enum class Phase
    {
        Running,
        Aborted,
        Done,
    };
} // namespace

struct ApiClient::Xfer {
    Phase phase = Phase::Running;
    QPointer<QNetworkReply> reply;
    std::shared_ptr<AsyncFileSink> sink;
    std::optional<api::Failure> failure;
    std::shared_ptr<api::OperationTrace> trace;
};

const char* ApiClient::platform() {
#if defined(Q_OS_ANDROID)
    return "android";
#elif defined(Q_OS_WIN)
    return "windows";
#elif defined(Q_OS_MACOS)
    return "macos";
#elif defined(Q_OS_IOS)
    return "ios";
#elif defined(Q_OS_WASM)
    return "web";
#else
    return "linux";
#endif
}

ApiClient::ApiClient(QNetworkAccessManager* nam, QObject* parent, std::shared_ptr<ServerRoute> route)
    : QObject(parent)
    , m_nam(nam)
    , m_bulkNam(route ? static_cast<QNetworkAccessManager*>(new RouteNetworkAccessManager(route, this))
                      : new QNetworkAccessManager(this))
    , m_route(std::move(route))
    , m_token([] { return QString(); })
    , m_refresher([](std::function<void(bool)> done) { done(false); })
    , m_decoder(*this) {
    if (m_nam)
        m_bulkNam->setProxy(m_nam->proxy());
}

void ApiClient::setBaseUrl(const QString& url) { m_baseUrl = url; }
QString ApiClient::baseUrl() const { return m_baseUrl; }

void ApiClient::setAuthorization(Token token, Refresher refresher) {
    m_token = std::move(token);
    m_refresher = std::move(refresher);
}

void ApiClient::invalidateAuthorization() { ++m_authorizationGeneration; }

void ApiClient::setLanguage(const QString& language) {
    if (language == m_language)
        return;

    m_language = language;
    QStringList ranges = preferredLanguages(language);
    for (qsizetype i = 1; i < ranges.size(); ++i) ranges[i] += QStringLiteral(";q=0.8");
    m_acceptLanguage = ranges.join(QStringLiteral(", ")).toLatin1();
    emit languageChanged();
}

QString ApiClient::language() const { return m_language; }

QStringList ApiClient::preferredLanguages(const QString& language) {
    if (language.isEmpty())
        return {};
    if (language == QLatin1StringView("en"))
        return {language};
    return {language, QStringLiteral("en")};
}

ApiClient::Target ApiClient::apiTarget(const std::string& path, api::Auth auth) const {
    return {QUrl(m_baseUrl + QString::fromStdString(path)), auth, kTimeoutMs};
}

QString ApiClient::bearer(const Target& target) const {
    switch (target.auth) {
        case api::Auth::Bearer:
            return target.token ? *target.token : m_token();
        case api::Auth::Anonymous:
            return {};
    }
    LOG_WARNING() << "[api] unknown authorization" << static_cast<int>(target.auth);
    return {};
}

void ApiClient::dispatch(Target target, Send send, Done done, api::Attempt attempt) {
    // Keep retries within the account that sent the request.
    if (target.auth == api::Auth::Bearer && target.authorizationGeneration != m_authorizationGeneration) {
        QTimer::singleShot(0, this, [done = std::move(done)] {
            done({.failure = api::Failure{.fault = api::Fault::Unauthorized}});
        });
        return;
    }
    const QString sent = bearer(target);
    QNetworkRequest request(target.url);
    const bool diagnostic = target.url.path() == QStringLiteral("/v1/batches") ||
                            target.url.path() == QStringLiteral("/users/me/telemetry-token");
    if (diagnostic) {
        request.setPriority(QNetworkRequest::LowPriority);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    }
    request.setTransferTimeout(target.timeoutMs);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("X-Driscord-Client-Version",
                         driscord::kTaggedVersion ? driscord::kVersion : driscord::kVersionCore);
    if (target.url.path() == QStringLiteral("/auth/client-compatibility"))
        request.setRawHeader("X-Driscord-Client-Platform", platform());
    if (!sent.isEmpty())
        request.setRawHeader("Authorization", ("Bearer " + sent).toUtf8());
    if (!m_acceptLanguage.isEmpty())
        request.setRawHeader("Accept-Language", m_acceptLanguage);
    if (target.range) {
        request.setRawHeader("Range", "bytes=" + rangeBounds(*target.range));
        request.setRawHeader("Accept-Encoding", "identity");
    }
    const auto address = m_route ? m_route->address() : QHostAddress{};
    if (target.xfer->trace) {
        const auto& event = target.xfer->trace->begin_attempt();
        request.setRawHeader("X-YaTraceId", QByteArray::fromStdString(event.trace_id));
        request.setRawHeader("X-YaSpanId", QByteArray::fromStdString(event.span_id));
    }
    finish(
        send(request),
        target,
        [this, target, send, done = std::move(done), attempt, sent, address, diagnostic](Reply reply) mutable {
            if (target.auth == api::Auth::Bearer && target.authorizationGeneration != m_authorizationGeneration) {
                done({.failure = api::Failure{.fault = api::Fault::Unauthorized}});
                return;
            }
            if (target.xfer->phase == Phase::Aborted || diagnostic) {
                done(std::move(reply));
                return;
            }
            if (reply.status == 426 && reply.body.size() <= 4096 && (!m_route || m_route->address() == address)) {
                const auto error = QJsonDocument::fromJson(QByteArray::fromStdString(reply.body)).object();
                const auto version = error.value(QStringLiteral("minimum_version")).toString();
                if (!version.isEmpty() &&
                    error.value(QStringLiteral("code")).toString() == QLatin1StringView("client_update_required"))
                    emit clientUpdateRequired(version);
            }
            if (!target.allowSessionRefresh) {
                done(std::move(reply));
                return;
            }
            const QString now = m_token();
            const auto token = now.isEmpty() ? api::TokenNow::None
                               : now == sent ? api::TokenNow::Same
                                             : api::TokenNow::Replaced;
            const auto carried = sent.isEmpty() ? api::Sent::Anonymous : api::Sent::Token;
            const auto next = api::after_reply(reply.status, carried, attempt, token);
            switch (next) {
                case api::Next::Deliver:
                    done(std::move(reply));
                    return;
                case api::Next::SendAgain:
                    dispatch(std::move(target), std::move(send), std::move(done), api::Attempt::Again);
                    return;
                case api::Next::RefreshThenSendAgain:
                    m_refresher([self = QPointer(this), target, send, done = std::move(done), reply = std::move(reply)](
                                    bool refreshed) mutable {
                        if (!self)
                            return;
                        if (target.xfer->phase == Phase::Aborted)
                            done({});
                        else if (refreshed)
                            self->dispatch(std::move(target), std::move(send), std::move(done), api::Attempt::Again);
                        else
                            done(std::move(reply));
                    });
                    return;
            }
            LOG_WARNING() << "[api] unknown step after a reply" << static_cast<int>(next);
            done(std::move(reply));
        });
}

void ApiClient::finish(QNetworkReply* reply, const Target& target, std::function<void(Reply)> done) {
    if (!reply) {
        QTimer::singleShot(0, this, [done = std::move(done), failure = target.xfer->failure] {
            done({.failure = failure});
        });
        return;
    }
    const auto xfer = target.xfer;
    xfer->reply = reply;
    if (target.range) {
        reply->setReadBufferSize(std::max<std::int64_t>(target.range->length, 65536) + 1);
        // Reject servers ignoring Range before buffering an entire attachment.
        const auto check = [reply, range = *target.range] {
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if ((status >= 200 && status < 300 &&
                 (status != 206 || reply->rawHeader("Content-Range") != contentRange(range))) ||
                reply->bytesAvailable() > std::max<std::int64_t>(range.length, 65536))
                abortLater(reply);
        };
        connect(reply, &QNetworkReply::metaDataChanged, this, check);
        connect(reply, &QNetworkReply::readyRead, this, check);
    }
    if (target.progress) {
        constexpr qint64 kProgressThrottleMs = 50;
        struct ProgressState {
            qint64 lastSent = 0;
            QElapsedTimer timer;
        };
        const auto state = std::make_shared<ProgressState>();
        const auto report = [xfer, state, progress = target.progress](qint64 sent, qint64 total) {
            if (xfer->phase != Phase::Running || sent < state->lastSent)
                return;
            const bool isFinal = total > 0 && sent >= total;
            if (state->timer.isValid() && !isFinal && state->timer.elapsed() < kProgressThrottleMs)
                return;
            state->lastSent = sent;
            state->timer.restart();
            progress(sent, total > 0 ? total : 0);
        };
        if (target.uploads)
            connect(reply, &QNetworkReply::uploadProgress, this, report);
        else
            connect(reply, &QNetworkReply::downloadProgress, this, report);
    }
    std::shared_ptr<AsyncFileSink> sink;
    if (!target.saveTo.isEmpty()) {
        reply->setReadBufferSize(kStreamBufferHighWaterBytes);
        sink = std::make_shared<AsyncFileSink>(target.saveTo);
        xfer->sink = sink;
        auto drainReply = std::make_shared<std::function<void()>>();
        *drainReply = [reply = QPointer(reply), xfer, sink, weakDrain = std::weak_ptr(drainReply)] {
            if (!reply || reply->isFinished() || xfer->phase != Phase::Running || !isSuccess(reply))
                return;
            if (reply->bytesAvailable() <= 0)
                return;
            if (sink->pauseIfBackpressured([weakDrain] {
                    if (const auto resume = weakDrain.lock())
                        (*resume)();
                })) {
                return;
            }
            QByteArray chunk = reply->readAll();
            if (chunk.isEmpty())
                return;
            sink->enqueue(std::move(chunk), [reply] {
                if (reply)
                    abortLater(reply);
            });
        };
        connect(reply, &QNetworkReply::readyRead, this, [drainReply] { (*drainReply)(); });
    }
    connect(
        reply,
        &QNetworkReply::finished,
        this,
        [this, reply, xfer, sink, range = target.range, done = std::move(done)]() mutable {
            if (xfer->trace) {
                const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
                xfer->trace->end_attempt(code.isValid() ? std::optional(code.toInt()) : std::nullopt,
                                         reply->rawHeader("X-Request-ID").toStdString());
            }
            const auto httpStatus = statusOf(reply);
            const bool success = isSuccess(reply);
            const auto networkError = reply->error();
            bool retryParsed = false;
            const auto retryAfter = reply->rawHeader("Retry-After").toInt(&retryParsed);
            const auto statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto contentRangeHeader = reply->rawHeader("Content-Range");
            QByteArray remaining = reply->readAll();
            reply->deleteLater();

            const auto applyRetryAfter = [retryParsed, retryAfter](Reply& out) {
                if (out.status && retryParsed && retryAfter > 0)
                    out.retry_after = retryAfter;
            };
            const auto failureCode = [networkError, success](bool sinkFailed) {
                if (sinkFailed || (success && networkError == QNetworkReply::NoError))
                    return "file_write_failed";
                if (networkError == QNetworkReply::TimeoutError)
                    return "request_timeout";
                if (networkError == QNetworkReply::HostNotFoundError)
                    return "host_not_found";
                if (networkError == QNetworkReply::ConnectionRefusedError)
                    return "connection_refused";
                if (networkError == QNetworkReply::SslHandshakeFailedError)
                    return "secure_connection_failed";
                return "connection_failed";
            };

            if (sink && xfer->phase != Phase::Aborted && success && networkError == QNetworkReply::NoError) {
                sink->finish(std::move(remaining),
                             [self = QPointer(this), xfer, httpStatus, applyRetryAfter, done = std::move(done)](
                                 bool committed) mutable {
                                 if (!self)
                                     return;
                                 Reply out;
                                 if (xfer->phase != Phase::Aborted) {
                                     if (committed) {
                                         out.status = httpStatus;
                                         applyRetryAfter(out);
                                     } else {
                                         out.failure = api::Failure{
                                             .fault = api::Fault::Offline,
                                             .code = "file_write_failed",
                                         };
                                     }
                                 }
                                 done(std::move(out));
                             });
                return;
            }

            Reply out;
            if (xfer->phase != Phase::Aborted && (!sink || !success)) {
                out = {
                    .status = httpStatus,
                    .body = remaining.toStdString(),
                };
                if (range && success) {
                    const bool rangeMatches = contentRangeHeader == contentRange(*range);
                    if (!out.status || statusCode != 206 || !rangeMatches || std::ssize(out.body) != range->length) {
                        LOG_WARNING() << "Attachment range response rejected: HTTP " << statusCode << ", offset "
                                      << range->offset << ", expected " << range->length << " bytes, received "
                                      << std::ssize(out.body) << ", bounds match " << rangeMatches << ", network error "
                                      << static_cast<int>(networkError);
                        out = {};
                    }
                }
                applyRetryAfter(out);
            }
            if (xfer->phase != Phase::Aborted && !out.status) {
                out.failure = api::Failure{
                    .fault = api::Fault::Offline,
                    .code = failureCode(sink && sink->failed()),
                };
            }
            if (sink && sink->started()) {
                sink->abortAndNotify([self = QPointer(this), done = std::move(done), out = std::move(out)]() mutable {
                    if (self)
                        done(std::move(out));
                });
                return;
            }
            done(std::move(out));
        });
}

ApiClient::Send ApiClient::sender(const api::Request& request, const std::shared_ptr<Xfer>& xfer, bool bulk) {
    auto* nam = bulk ? m_bulkNam : m_nam;
    if (request.file) {
        const auto file = *request.file;
        return [nam, method = request.method, file, xfer](QNetworkRequest req) -> QNetworkReply* {
            auto* mp = new QHttpMultiPart(QHttpMultiPart::FormDataType);
            QHttpPart part;
            part.setHeader(QNetworkRequest::ContentTypeHeader, QString::fromStdString(file.mime_type));
            part.setHeader(QNetworkRequest::ContentDispositionHeader,
                           QStringLiteral("form-data; name=\"%1\"; filename=\"%2\"")
                               .arg(quoted(file.field_name), quoted(file.name)));
            if (file.path.empty()) {
                part.setBody(QByteArray::fromStdString(file.bytes));
            } else {
                auto source = document_files::openRead(QString::fromStdString(file.path));
                if (!source) {
                    xfer->failure = api::Failure{.fault = api::Fault::Refused, .code = "file_unreadable"};
                    delete mp;
                    return static_cast<QNetworkReply*>(nullptr);
                }
                (*source)->setParent(mp);
                part.setBodyDevice(source->release());
            }
            mp->append(part);
            req.setHeader(QNetworkRequest::ContentTypeHeader, {});
            auto* reply = method == api::Method::Post ? nam->post(req, mp) : nam->put(req, mp);
            mp->setParent(reply);
            return reply;
        };
    }
    const QByteArray body = QByteArray::fromStdString(request.body);
    const QByteArray verb = verbFor(request.method);
    return [nam, body, verb, method = request.method](const QNetworkRequest& req) -> QNetworkReply* {
        switch (method) {
            case api::Method::Get:
                return nam->get(req);
            case api::Method::Post:
                return nam->post(req, body);
            case api::Method::Put:
                return nam->put(req, body);
            case api::Method::Delete:
                return nam->deleteResource(req);
            case api::Method::Patch:
                return nam->sendCustomRequest(req, verb, body);
        }
        LOG_WARNING() << "[api] unknown method" << static_cast<int>(method);
        return nam->sendCustomRequest(req, verb, body);
    };
}

void ApiClient::send(const api::Request& request, Done done) { send(request, std::move(done), {}); }

void ApiClient::send(const api::Request& request, Done done, api::SendOptions options) {
    if (options.byte_range) {
        const auto& range = *options.byte_range;
        if (request.method != api::Method::Get || !options.save_to.empty() || range.offset < 0 || range.length <= 0 ||
            range.total <= range.offset || range.length > range.total - range.offset) {
            QTimer::singleShot(0, this, [done = std::move(done)] { done({}); });
            return;
        }
    }
    auto target = apiTarget(request.path, request.auth);
    target.authorizationGeneration = m_authorizationGeneration;
    target.allowSessionRefresh = options.allow_session_refresh;
    target.range = options.byte_range;
    if (options.bearer_token)
        target.token = QString::fromStdString(*options.bearer_token);
    const bool uploads = request.file && !request.file->path.empty();
    const bool bulk = request.file.has_value() || !options.save_to.empty();
    target.saveTo = QString::fromStdString(options.save_to);
    target.uploads = uploads;
    target.progress = std::move(options.progress);
    if (uploads || !target.saveTo.isEmpty())
        target.timeoutMs = driscord::message_config::kTransferIdleTimeoutMs;
    const auto xfer = std::make_shared<Xfer>();
    xfer->trace = std::move(options.trace);
    target.xfer = xfer;
    if (const auto transfer = options.transfer) {
        transfer->abort = [self = QPointer(this), xfer] {
            if (!self || xfer->phase != Phase::Running)
                return;
            xfer->phase = Phase::Aborted;
            if (xfer->trace)
                xfer->trace->cancel();
            if (xfer->sink)
                xfer->sink->cancel();
            if (xfer->reply)
                abortLater(xfer->reply);
        };
        const auto inner = std::move(done);
        done = [transfer, inner](Reply reply) {
            transfer->abort = nullptr;
            inner(std::move(reply));
        };
    }
    dispatch(
        std::move(target),
        sender(request, xfer, bulk),
        [xfer, done = std::move(done)](Reply reply) {
            xfer->phase = Phase::Done;
            done(std::move(reply));
        },
        options.bearer_token ? api::Attempt::Again : api::Attempt::First);
}

QNetworkAccessManager* ApiClient::network() const { return m_nam; }
QNetworkAccessManager* ApiClient::bulkNetwork() const { return m_bulkNam; }
std::shared_ptr<ServerRoute> ApiClient::route() const { return m_route; }

void ApiClient::decode(Reply reply, Decode decode) {
    const auto bytes = reply.body.size();
    const auto owned = std::make_shared<Reply>(std::move(reply));
    const auto parse = std::make_shared<Decode>(std::move(decode));
    if (!m_decoder.submit(bytes, [owned, parse] { return (*parse)(std::move(*owned)); })) {
        LOG_WARNING() << "[api] decode queue is full";
        QTimer::singleShot(0, this, [parse] {
            auto delivery = (*parse)({.failure = api::Failure{.fault = api::Fault::Refused, .code = "client_busy"}});
            if (delivery)
                delivery();
        });
    }
}
