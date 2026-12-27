#include "data/AvatarImageProvider.h"
#include "support/http_fixture.h"
#include "ui/AvatarTintProvider.h"

#include <QBuffer>
#include <QImage>
#include <QNetworkAccessManager>
#include <QQuickTextureFactory>
#include <QSignalSpy>
#include <QTest>
#include <memory>

using test_support::HttpFixture;
using test_support::HttpResponse;

namespace {

    HttpResponse png(const QColor& color) {
        QImage image(4, 4, QImage::Format_RGB32);
        image.fill(color);
        QByteArray bytes;
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        return {.body = bytes, .contentType = "image/png"};
    }

} // namespace

class TestAvatarTint : public QObject {
    Q_OBJECT

private slots:
    void aNameHasThePaletteColourItAlwaysHad() {
        AvatarTintProvider provider;
        QCOMPARE(provider.colorIndex(QStringLiteral("Bob"), 6), 1);
        QCOMPARE(provider.colorIndex(QStringLiteral("Alice"), 6), 4);
        QCOMPARE(provider.colorIndex(QStringLiteral("Иван"), 6), 1);
        QCOMPARE(provider.colorIndex(QStringLiteral("a😀b"), 6), 4);
        QCOMPARE(provider.colorIndex(QString(), 6), -1);
        QCOMPARE(provider.colorIndex(QStringLiteral("Bob"), 0), -1);
    }

    void missReturnsAnInvalidColour() {
        AvatarTintProvider provider;
        QVERIFY(!provider.colorFor(QStringLiteral("http://nowhere/a.png")).isValid());
        QVERIFY(!provider.colorFor(QString()).isValid());
    }

    void prefetchAveragesTheImage() {
        HttpFixture http;
        http.enqueue(png(Qt::red));
        AvatarTintProvider provider;
        QSignalSpy ready(&provider, &AvatarTintProvider::colorReady);
        const QString url = http.baseUrl() + "/avatars/1.png";

        provider.prefetch(url);
        QTRY_COMPARE(ready.count(), 1);
        QCOMPARE(ready.first().at(0).toString(), url);
        QCOMPARE(provider.colorFor(url), QColor(Qt::red));

        provider.prefetch(url);
        QCOMPARE(ready.count(), 2);
        QCOMPARE(http.requests().size(), 1);
    }

    void stalledFetchTimesOutAndCanBeRetried() {
        HttpFixture http;
        HttpResponse stalled = png(Qt::red);
        stalled.delayMs = 2000;
        http.enqueue(stalled);
        http.enqueue(png(Qt::blue));
        AvatarTintProvider provider(nullptr, nullptr, 100);
        QSignalSpy ready(&provider, &AvatarTintProvider::colorReady);
        const QString url = http.baseUrl() + "/avatars/1.png";

        provider.prefetch(url);
        QTRY_COMPARE(http.requests().size(), 1);
        QTest::qWait(300);
        QCOMPARE(ready.count(), 0);

        provider.prefetch(url);
        QTRY_COMPARE(ready.count(), 1);
        QCOMPARE(http.requests().size(), 2);
        QCOMPARE(provider.colorFor(url), QColor(Qt::blue));
    }

    void prefetchUsesCachedDecodedImageWithoutExtraNetworkOrWorker() {
        HttpFixture http;
        http.enqueue(png(Qt::green));
        QNetworkAccessManager network;
        AvatarImages images(nullptr, &network);
        AvatarImageProvider imageProvider(&images);
        const QString url = http.baseUrl() + QStringLiteral("/avatars/cached.png");
        const QString id = images.source(url, QStringLiteral("0")).mid(QStringLiteral("image://avatars/").size());

        std::unique_ptr<QQuickImageResponse> response(imageProvider.requestImageResponse(id, QSize(16, 16)));
        QSignalSpy finished(response.get(), &QQuickImageResponse::finished);
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(response->errorString().isEmpty());
        QTRY_VERIFY(!images.cachedDecodedImage(url).isNull());
        QCOMPARE(http.requests().size(), 1);

        AvatarTintProvider provider(nullptr, &network, 5000, &images);
        QSignalSpy ready(&provider, &AvatarTintProvider::colorReady);
        provider.prefetch(url);
        QCOMPARE(ready.count(), 1);
        QCOMPARE(ready.first().at(0).toString(), url);
        QCOMPARE(provider.colorFor(url), QColor(Qt::green));
        QCOMPARE(http.requests().size(), 1);
    }
};

int runAvatarTintTests(int argc, char** argv) {
    TestAvatarTint test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_avatar_tint.moc"
