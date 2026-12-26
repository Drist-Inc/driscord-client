#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

namespace proxy_versions {
    struct Release {
        QString version;
        QString filename;
        QByteArray archiveSha256;
        QByteArray executableSha256;
    };

    // GitHub release asset digest and the SHA-256 of sing-box inside that archive.
    inline QList<Release> releases() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID) && defined(Q_PROCESSOR_X86_64)
        return {
            {QStringLiteral("1.14.11"),
             QStringLiteral("sing-box-1.14.11-linux-amd64.tar.gz"),
             QByteArrayLiteral("4ee312005becc6cdb9315508f42238d2908eac62cde895d2000aa278ec7feeec"),
             QByteArrayLiteral("3e061edbe5b44c1d6fcaa56858ed68bd3dec500151c2d183f7788dbc130b04a5")},
            {QStringLiteral("1.14.10"),
             QStringLiteral("sing-box-1.14.10-linux-amd64.tar.gz"),
             QByteArrayLiteral("735c69efe07748af75f29ab5cb6c75b233980cc8591cb8439b037e2d1d1d00ef"),
             QByteArrayLiteral("ad30edb02d7341fdadc7ec9d84e4a31206a001c6a6f99347bac3c3d1a18de39a")},
            {QStringLiteral("1.14.9"),
             QStringLiteral("sing-box-1.14.9-linux-amd64.tar.gz"),
             QByteArrayLiteral("24cadd90f6907ea0c5786a7dd61a3bfc1aa6b6fd0c4455fcf8737b57f6018f33"),
             QByteArrayLiteral("82b7f19e7e5b381d317d4396c1e5d7849ac123ba2719ca4feb9cf1a627befc0f")},
        };
#elif defined(Q_OS_WIN) && defined(Q_PROCESSOR_X86_64)
        return {
            {QStringLiteral("1.14.11"),
             QStringLiteral("sing-box-1.14.11-windows-amd64.zip"),
             QByteArrayLiteral("8cccfc8e6c8f1fe5c52095f62140b86c0b507a94b94010db4281b7dec7c27405"),
             QByteArrayLiteral("221a7ecb4e3caa723f77976ed4e085d625f54d776d1425492aeef4a90cb814d6")},
            {QStringLiteral("1.14.10"),
             QStringLiteral("sing-box-1.14.10-windows-amd64.zip"),
             QByteArrayLiteral("d7511909646e200c4e37ca518755d9c111d890eb41db7314e88c92c5f8005a77"),
             QByteArrayLiteral("60b7336156e510111d69ebe58a82d3cef4f96450ee1c4aa65927bd2c4bf4f663")},
            {QStringLiteral("1.14.9"),
             QStringLiteral("sing-box-1.14.9-windows-amd64.zip"),
             QByteArrayLiteral("51fe912f6b357aca1863a747e9e521603c922fdc1557eecbef5f1271186c76f1"),
             QByteArrayLiteral("3b05bed4dcbfcaf2cea3de786486d8bcc0354582b104a31db67c3a7c27ff9b2c")},
        };
#elif defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
        return {
            {QStringLiteral("1.14.11"),
             QStringLiteral("sing-box-1.14.11-darwin-arm64.tar.gz"),
             QByteArrayLiteral("d0a70b99f597a6c8fdda1e74f3d378f534dea04c2ca43517f25717545b33f01a"),
             QByteArrayLiteral("80e165694161a24acdd538dfe456a8036f19fbb4f19d3e62dbc6860a9dd05e6d")},
            {QStringLiteral("1.14.10"),
             QStringLiteral("sing-box-1.14.10-darwin-arm64.tar.gz"),
             QByteArrayLiteral("6a50c4b429911288d4a204d26d17030f113bd2158d0aa4493960baba52740675"),
             QByteArrayLiteral("133114ae2b87a7a6b71f62b098c4b5f6d91c3e12bf57d65b5e8e7db4f898eaed")},
            {QStringLiteral("1.14.9"),
             QStringLiteral("sing-box-1.14.9-darwin-arm64.tar.gz"),
             QByteArrayLiteral("eabde74438348b7e4566515eb76a7b575578fd38578189ecbd98586e50c462b5"),
             QByteArrayLiteral("6024a94629970495a6ccbb610b30ea5a68a0f6bf491143ae4003a2f2ab384c97")},
        };
#else
        return {};
#endif
    }
} // namespace proxy_versions
