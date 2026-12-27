#include "data/AvatarImageProvider.h"
#include "storage/EncryptedCache.h"
#include "support/test_suites.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QQuickTextureFactory>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <array>
#include <chrono>
#include <cstring>
#include <optional>

namespace {
    struct Response {
        QByteArray bytes;
        int delay = 0;
        int status = 200;
        QNetworkReply::NetworkError error = QNetworkReply::NoError;
    };

    QByteArray png(QColor color) {
        QImage image(32, 16, QImage::Format_RGB32);
        image.fill(color);
        QByteArray bytes;
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        return bytes;
    }

    class MemoryReply final : public QNetworkReply {
    public:
        MemoryReply(const QNetworkRequest& request, Response response, QObject* parent)
            : QNetworkReply(parent)
            , m_bytes(std::move(response.bytes)) {
            setRequest(request);
            setUrl(request.url());
            setOperation(QNetworkAccessManager::GetOperation);
            open(QIODevice::ReadOnly | QIODevice::Unbuffered);
            QTimer::singleShot(response.delay, this, [this, response] {
                if (isFinished())
                    return;
                setAttribute(QNetworkRequest::HttpStatusCodeAttribute, response.status);
                if (response.error != QNetworkReply::NoError)
                    setError(response.error, QStringLiteral("Request failed"));
                setHeader(QNetworkRequest::ContentLengthHeader, m_bytes.size());
                emit metaDataChanged();
                emit readyRead();
                if (!isFinished()) {
                    setFinished(true);
                    emit finished();
                }
            });
        }
        void abort() override {
            if (isFinished())
                return;
            setError(QNetworkReply::OperationCanceledError, QStringLiteral("Cancelled"));
            setFinished(true);
            emit finished();
        }
        bool isSequential() const override { return true; }
        qint64 bytesAvailable() const override { return m_bytes.size() - m_offset + QNetworkReply::bytesAvailable(); }

    protected:
        qint64 readData(char* output, qint64 maximum) override {
            const auto size = std::min<qint64>(maximum, m_bytes.size() - m_offset);
            if (size <= 0)
                return -1;
            std::memcpy(output, m_bytes.constData() + m_offset, size);
            m_offset += size;
            return size;
        }

    private:
        QByteArray m_bytes;
        qint64 m_offset = 0;
    };

    class MemoryNetwork final : public QNetworkAccessManager {
    public:
        QList<QByteArray> bodies;
        QList<int> delays;
        QList<int> statuses;
        QList<QNetworkReply::NetworkError> errors;
        QList<QNetworkRequest> requests;

    protected:
        QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override {
            requests.append(request);
            return new MemoryReply(request,
                                   {.bytes = bodies.isEmpty() ? QByteArray() : bodies.takeFirst(),
                                    .delay = delays.isEmpty() ? 0 : delays.takeFirst(),
                                    .status = statuses.isEmpty() ? 200 : statuses.takeFirst(),
                                    .error = errors.isEmpty() ? QNetworkReply::NoError : errors.takeFirst()},
                                   this);
        }
    };
} // namespace

class TestAvatarImages : public QObject {
    Q_OBJECT
private slots:
    void originalImageResponsesRecoverAfterTemporaryServerFailure() {
        MemoryNetwork network;
        const auto original = png(Qt::red);
        network.bodies = {{}, {}, {}, {}, original};
        network.statuses = {503, 503, 503, 503, 200};
        network.errors = {QNetworkReply::ServiceUnavailableError,
                          QNetworkReply::ServiceUnavailableError,
                          QNetworkReply::ServiceUnavailableError,
                          QNetworkReply::ServiceUnavailableError,
                          QNetworkReply::NoError};
        AvatarImages images(nullptr, &network);
        AvatarImageProvider provider(&images);
        const auto url = QStringLiteral("https://example.test/avatar.png");
        const auto id = images.source(url).mid(QStringLiteral("image://avatars/").size());
        std::unique_ptr<QQuickImageResponse> self(provider.requestImageResponse(id, QSize(32, 32)));
        std::unique_ptr<QQuickImageResponse> popup(provider.requestImageResponse(id, QSize(52, 52)));
        std::unique_ptr<QQuickImageResponse> settings(provider.requestImageResponse(id, QSize(80, 80)));
        QSignalSpy selfFinished(self.get(), &QQuickImageResponse::finished);
        QSignalSpy popupFinished(popup.get(), &QQuickImageResponse::finished);
        QSignalSpy settingsFinished(settings.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE_WITH_TIMEOUT(selfFinished.count(), 1, 10000);
        QTRY_COMPARE(popupFinished.count(), 1);
        QTRY_COMPARE(settingsFinished.count(), 1);
        QVERIFY2(self->errorString().isEmpty(), qPrintable(self->errorString()));
        QVERIFY(popup->errorString().isEmpty());
        QVERIFY(settings->errorString().isEmpty());
        std::unique_ptr<QQuickTextureFactory> texture(self->textureFactory());
        QVERIFY(texture);
        QCOMPARE(texture->image().pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(network.requests.size(), 5);

        std::unique_ptr<QQuickImageResponse> member(provider.requestImageResponse(id, QSize(32, 32)));
        QSignalSpy memberFinished(member.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(memberFinished.count(), 1);
        QVERIFY(member->errorString().isEmpty());
        QCOMPARE(network.requests.size(), 5);
    }

    void backgroundBudgetEvictsLargeEntriesAndRestoresWithoutResettingTheAccount() {
        MemoryNetwork network;
        const QByteArray large(9 * 1024 * 1024, 'x');
        network.bodies = {large, large, large};
        AvatarImages images(nullptr, &network);
        const auto epoch = images.epoch();
        int received = 0;
        const auto load = [&] {
            images.requestBytes(QStringLiteral("https://example.test/large"), this, [&](QByteArray bytes) {
                QCOMPARE(bytes.size(), large.size());
                ++received;
            });
        };
        load();
        QTRY_COMPARE(received, 1);
        QCOMPARE(images.cachedBytes(), large.size());
        images.setBackground(true);
        QCOMPARE(images.cachedBytes(), 0);
        load();
        QTRY_COMPARE(received, 2);
        QCOMPARE(images.cachedBytes(), 0);
        images.setBackground(false);
        load();
        QTRY_COMPARE(received, 3);
        QCOMPARE(images.cachedBytes(), large.size());
        QCOMPARE(images.epoch(), epoch);
    }

    void temporaryFailuresAreBoundedAndDoNotCacheErrors() {
        MemoryNetwork network;
        network.statuses = {503, 503, 503, 503, 503};
        network.errors = {QNetworkReply::ServiceUnavailableError,
                          QNetworkReply::ServiceUnavailableError,
                          QNetworkReply::ServiceUnavailableError,
                          QNetworkReply::ServiceUnavailableError,
                          QNetworkReply::ServiceUnavailableError};
        AvatarImages images(nullptr, &network);
        const auto url = QStringLiteral("https://example.test/avatar.png");
        std::optional<QByteArray> failed;
        images.requestBytes(url, this, [&](QByteArray bytes) { failed = std::move(bytes); });
        QTRY_VERIFY_WITH_TIMEOUT(failed.has_value(), 10000);
        QVERIFY(failed->isEmpty());
        QCOMPARE(network.requests.size(), 5);

        const auto original = png(Qt::blue);
        network.bodies.append(original);
        std::optional<QByteArray> recovered;
        images.requestBytes(url, this, [&](QByteArray bytes) { recovered = std::move(bytes); });
        QTRY_VERIFY(recovered.has_value());
        QCOMPARE(*recovered, original);
        QCOMPARE(network.requests.size(), 6);
    }

    void permanentAndCancelledFailuresFinishWithoutRetry_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<int>("error");
        QTest::newRow("forbidden") << 403 << int(QNetworkReply::ContentAccessDenied);
        QTest::newRow("not-found") << 404 << int(QNetworkReply::ContentNotFoundError);
        QTest::newRow("rate-limited") << 429 << int(QNetworkReply::UnknownContentError);
        QTest::newRow("cancelled") << 0 << int(QNetworkReply::OperationCanceledError);
        QTest::newRow("tls-failure") << 0 << int(QNetworkReply::SslHandshakeFailedError);
    }

    void permanentAndCancelledFailuresFinishWithoutRetry() {
        QFETCH(int, status);
        QFETCH(int, error);
        MemoryNetwork network;
        network.statuses.append(status);
        network.errors.append(static_cast<QNetworkReply::NetworkError>(error));
        AvatarImages images(nullptr, &network);
        std::optional<QByteArray> received;
        images.requestBytes(QStringLiteral("https://example.test/avatar.png"), this, [&](QByteArray bytes) {
            received = std::move(bytes);
        });
        QTRY_VERIFY(received.has_value());
        QVERIFY(received->isEmpty());
        QCOMPARE(network.requests.size(), 1);
    }

    void temporaryConnectionFailureRecovers_data() {
        QTest::addColumn<int>("status");
        QTest::newRow("before-headers") << 0;
        QTest::newRow("after-headers") << 200;
    }

    void temporaryConnectionFailureRecovers() {
        QFETCH(int, status);
        MemoryNetwork network;
        const auto original = png(Qt::blue);
        network.bodies = {{}, original};
        network.statuses = {status, 200};
        network.errors = {QNetworkReply::RemoteHostClosedError, QNetworkReply::NoError};
        AvatarImages images(nullptr, &network);
        const auto url = QStringLiteral("https://example.test/avatar.png");
        QList<QByteArray> received;
        images.requestBytes(url, this, [&](QByteArray bytes) { received.append(std::move(bytes)); });
        QSignalSpy failed(network.findChild<QNetworkReply*>(), &QNetworkReply::finished);
        QVERIFY(failed.wait());
        QVERIFY(received.isEmpty());
        QCOMPARE(network.requests.size(), 1);
        images.requestBytes(url, this, [&](QByteArray bytes) { received.append(std::move(bytes)); });
        QCOMPARE(network.requests.size(), 1);
        QTRY_COMPARE(received.size(), 2);
        QCOMPARE(received[0], original);
        QCOMPARE(received[1], original);
        QCOMPARE(network.requests.size(), 2);
    }

    void epochChangeCancelsPendingRetry() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        MemoryNetwork network;
        const auto original = png(Qt::blue);
        network.bodies = {{}, original};
        network.statuses = {503, 200};
        network.errors = {QNetworkReply::ServiceUnavailableError, QNetworkReply::NoError};
        AvatarImages images(&cache, &network);
        const auto url = QStringLiteral("https://example.test/avatar.png");
        std::optional<QByteArray> old;
        images.requestBytes(url, this, [&](QByteArray bytes) { old = std::move(bytes); });
        QSignalSpy failed(network.findChild<QNetworkReply*>(), &QNetworkReply::finished);
        QVERIFY(failed.wait());
        QVERIFY(!old.has_value());
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(cache.activate(QStringLiteral("new"), QByteArray(32, 'k')));
        QTRY_VERIFY(old.has_value());
        QVERIFY(old->isEmpty());
        std::optional<QByteArray> current;
        images.requestBytes(url, this, [&](QByteArray bytes) { current = std::move(bytes); });
        QTRY_VERIFY(current.has_value());
        QCOMPARE(*current, original);
        QTest::qWait(driscord::client_config::kAvatarRetryBackoff.front() + std::chrono::milliseconds(100));
        QCOMPARE(network.requests.size(), 2);
    }

    void deduplicatesByteRequestsAndDisablesPlaintextNetworkCache() {
        MemoryNetwork network;
        const auto image = png(Qt::red);
        network.bodies.append(image);
        AvatarImages images(nullptr, &network);
        const auto url = QStringLiteral("https://example.test/avatar.png");
        QList<QByteArray> received;
        images.requestBytes(url, this, [&](QByteArray bytes) { received.append(std::move(bytes)); });
        images.requestBytes(url, this, [&](QByteArray bytes) { received.append(std::move(bytes)); });
        QVERIFY(received.isEmpty());
        QCOMPARE(network.requests.size(), 1);
        QTRY_COMPARE(received.size(), 2);
        QCOMPARE(received[0], image);
        QCOMPARE(received[1], image);
        QCOMPARE(network.requests.first().attribute(QNetworkRequest::CacheLoadControlAttribute).toInt(),
                 static_cast<int>(QNetworkRequest::AlwaysNetwork));
        QVERIFY(!network.requests.first().attribute(QNetworkRequest::CacheSaveControlAttribute).toBool());
        images.requestBytes(url, this, [&](QByteArray bytes) { received.append(std::move(bytes)); });
        QTRY_COMPARE(received.size(), 3);
        QCOMPARE(network.requests.size(), 1);
    }

    void restartReadsEncryptedOriginalWithoutNetwork() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        const auto name = QStringLiteral("origin/profile/account");
        const QByteArray key(32, 'k');
        QVERIFY(cache.activate(name, key));
        MemoryNetwork network;
        const auto original = png(Qt::blue);
        network.bodies.append(original);
        const auto url = QStringLiteral("https://example.test/avatar.png");
        {
            AvatarImages images(&cache, &network);
            std::optional<QByteArray> received;
            images.requestBytes(url, this, [&](QByteArray bytes) { received = std::move(bytes); });
            QTRY_VERIFY(received.has_value());
            QCOMPARE(*received, original);
            // A read on the serial worker is a barrier after the pending write.
            std::optional<EncryptedCache::ReadResult> persisted;
            cache.read(EncryptedCache::Kind::Avatar, url, this, [&](EncryptedCache::ReadResult value) {
                persisted = std::move(value);
            });
            QTRY_VERIFY(persisted.has_value());
            QCOMPARE(persisted->status, EncryptedCache::Status::Hit);
        }
        AvatarImages restarted(&cache, &network);
        std::optional<QByteArray> received;
        restarted.requestBytes(url, this, [&](QByteArray bytes) { received = std::move(bytes); });
        QTRY_VERIFY(received.has_value());
        QCOMPARE(*received, original);
        QCOMPARE(network.requests.size(), 1);
    }

    void imageProviderDecodesRequestedSizeAndRejectsPreviousEpoch() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        QVERIFY(cache.activate(QStringLiteral("one"), QByteArray(32, 'k')));
        MemoryNetwork network;
        network.bodies.append(png(Qt::red));
        AvatarImages images(&cache, &network);
        AvatarImageProvider provider(&images);
        const auto url = QStringLiteral("https://example.test/avatar.png");
        const auto source = images.source(url);
        const auto id = source.mid(QStringLiteral("image://avatars/").size());
        std::unique_ptr<QQuickImageResponse> response(provider.requestImageResponse(id, QSize(8, 8)));
        QSignalSpy finished(response.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(finished.count(), 1);
        std::unique_ptr<QQuickTextureFactory> texture(response->textureFactory());
        QVERIFY(texture);
        QCOMPARE(texture->image().size(), QSize(8, 4));
        QCOMPARE(texture->image().pixelColor(0, 0), QColor(Qt::red));

        QVERIFY(cache.activate(QStringLiteral("two"), QByteArray(32, 'k')));
        QVERIFY(images.source(url) != source);
        std::unique_ptr<QQuickImageResponse> stale(provider.requestImageResponse(id, QSize(8, 8)));
        QSignalSpy staleFinished(stale.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(staleFinished.count(), 1);
        QVERIFY(!stale->errorString().isEmpty());
        QCOMPARE(network.requests.size(), 1);
    }

    void epochChangeCancelsDownloadsAndQueuedMemoryCallbacks() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        MemoryNetwork network;
        network.bodies = {png(Qt::red), png(Qt::blue)};
        network.delays = {1000, 0};
        AvatarImages images(&cache, &network);
        const auto url = QStringLiteral("https://example.test/avatar.png");
        std::optional<QByteArray> old;
        images.requestBytes(url, this, [&](QByteArray bytes) { old = std::move(bytes); });
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(cache.activate(QStringLiteral("new"), QByteArray(32, 'k')));
        QTRY_VERIFY(old.has_value());
        QVERIFY(old->isEmpty());
        std::optional<QByteArray> current;
        images.requestBytes(url, this, [&](QByteArray bytes) { current = std::move(bytes); });
        QTRY_VERIFY(current.has_value());
        QCOMPARE(*current, png(Qt::blue));
        QCOMPARE(network.requests.size(), 2);

        std::optional<QByteArray> queued;
        images.requestBytes(url, this, [&](QByteArray bytes) { queued = std::move(bytes); });
        QVERIFY(!queued.has_value());
        cache.deactivate();
        QTRY_VERIFY(queued.has_value());
        QVERIFY(queued->isEmpty());
    }

    void invalidSourcesAreAsynchronousAndNeverReachNetwork() {
        MemoryNetwork network;
        AvatarImages images(nullptr, &network);
        bool answered = false;
        images.requestBytes(QStringLiteral("file:///private/avatar.png"), this, [&](QByteArray bytes) {
            answered = true;
            QVERIFY(bytes.isEmpty());
        });
        QVERIFY(!answered);
        QTRY_VERIFY(answered);
        QVERIFY(network.requests.isEmpty());
    }

    void circleAndRoundedShapesCropMaskAndShareByteCache() {
        QImage wide(64, 32, QImage::Format_RGBA8888);
        wide.fill(Qt::blue);
        for (int y = 0; y < 32; ++y) {
            for (int x = 16; x < 48; ++x) wide.setPixelColor(x, y, Qt::red);
        }
        QByteArray widePng;
        {
            QBuffer buffer(&widePng);
            buffer.open(QIODevice::WriteOnly);
            wide.save(&buffer, "PNG");
        }

        MemoryNetwork network;
        network.bodies.append(widePng);
        AvatarImages images(nullptr, &network);
        AvatarImageProvider provider(&images);
        const auto url = QStringLiteral("https://example.test/wide.png");

        const auto circleSrc = images.source(url, QStringLiteral("0"), QStringLiteral("circle"));
        QVERIFY(circleSrc.endsWith(QStringLiteral("/circle")));
        const auto circleId = circleSrc.mid(QStringLiteral("image://avatars/").size());
        std::unique_ptr<QQuickImageResponse> circleResp(provider.requestImageResponse(circleId, QSize(32, 32)));
        QSignalSpy circleFinished(circleResp.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(circleFinished.count(), 1);
        QVERIFY2(circleResp->errorString().isEmpty(), qPrintable(circleResp->errorString()));
        std::unique_ptr<QQuickTextureFactory> circleTex(circleResp->textureFactory());
        QVERIFY(circleTex);
        const QImage circleImg = circleTex->image();
        QCOMPARE(circleImg.size(), QSize(32, 32));
        QCOMPARE(circleImg.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(circleImg.pixelColor(31, 0).alpha(), 0);
        QCOMPARE(circleImg.pixelColor(0, 31).alpha(), 0);
        QCOMPARE(circleImg.pixelColor(31, 31).alpha(), 0);
        QCOMPARE(circleImg.pixelColor(16, 16), QColor(Qt::red));
        bool foundPartialCircleAlpha = false;
        for (int y = 0; y < circleImg.height() && !foundPartialCircleAlpha; ++y) {
            for (int x = 0; x < circleImg.width(); ++x) {
                const int a = circleImg.pixelColor(x, y).alpha();
                if (a > 0 && a < 255) {
                    foundPartialCircleAlpha = true;
                    break;
                }
            }
        }
        QVERIFY(foundPartialCircleAlpha);

        const auto roundedSrc = images.source(url, QStringLiteral("0"), QStringLiteral("rounded:0.3000"));
        QVERIFY(roundedSrc.endsWith(QStringLiteral("/rounded:0.3000")));
        const auto roundedId = roundedSrc.mid(QStringLiteral("image://avatars/").size());
        std::unique_ptr<QQuickImageResponse> roundedResp(provider.requestImageResponse(roundedId, QSize(40, 40)));
        QSignalSpy roundedFinished(roundedResp.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(roundedFinished.count(), 1);
        QVERIFY2(roundedResp->errorString().isEmpty(), qPrintable(roundedResp->errorString()));
        std::unique_ptr<QQuickTextureFactory> roundedTex(roundedResp->textureFactory());
        QVERIFY(roundedTex);
        const QImage roundedImg = roundedTex->image();
        QCOMPARE(roundedImg.size(), QSize(40, 40));
        QCOMPARE(roundedImg.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(roundedImg.pixelColor(39, 0).alpha(), 0);
        QCOMPARE(roundedImg.pixelColor(0, 39).alpha(), 0);
        QCOMPARE(roundedImg.pixelColor(39, 39).alpha(), 0);
        QCOMPARE(roundedImg.pixelColor(20, 0).alpha(), 255);
        QCOMPARE(roundedImg.pixelColor(0, 20).alpha(), 255);
        QCOMPARE(roundedImg.pixelColor(39, 20).alpha(), 255);
        QCOMPARE(roundedImg.pixelColor(20, 39).alpha(), 255);
        QCOMPARE(roundedImg.pixelColor(20, 20), QColor(Qt::red));

        // Zero/invalid requestedSize falls back to source square without failing.
        std::unique_ptr<QQuickImageResponse> unsizedResp(provider.requestImageResponse(circleId, QSize(0, 0)));
        QSignalSpy unsizedFinished(unsizedResp.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(unsizedFinished.count(), 1);
        QVERIFY(unsizedResp->errorString().isEmpty());
        std::unique_ptr<QQuickTextureFactory> unsizedTex(unsizedResp->textureFactory());
        QVERIFY(unsizedTex);
        QCOMPARE(unsizedTex->image().size(), QSize(32, 32));
        QCOMPARE(unsizedTex->image().pixelColor(0, 0).alpha(), 0);
        QCOMPARE(unsizedTex->image().pixelColor(16, 16), QColor(Qt::red));

        // All shape variants share one network download.
        QCOMPARE(network.requests.size(), 1);
    }

    void invalidShapeSpecsAreRejected() {
        MemoryNetwork network;
        network.bodies.append(png(Qt::green));
        AvatarImages images(nullptr, &network);
        AvatarImageProvider provider(&images);
        const auto url = QStringLiteral("https://example.test/avatar.png");
        const auto baseSource = images.source(url, QStringLiteral("0"));
        QCOMPARE(images.source(url, QStringLiteral("0"), QStringLiteral("bogus/shape")), baseSource);
        QCOMPARE(images.source(url, QStringLiteral("0"), QStringLiteral("rounded:0")), baseSource);
        QCOMPARE(images.source(url, QStringLiteral("0"), QStringLiteral("rounded:0.75")), baseSource);

        const auto baseId = baseSource.mid(QStringLiteral("image://avatars/").size());
        const QStringList badSuffixes = {
            QStringLiteral("/"),
            QStringLiteral("/triangle"),
            QStringLiteral("/rounded:0"),
            QStringLiteral("/rounded:-0.2"),
            QStringLiteral("/rounded:0.6"),
            QStringLiteral("/rounded:nan"),
            QStringLiteral("/circle/extra"),
        };
        for (const auto& suffix : badSuffixes) {
            std::unique_ptr<QQuickImageResponse> resp(provider.requestImageResponse(baseId + suffix, QSize(32, 32)));
            QSignalSpy finished(resp.get(), &QQuickImageResponse::finished);
            QTRY_COMPARE(finished.count(), 1);
            QVERIFY2(!resp->errorString().isEmpty(), qPrintable(suffix));
        }
        QVERIFY(network.requests.isEmpty());
    }

    void concurrentRequestsShareDecodedAvatar() {
        QImage source(1024, 1024, QImage::Format_RGB32);
        source.fill(Qt::red);
        QBuffer png;
        QVERIFY(png.open(QIODevice::WriteOnly));
        QVERIFY(source.save(&png, "PNG"));

        MemoryNetwork network;
        network.bodies.append(png.data());
        AvatarImages images(nullptr, &network);
        AvatarImageProvider provider(&images);
        const auto url = QStringLiteral("https://example.test/concurrent.png");
        const auto id = images.source(url, "0", "circle").mid(QStringLiteral("image://avatars/").size());

        QEventLoop loop;
        std::array<std::unique_ptr<QQuickImageResponse>, 10> requests;
        // Observe the decoded image shared with tint consumers. Qt can convert
        // each texture factory's image independently, even on a cache hit.
        QSet<qint64> publishedImages;
        size_t finished = 0;
        QElapsedTimer timer;
        timer.start();
        for (auto& request : requests) {
            request.reset(provider.requestImageResponse(id, QSize(512, 512)));
            connect(request.get(), &QQuickImageResponse::finished, &loop, [&] {
                publishedImages.insert(images.cachedDecodedImage(url).cacheKey());
                if (++finished == requests.size())
                    loop.quit();
            });
        }
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        const auto elapsedUs = timer.nsecsElapsed() / 1000;
        QCOMPARE(finished, requests.size());
        QCOMPARE(network.requests.size(), 1);
        for (const auto& request : requests) {
            QVERIFY(request->errorString().isEmpty());
            std::unique_ptr<QQuickTextureFactory> texture(request->textureFactory());
            QVERIFY(texture);
            const auto image = texture->image();
            QCOMPARE(image.size(), QSize(512, 512));
            QCOMPARE(image.pixelColor(256, 256), QColor(Qt::red));
            QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
        }
        qInfo("avatar burst requests=10 publishedImages=%lld elapsedUs=%lld",
              static_cast<long long>(publishedImages.size()),
              static_cast<long long>(elapsedUs));
        QVERIFY(!publishedImages.contains(0));
        QCOMPARE(publishedImages.size(), 1);
    }

    void concurrentAvatarVariantsKeepTheirOwnSizeAndMask() {
        MemoryNetwork network;
        network.bodies.append(png(Qt::red));
        AvatarImages images(nullptr, &network);
        AvatarImageProvider provider(&images);
        const auto url = QStringLiteral("https://example.test/variants.png");
        const auto prefix = QStringLiteral("image://avatars/").size();
        const auto circle = images.source(url, "0", "circle").mid(prefix);
        const auto plain = images.source(url, "0").mid(prefix);
        std::unique_ptr<QQuickImageResponse> small(provider.requestImageResponse(circle, QSize(32, 32)));
        std::unique_ptr<QQuickImageResponse> large(provider.requestImageResponse(circle, QSize(64, 64)));
        std::unique_ptr<QQuickImageResponse> unmasked(provider.requestImageResponse(plain, QSize(32, 32)));
        QSignalSpy smallFinished(small.get(), &QQuickImageResponse::finished);
        QSignalSpy largeFinished(large.get(), &QQuickImageResponse::finished);
        QSignalSpy unmaskedFinished(unmasked.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(smallFinished.count(), 1);
        QTRY_COMPARE(largeFinished.count(), 1);
        QTRY_COMPARE(unmaskedFinished.count(), 1);
        std::unique_ptr<QQuickTextureFactory> smallTexture(small->textureFactory());
        std::unique_ptr<QQuickTextureFactory> largeTexture(large->textureFactory());
        std::unique_ptr<QQuickTextureFactory> plainTexture(unmasked->textureFactory());
        QVERIFY(smallTexture && largeTexture && plainTexture);
        QCOMPARE(smallTexture->image().size(), QSize(32, 32));
        QCOMPARE(smallTexture->image().pixelColor(0, 0).alpha(), 0);
        QCOMPARE(largeTexture->image().size(), QSize(64, 64));
        QCOMPARE(plainTexture->image().size(), QSize(32, 16));
        QCOMPARE(plainTexture->image().pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(network.requests.size(), 1);
    }

    void cancellingFirstAvatarRequestDoesNotDropOtherConsumers() {
        MemoryNetwork network;
        network.bodies.append(png(Qt::red));
        AvatarImages images(nullptr, &network);
        AvatarImageProvider provider(&images);
        const auto id = images.source("https://example.test/shared.png", "0", "circle")
                            .mid(QStringLiteral("image://avatars/").size());
        std::unique_ptr<QQuickImageResponse> removed(provider.requestImageResponse(id, QSize(32, 32)));
        std::unique_ptr<QQuickImageResponse> cancelled(provider.requestImageResponse(id, QSize(32, 32)));
        std::unique_ptr<QQuickImageResponse> active(provider.requestImageResponse(id, QSize(32, 32)));
        QSignalSpy cancelledFinished(cancelled.get(), &QQuickImageResponse::finished);
        QSignalSpy activeFinished(active.get(), &QQuickImageResponse::finished);
        QCoreApplication::sendPostedEvents(&images, QEvent::MetaCall);
        removed.reset();
        cancelled->cancel();
        QTRY_COMPARE(activeFinished.count(), 1);
        QTRY_COMPARE(cancelledFinished.count(), 1);
        QVERIFY(!cancelled->errorString().isEmpty());
        QVERIFY(active->errorString().isEmpty());
        std::unique_ptr<QQuickTextureFactory> texture(active->textureFactory());
        QVERIFY(texture);
        QCOMPARE(texture->image().pixelColor(16, 16), QColor(Qt::red));
        QCOMPARE(network.requests.size(), 1);
    }

    void accountChangeIsolatesInFlightAvatarConsumers() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        MemoryNetwork network;
        network.bodies = {png(Qt::red), png(Qt::blue)};
        AvatarImages images(&cache, &network);
        AvatarImageProvider provider(&images);
        const auto url = QStringLiteral("https://example.test/epoch.png");
        const auto id = [&] {
            return images.source(url, "0", "circle").mid(QStringLiteral("image://avatars/").size());
        };
        std::unique_ptr<QQuickImageResponse> first(provider.requestImageResponse(id(), QSize(32, 32)));
        std::unique_ptr<QQuickImageResponse> second(provider.requestImageResponse(id(), QSize(32, 32)));
        QSignalSpy firstFinished(first.get(), &QQuickImageResponse::finished);
        QSignalSpy secondFinished(second.get(), &QQuickImageResponse::finished);
        QCoreApplication::sendPostedEvents(&images, QEvent::MetaCall);
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(cache.activate("next-account", QByteArray(32, 'k')));
        std::unique_ptr<QQuickImageResponse> current(provider.requestImageResponse(id(), QSize(32, 32)));
        QSignalSpy currentFinished(current.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(currentFinished.count(), 1);
        QTRY_COMPARE(firstFinished.count(), 1);
        QTRY_COMPARE(secondFinished.count(), 1);
        QVERIFY(!first->errorString().isEmpty());
        QVERIFY(!second->errorString().isEmpty());
        QVERIFY(current->errorString().isEmpty());
        std::unique_ptr<QQuickTextureFactory> texture(current->textureFactory());
        QVERIFY(texture);
        QCOMPARE(texture->image().pixelColor(16, 16), QColor(Qt::blue));
        QCOMPARE(network.requests.size(), 2);
    }

    void decodedCacheHitsAndResetsAcrossAccountEpoch() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        QVERIFY(cache.activate(QStringLiteral("one"), QByteArray(32, 'k')));
        MemoryNetwork network;
        network.bodies.append(png(Qt::red));
        AvatarImages images(&cache, &network);
        AvatarImageProvider provider(&images);
        const auto url = QStringLiteral("https://example.test/cached.png");
        const auto circleSrc = images.source(url, QStringLiteral("0"), QStringLiteral("circle"));
        const auto circleId = circleSrc.mid(QStringLiteral("image://avatars/").size());

        // First request decodes on worker and populates m_decoded + cachedDecodedImage.
        std::unique_ptr<QQuickImageResponse> first(provider.requestImageResponse(circleId, QSize(32, 32)));
        QSignalSpy firstFinished(first.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(firstFinished.count(), 1);
        QVERIFY(first->errorString().isEmpty());
        QTRY_VERIFY(!images.cachedDecodedImage(url).isNull());
        QCOMPARE(network.requests.size(), 1);

        // Second request hits m_decoded directly without re-downloading.
        std::unique_ptr<QQuickImageResponse> second(provider.requestImageResponse(circleId, QSize(32, 32)));
        QSignalSpy secondFinished(second.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(secondFinished.count(), 1);
        QVERIFY(second->errorString().isEmpty());
        std::unique_ptr<QQuickTextureFactory> secondTex(second->textureFactory());
        QVERIFY(secondTex);
        QCOMPARE(secondTex->image().size(), QSize(32, 32));
        QCOMPARE(secondTex->image().pixelColor(16, 16), QColor(Qt::red));
        QCOMPARE(network.requests.size(), 1);

        // Switching account epoch clears m_decoded and rejects any queued hit from the old epoch.
        std::unique_ptr<QQuickImageResponse> stale(provider.requestImageResponse(circleId, QSize(32, 32)));
        QSignalSpy staleFinished(stale.get(), &QQuickImageResponse::finished);
        QVERIFY(cache.activate(QStringLiteral("two"), QByteArray(32, 'm')));
        QVERIFY(images.cachedDecodedImage(url).isNull());
        QTRY_COMPARE(staleFinished.count(), 1);
        QVERIFY(!stale->errorString().isEmpty());
    }
};

int runAvatarTintTests(int argc, char** argv);

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    return test_support::runSuites(
        argc,
        argv,
        {{"tint", runAvatarTintTests}, {"images", test_support::runSuite<TestAvatarImages>}});
}

#include "test_avatar_images.moc"
