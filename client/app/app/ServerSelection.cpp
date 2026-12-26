#include "app/ServerSelection.h"
#include "api/ServerRoute.h"
#include "data/CountryRegion.h"
#include "storage/SecretStore.h"
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
    constexpr auto kServerSelection = "/serverSelection";
    constexpr auto kServerDirectory = "/serverDirectory";
    constexpr auto kServerDirectoryPath = "/.well-known/driscord/edges.json";
    constexpr auto kAutomaticServer = "auto";
    constexpr int kServerDirectoryIntervalMs = 60000;
    constexpr int kServerProbeIntervalMs = 30000;
    constexpr int kServerLatencyWindowMs = 120000;
    constexpr int kServerProbeTimeoutMs = 3500;
    constexpr qsizetype kServerDirectoryLimit = 16;
    constexpr qsizetype kServerDirectoryByteLimit = 16384;
    constexpr int kServerIndexLimit = 65535;
    QNetworkRequest serverProbeRequest(const QString& origin, QLatin1StringView path) {
        QUrl url(origin);
        url.setPath(QString(path));
        QNetworkRequest request(url);
        request.setTransferTimeout(kServerProbeTimeoutMs);
        request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
        request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        return request;
    }

    bool serverProbeSucceeded(const QNetworkReply& reply) {
        return reply.error() == QNetworkReply::NoError &&
               reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
    }

    QNetworkReply* requestServerProbe(QNetworkAccessManager& network, const QNetworkRequest& request, qint64 limit) {
        auto* reply = network.get(request);
        reply->setReadBufferSize(limit + 1);
        QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply, limit] {
            if (reply->bytesAvailable() > limit)
                reply->abort();
        });
        QTimer::singleShot(kServerProbeTimeoutMs, reply, [reply] {
            if (reply->isRunning())
                reply->abort();
        });
        return reply;
    }

} // namespace

ServerSelection::ServerSelection(QString apiBaseUrl,
                                 QString settingsGroup,
                                 std::shared_ptr<ServerRoute> route,
                                 QNetworkAccessManager* network,
                                 QObject* parent)
    : QObject(parent)
    , m_apiBaseUrl(std::move(apiBaseUrl))
    , m_serverSettingsGroup(std::move(settingsGroup))
    , m_serverRoute(std::move(route))
    , m_network(network) {}

void ServerSelection::start() {
    m_serverProbeClock.start();
    if (!m_serverRoute->available()) {
        announceReady();
        return;
    }
    m_serverDirectoryNetwork = new QNetworkAccessManager(this);
    QSettings settings;
    auto defaultSelection = QVariant(QString::fromLatin1(kAutomaticServer));
    QVariant defaultDirectory;
    // The unscoped values were written only for this origin by older clients.
    if (SecretStore::canonicalOrigin(m_apiBaseUrl) == QLatin1StringView("https://api.driscord.org")) {
        defaultSelection = settings.value(QStringLiteral("network/serverSelection"), defaultSelection);
        defaultDirectory = settings.value(QStringLiteral("network/serverDirectory"));
    }
    m_serverPreference =
        settings.value(m_serverSettingsGroup + QLatin1StringView(kServerSelection), defaultSelection).toString();
    applyServerDirectory(
        settings.value(m_serverSettingsGroup + QLatin1StringView(kServerDirectory), defaultDirectory).toByteArray());
    auto* refreshTimer = new QTimer(this);
    connect(refreshTimer, &QTimer::timeout, this, &ServerSelection::refreshServerDirectory);
    refreshTimer->start(kServerDirectoryIntervalMs);
    auto* probeTimer = new QTimer(this);
    connect(probeTimer, &QTimer::timeout, this, &ServerSelection::retryDue);
    probeTimer->start(kServerProbeIntervalMs);
    refreshServerDirectory();
    QTimer::singleShot(kServerProbeTimeoutMs, this, &ServerSelection::announceReady);
}

void ServerSelection::announceReady() {
    if (!std::exchange(m_ready, true))
        emit routeReady();
}

void ServerSelection::retryAutomaticRoute() {
    if (selectedServerAddress().isNull())
        probeServers(false);
}

bool ServerSelection::available() const { return m_serverOptions.size() > 1; }

QHostAddress ServerSelection::selectedServerAddress() const {
    if (!available())
        return {};
    for (const auto& option : m_serverOptions) {
        if (option.id == m_serverPreference)
            return option.address;
    }
    return {};
}

QString ServerSelection::selection() const {
    return selectedServerAddress().isNull() ? QString::fromLatin1(kAutomaticServer) : m_serverPreference;
}

int ServerSelection::serverRegionIndex(const ServerOption& server) const {
    if (server.region.isEmpty() || std::ranges::count(m_serverOptions, server.region, &ServerOption::region) < 2)
        return 0;
    return server.index;
}

QVariantList ServerSelection::options() const {
    QVariantList options;
    options.reserve(m_serverOptions.size());
    const auto cutoff = m_serverProbeClock.elapsed() - kServerLatencyWindowMs;
    for (const auto& server : m_serverOptions) {
        const auto result = m_serverProbes.constFind(server.address);
        auto latency = qint64{-1};
        auto state = QStringLiteral("checking");
        if (result != m_serverProbes.cend()) {
            if (result->state == ServerProbeResult::State::Unreachable) {
                state = QStringLiteral("unreachable");
            } else if (result->state == ServerProbeResult::State::Available) {
                qint64 total = 0;
                qsizetype count = 0;
                for (const auto& sample : result->samples) {
                    if (sample.atMs >= cutoff) {
                        total += sample.latencyMs;
                        ++count;
                    }
                }
                if (count) {
                    latency = total / count;
                    state = QStringLiteral("available");
                }
            }
        }
        options.append(QVariantMap{{QStringLiteral("id"), server.id},
                                   {QStringLiteral("label"), server.label},
                                   {QStringLiteral("region"), server.region},
                                   {QStringLiteral("regionName"), country_region::name(server.region)},
                                   {QStringLiteral("regionFlag"), country_region::flagSource(server.region)},
                                   {QStringLiteral("regionIndex"), serverRegionIndex(server)},
                                   {QStringLiteral("state"), state},
                                   {QStringLiteral("latencyMs"), latency}});
    }
    return options;
}

void ServerSelection::select(const QString& id) {
    if (!available() || id == m_serverPreference)
        return;
    const bool automatic = id == QLatin1StringView(kAutomaticServer);
    if (!automatic &&
        std::ranges::none_of(m_serverOptions, [&id](const ServerOption& option) { return option.id == id; }))
        return;
    m_serverPreference = id;
    QSettings().setValue(m_serverSettingsGroup + QLatin1StringView(kServerSelection), id);
    if (automatic) {
        probeServers(false);
    } else {
        useServerAddress(selectedServerAddress());
        announceReady();
    }
    emit selectionChanged();
}

void ServerSelection::useServerAddress(const QHostAddress& address) {
    const bool changed = m_serverRoute->address() != address;
    const auto option = std::ranges::find(m_serverOptions, address, &ServerOption::address);
    if (option != m_serverOptions.end())
        m_serverRoute->setAddress(address, option->label, option->region, serverRegionIndex(*option));
    else
        m_serverRoute->setAddress(address);
    if (changed)
        emit addressChanged();
}

bool ServerSelection::applyServerDirectory(const QByteArray& document) {
    if (document.isEmpty() || document.size() > kServerDirectoryByteLimit)
        return false;
    const auto servers = QJsonDocument::fromJson(document).object().value(QStringLiteral("servers"));
    if (!servers.isArray())
        return false;
    const auto entries = servers.toArray();
    if (entries.size() > kServerDirectoryLimit)
        return false;

    static const QRegularExpression idPattern(QStringLiteral("\\A[a-z0-9][a-z0-9-]{0,31}\\z"));
    static const QRegularExpression unsafeLabel(QStringLiteral("[<>\\p{C}]"));
    QList<ServerOption> options;
    QSet<QString> ids;
    QSet<QHostAddress> addresses;
    QHash<QString, qsizetype> regionCounts;
    QHash<QString, QSet<int>> regionIndices;
    for (const auto& entry : entries) {
        const auto item = entry.toObject();
        auto id = item.value(QStringLiteral("id")).toString();
        auto label = item.value(QStringLiteral("label")).toString().trimmed();
        QHostAddress address(item.value(QStringLiteral("address")).toString());
        auto region = item.value(QStringLiteral("region")).toString();
        const bool legacy = id == QLatin1StringView("ru") || id == QLatin1StringView("cz");
        if (region.isEmpty() && legacy)
            region = id;
        int index = legacy ? 1 : 0;
        const auto indexValue = item.value(QStringLiteral("index"));
        if (!indexValue.isUndefined()) {
            const auto value = indexValue.toDouble(-1);
            if (!indexValue.isDouble() || value < 1 || value > kServerIndexLimit || std::floor(value) != value)
                return false;
            index = static_cast<int>(value);
        }
        if (!idPattern.match(id).hasMatch() || id == QLatin1StringView(kAutomaticServer) || label.isEmpty() ||
            label.size() > 64 || label.contains(unsafeLabel) || !address.isGlobal() ||
            (!region.isEmpty() && !idPattern.match(region).hasMatch()) || ids.contains(id) ||
            addresses.contains(address))
            return false;
        ids.insert(id);
        addresses.insert(address);
        if (!region.isEmpty()) {
            ++regionCounts[region];
            if (index)
                regionIndices[region].insert(index);
        }
        options.append({std::move(id), std::move(label), std::move(address), std::move(region), index});
    }
    for (auto region = regionCounts.cbegin(); region != regionCounts.cend(); ++region) {
        if (region.value() > 1 && regionIndices.value(region.key()).size() != region.value())
            return false;
    }
    if (m_serverOptions == options)
        return true;

    const auto previous = selection();
    m_serverOptions = std::move(options);
    m_serverProbes.clear();
    m_lastServerLatencyProbeMs.reset();
    ++m_serverDirectoryRevision;
    const auto selected = selectedServerAddress();
    if (!selected.isNull()) {
        useServerAddress(selected);
        announceReady();
    } else {
        const auto current = m_serverRoute->address();
        useServerAddress(addresses.contains(current) ? current : QHostAddress{});
    }
    emit optionsChanged();
    if (previous != selection())
        emit selectionChanged();
    probeServers(false);
    return true;
}

void ServerSelection::refreshServerDirectory() {
    if (m_serverDirectoryInProgress)
        return;
    m_serverDirectoryInProgress = true;
    struct Refresh {
        QSet<QHostAddress> tried;
        QList<QByteArray> alternatives;
        int pending = 1;
        bool accepted = false;
        bool directPending = true;
        bool lookupPending = true;
    };
    auto refresh = std::make_shared<Refresh>();
    const auto route = m_serverRoute->directoryRoute();
    const auto stale = [this, route] { return route != m_serverRoute->directoryRoute(); };
    const auto finish = [this, refresh, stale] {
        if (--refresh->pending == 0) {
            m_serverDirectoryInProgress = false;
            if (stale())
                return refreshServerDirectory();
            if (m_serverOptions.isEmpty())
                announceReady();
        }
    };
    const auto accept = [this, refresh](const QByteArray& body) {
        if (!applyServerDirectory(body))
            return false;
        refresh->accepted = true;
        QSettings settings;
        const auto key = m_serverSettingsGroup + QLatin1StringView(kServerDirectory);
        if (settings.value(key).toByteArray() != body)
            settings.setValue(key, body);
        if (m_serverOptions.isEmpty())
            announceReady();
        return true;
    };
    const auto fetch = [this, refresh, finish, accept, stale](const QHostAddress& address, bool direct) {
        if (!direct) {
            if (refresh->accepted || !address.isGlobal() || refresh->tried.contains(address) ||
                refresh->tried.size() >= kServerDirectoryLimit)
                return;
            refresh->tried.insert(address);
        }
        ++refresh->pending;
        auto request = serverProbeRequest(m_apiBaseUrl, QLatin1StringView(kServerDirectoryPath));
        if (!direct)
            request = m_serverRoute->requestFor(std::move(request), address);
        // A normal DNS/TLS request gives the API origin precedence over cached routes.
        auto* reply = requestServerProbe(*m_serverDirectoryNetwork, request, kServerDirectoryByteLimit);
        connect(reply, &QNetworkReply::finished, this, [reply, refresh, finish, accept, direct, stale] {
            reply->deleteLater();
            if (stale())
                return finish();
            if (direct) {
                refresh->directPending = false;
                const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (status == 404 || status == 410)
                    accept(QByteArrayLiteral("{\"servers\":[]}"));
                else if (serverProbeSucceeded(*reply))
                    accept(reply->read(kServerDirectoryByteLimit + 1));
                for (const auto& body : std::as_const(refresh->alternatives)) {
                    if (refresh->accepted || accept(body))
                        break;
                }
                refresh->alternatives.clear();
            } else if (!refresh->accepted && serverProbeSucceeded(*reply)) {
                auto body = reply->read(kServerDirectoryByteLimit + 1);
                if (refresh->directPending)
                    refresh->alternatives.append(std::move(body));
                else
                    accept(body);
            }
            finish();
        });
    };
    fetch({}, true);
    for (const auto& server : m_serverOptions) fetch(server.address, false);
    // QHostInfo uses the system resolver directly, outside the application proxy.
    if (!route.allowHostLookup)
        return finish();
    const auto lookup =
        QHostInfo::lookupHost(QUrl(m_apiBaseUrl).host(), this, [refresh, fetch, finish, stale](const QHostInfo& info) {
            if (!refresh->lookupPending)
                return;
            refresh->lookupPending = false;
            if (!stale())
                for (const auto& address : info.addresses()) fetch(address, false);
            finish();
        });
    QTimer::singleShot(kServerProbeTimeoutMs, this, [refresh, lookup, finish] {
        if (!refresh->lookupPending)
            return;
        refresh->lookupPending = false;
        QHostInfo::abortHostLookup(lookup);
        finish();
    });
}

void ServerSelection::checkAvailability() {
    if (!available())
        return;
    emit optionsChanged();
    probeServers(true);
}

void ServerSelection::probeServers(bool measureLatency) {
    if (m_serverProbeInProgress || m_serverOptions.isEmpty())
        return;
    const auto now = m_serverProbeClock.elapsed();
    if (measureLatency && m_lastServerLatencyProbeMs && now - *m_lastServerLatencyProbeMs < kServerProbeIntervalMs)
        return;
    if (measureLatency)
        m_lastServerLatencyProbeMs = now;
    struct Probe {
        QHostAddress firstHealthy;
        qsizetype pending;
        bool currentHealthy = false;
    };
    auto probe = std::make_shared<Probe>(Probe{{}, m_serverOptions.size()});
    m_serverProbeInProgress = true;
    const auto revision = m_serverDirectoryRevision;
    const auto route = m_serverRoute->directoryRoute();
    const auto request = serverProbeRequest(m_apiBaseUrl, QLatin1StringView("/healthz"));
    for (const auto& option : m_serverOptions) {
        const auto target = option.address;
        auto* reply = requestServerProbe(*m_network, m_serverRoute->requestFor(request, target), 32);
        const auto elapsed = std::make_shared<QElapsedTimer>();
        if (measureLatency)
            connect(reply, &QNetworkReply::requestSent, reply, [elapsed] { elapsed->start(); });
        connect(reply, &QNetworkReply::finished, this, [this, reply, probe, revision, target, elapsed, route] {
            const bool healthy = serverProbeSucceeded(*reply) && reply->read(32).trimmed() == "ok";
            reply->deleteLater();
            const bool complete = --probe->pending == 0;
            if (revision != m_serverDirectoryRevision || route != m_serverRoute->directoryRoute()) {
                if (complete) {
                    m_serverProbeInProgress = false;
                    probeServers(false);
                }
                return;
            }
            auto& result = m_serverProbes[target];
            result.state = healthy ? ServerProbeResult::State::Available : ServerProbeResult::State::Unreachable;
            const auto at = m_serverProbeClock.elapsed();
            while (!result.samples.isEmpty() && result.samples.first().atMs < at - kServerLatencyWindowMs)
                result.samples.removeFirst();
            if (healthy && elapsed->isValid())
                result.samples.append({at, elapsed->elapsed()});
            emit optionsChanged();
            if (selectedServerAddress().isNull()) {
                if (healthy) {
                    if (probe->firstHealthy.isNull())
                        probe->firstHealthy = target;
                    if (m_serverRoute->address().isNull())
                        useServerAddress(target);
                    if (m_serverRoute->address() == target)
                        probe->currentHealthy = true;
                }
                if (complete && !probe->currentHealthy)
                    useServerAddress(probe->firstHealthy);
                if (healthy || complete)
                    announceReady();
            }
            if (complete)
                m_serverProbeInProgress = false;
        });
    }
}
