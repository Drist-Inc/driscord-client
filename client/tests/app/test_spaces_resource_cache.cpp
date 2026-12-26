#include "spaces/SpacesResourceCache.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QStandardPaths>
#include <QTest>
#include <QUrl>

using namespace driscord::spaces;
class SpacesResourceCacheTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("catalog-cache-test");
    }
    void verifiesColdWarmAndCorruptCache() {
        QImage image(16, 20, QImage::Format_ARGB32);
        image.fill(Qt::green);
        QByteArray bytes;
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&buffer, "PNG"));
        const ResourceImage metadata{QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString(),
                                     static_cast<std::size_t>(bytes.size())};
        SpacesResourceCache cache;
        std::optional<std::expected<ResourceFiles, std::string>> result;
        cache.store({{metadata, bytes.toStdString()}}, [&](auto value) { result = std::move(value); });
        QTRY_VERIFY(result.has_value());
        QVERIFY(result->has_value());
        QCOMPARE(result->value().size(), 1u);
        const auto fileName = QUrl(QString::fromStdString(result->value().at(metadata.hash))).toLocalFile();
        QVERIFY(QFile::exists(fileName));
        result.reset();
        cache.inspect({metadata}, [&](auto value) { result = std::move(value); });
        QTRY_VERIFY(result.has_value());
        QVERIFY(result->has_value());
        QCOMPARE(result->value().size(), 1u);
        QFile corrupt(fileName);
        const auto originalModified = QFileInfo(fileName).lastModified();
        QVERIFY(corrupt.open(QIODevice::WriteOnly));
        QCOMPARE(corrupt.write(QByteArray(bytes.size(), 'x')), bytes.size());
        QVERIFY(corrupt.flush());
        QVERIFY(corrupt.setFileTime(originalModified, QFileDevice::FileModificationTime));
        corrupt.close();
        QCOMPARE(QFileInfo(fileName).lastModified(), originalModified);
        result.reset();
        cache.inspect({metadata}, [&](auto value) { result = std::move(value); });
        QTRY_VERIFY(result.has_value());
        QVERIFY(result->has_value());
        QVERIFY(result->value().empty());
        QVERIFY(!QFile::exists(fileName));
        result.reset();
        cache.store({{metadata, bytes.toStdString() + "corrupt"}}, [&](auto value) { result = std::move(value); });
        QTRY_VERIFY(result.has_value());
        QVERIFY(!result->has_value());
        QVERIFY(!QFile::exists(fileName));
    }
};
QTEST_GUILESS_MAIN(SpacesResourceCacheTest)
#include "test_spaces_resource_cache.moc"
