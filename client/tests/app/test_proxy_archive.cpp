#include "api/ProxyArchive.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QtTest/QTest>

namespace {
    const QString kTar = "sing-box-1-linux-amd64.tar.gz";
    const QString kZip = "sing-box-1-windows-amd64.zip";
    const QByteArray kHash = QCryptographicHash::hash("engine", QCryptographicHash::Sha256).toHex();

    // Small archives containing LICENSE ("license"), the executable ("engine") and an ignored file.
    const QByteArray kTarData = QByteArray::fromBase64(
        "H4sIAAAAAAACA+3T0QqCMBSA4T1KLzCaOdwDhBdBeNMTrBQZ2ASn4OM3gqAk6EYG4f/dnHEY7GZ/cL6V136Wmeycn2Zp73Wh"
        "9+fTsawupViFigqtnzNazsi8neM+OxiViZ0SCUxhtEN8XmxT526ND43ANoXv/b/WifovFv3nebxO/wk0vnWe/On/s3/X+n5Y"
        "61v87l8v+1fG0H8KtR0tFQAAAAAAAAAAAADA/3sAHzki2wAoAAA=");
    const QByteArray kZipData = QByteArray::fromBase64(
        "UEsDBBQAAAAIAAAAIQAZ9GhXCQAAAAcAAAAgAAAAc2luZy1ib3gtMS13aW5kb3dzLWFtZDY0L0xJQ0VOU0XLyUxOzStOBQBQ"
        "SwMEFAAAAAgAAAAhAI0aqOgIAAAABgAAACUAAABzaW5nLWJveC0xLXdpbmRvd3MtYW1kNjQvc2luZy1ib3guZXhlS81Lz8xL"
        "BQBQSwMEFAAAAAgAAAAhAGPz860GAAAABAAAAB8AAABzaW5nLWJveC0xLXdpbmRvd3MtYW1kNjQvaWdub3JlS0ksSQQAUEsB"
        "AhQDFAAAAAgAAAAhABn0aFcJAAAABwAAACAAAAAAAAAAAAAAAIABAAAAAHNpbmctYm94LTEtd2luZG93cy1hbWQ2NC9MSUNF"
        "TlNFUEsBAhQDFAAAAAgAAAAhAI0aqOgIAAAABgAAACUAAAAAAAAAAAAAAIABRwAAAHNpbmctYm94LTEtd2luZG93cy1hbWQ2"
        "NC9zaW5nLWJveC5leGVQSwECFAMUAAAACAAAACEAY/PzrQYAAAAEAAAAHwAAAAAAAAAAAAAAgAGSAAAAc2luZy1ib3gtMS13"
        "aW5kb3dzLWFtZDY0L2lnbm9yZVBLBQYAAAAAAwADAO4AAADVAAAAAAA=");
    const QByteArray kTarSymlink = QByteArray::fromBase64(
        "H4sIAAAAAAACA+3TwQqCMBjA8T1KL6A5HfoA4SGILj3ByiEjm+EKfPxGENQI6iBe/P8u+/gY7LK/t65Njv2YyKSz7j4m+tKU"
        "ar3bbur9oRaTyIJSqecZxGdQvc1hL/Mqk2KViRnc/U0P4XmxTJ09GeeNwDL57/2/1jP1X0b9F0W4Tv8zMK61jvzp/7N/27p+"
        "mOpb/O5fxf1nVUX/c2j0TVMB/Uf9h/k82Ru/+49mqaQqxCpP07XxJ3019A8AAAAAAAAAAAD84wET669UACgAAA==");
    const QByteArray kTarDuplicate = QByteArray::fromBase64(
        "H4sIAAAAAAACA+3XzwrCIACAcR+lFxhpk/kAsUMQXXoCa2MIy8X+wB4/CYJaQZdh0L7fRZGBFz90nfNVcmrGRCW188OY2EuR"
        "6fV+t80Px1zMQgaZ1vcxmI6BeZqHdbUxUomVFBEMXW/bsL1YptqdS9+VAsvUfe7/sRyp/2zSf5qGz+k/gtJXzpM//b/27yrf"
        "tHMdi+/962n/0hj6j6GwvaUC+v/p/a/U+/0v6T9K/8M1/ALYnicAAAAAAAAAAADAf7gBpSsuiwAoAAA=");

    bool unpack(const QByteArray& data, const QString& filename, const QString& dir, const QByteArray& hash = kHash) {
        QTemporaryFile file;
        if (!file.open() || file.write(data) != data.size() || !file.flush())
            return false;
        const QString path = file.fileName();
        file.close();
        return proxy_archive::extract(path, filename, dir, hash);
    }

    void checkInstalled(const QString& path, const QString& name, const QByteArray& hash) {
        const QDir dir(path);
        QCOMPARE(dir.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot).size(), 2);
        QFile binary(dir.filePath(name));
        QVERIFY(binary.open(QIODevice::ReadOnly));
        QCryptographicHash actual(QCryptographicHash::Sha256);
        QVERIFY(actual.addData(&binary));
        QCOMPARE(actual.result().toHex(), hash);
#ifndef Q_OS_WIN
        const auto mode = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
        QCOMPARE(binary.permissions() & (mode | QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup |
                                         QFile::ReadOther | QFile::WriteOther | QFile::ExeOther),
                 mode);
#endif
        QFile license(dir.filePath("LICENSE"));
        QVERIFY(license.open(QIODevice::ReadOnly));
        QVERIFY(!license.readAll().isEmpty());
    }
} // namespace

class TestProxyArchive final : public QObject {
    Q_OBJECT
private slots:
    void extract_data() {
        QTest::addColumn<QString>("filename");
        QTest::addColumn<QByteArray>("data");
        QTest::newRow("zip") << kZip << kZipData;
        QTest::newRow("tar") << kTar << kTarData;
    }

    void extract() {
        QFETCH(QString, filename);
        QFETCH(QByteArray, data);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(unpack(data, filename, dir.path()));
        const QString binary = filename == kZip ? "sing-box.exe" : "sing-box";
        checkInstalled(dir.path(), binary, kHash);
        QVERIFY(!unpack(data, filename, dir.path()));
        checkInstalled(dir.path(), binary, kHash);
    }

    void reject_data() {
        QTest::addColumn<QString>("filename");
        QTest::addColumn<QByteArray>("data");
        QTest::addColumn<QByteArray>("hash");
        QTest::newRow("wrong binary") << kZip << kZipData << QByteArray(64, '0');
        QTest::newRow("traversal") << kZip << QByteArray(kZipData).replace("ignore", "../bad") << kHash;
        QTest::newRow("backslashes") << kZip << QByteArray(kZipData).replace("ignore", "..\\bad") << kHash;
        QTest::newRow("tar symlink") << kTar << kTarSymlink << kHash;
        QTest::newRow("duplicate binary") << kTar << kTarDuplicate << kHash;
        QTest::newRow("invalid filename") << "../" + kTar << kTarData << kHash;
        QTest::newRow("truncated zip") << kZip << kZipData.chopped(1) << kHash;
        auto corrupt = kTarData;
        corrupt[corrupt.size() - 8] ^= 1;
        QTest::newRow("gzip crc") << kTar << corrupt << kHash;
        corrupt[corrupt.size() - 1] = 0x7f;
        QTest::newRow("oversized gzip") << kTar << corrupt << kHash;
    }

    void reject() {
        QFETCH(QString, filename);
        QFETCH(QByteArray, data);
        QFETCH(QByteArray, hash);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir("out"));
        const QDir out(root.filePath("out"));
        QVERIFY(!unpack(data, filename, out.path(), hash));
        QVERIFY(out.isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot));
        QVERIFY(!QFile::exists(root.filePath("bad")));
    }

    void releases_data() {
        QTest::addColumn<QString>("filename");
        QTest::addColumn<QByteArray>("hash");

        // Require the bundled release. Include older versions when the directory has those archives.
        const auto root = qEnvironmentVariable("DRISCORD_PROXY_ARCHIVE_DIR");
        const auto add = [&](const char* filename, const char* hash) {
            const QString name = QString::fromLatin1(filename);
            if (name.startsWith("sing-box-1.14.11-") || (!root.isEmpty() && QDir(root).exists(name)))
                QTest::newRow(filename) << name << QByteArray(hash);
        };
        add("sing-box-1.14.11-linux-amd64.tar.gz", "3e061edbe5b44c1d6fcaa56858ed68bd3dec500151c2d183f7788dbc130b04a5");
        add("sing-box-1.14.10-linux-amd64.tar.gz", "ad30edb02d7341fdadc7ec9d84e4a31206a001c6a6f99347bac3c3d1a18de39a");
        add("sing-box-1.14.9-linux-amd64.tar.gz", "82b7f19e7e5b381d317d4396c1e5d7849ac123ba2719ca4feb9cf1a627befc0f");
        add("sing-box-1.14.11-windows-amd64.zip", "221a7ecb4e3caa723f77976ed4e085d625f54d776d1425492aeef4a90cb814d6");
        add("sing-box-1.14.10-windows-amd64.zip", "60b7336156e510111d69ebe58a82d3cef4f96450ee1c4aa65927bd2c4bf4f663");
        add("sing-box-1.14.9-windows-amd64.zip", "3b05bed4dcbfcaf2cea3de786486d8bcc0354582b104a31db67c3a7c27ff9b2c");
        add("sing-box-1.14.11-darwin-arm64.tar.gz", "80e165694161a24acdd538dfe456a8036f19fbb4f19d3e62dbc6860a9dd05e6d");
        add("sing-box-1.14.10-darwin-arm64.tar.gz", "133114ae2b87a7a6b71f62b098c4b5f6d91c3e12bf57d65b5e8e7db4f898eaed");
        add("sing-box-1.14.9-darwin-arm64.tar.gz", "6024a94629970495a6ccbb610b30ea5a68a0f6bf491143ae4003a2f2ab384c97");
    }

    void releases() {
        const QString root = qEnvironmentVariable("DRISCORD_PROXY_ARCHIVE_DIR");
        if (root.isEmpty())
            QSKIP("Set DRISCORD_PROXY_ARCHIVE_DIR to check the original sing-box releases");
        QFETCH(QString, filename);
        QFETCH(QByteArray, hash);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(proxy_archive::extract(QDir(root).filePath(filename), filename, dir.path(), hash));
        checkInstalled(dir.path(), filename.endsWith(".zip") ? "sing-box.exe" : "sing-box", hash);
    }
};

QTEST_GUILESS_MAIN(TestProxyArchive)
#include "test_proxy_archive.moc"
