#include "storage/SecretStore.h"

#ifdef Q_OS_ANDROID
#include <QJniArray>
#include <QSettings>
#else
#include <native_keychain/keychain.hpp>
#endif

namespace {
#ifdef Q_OS_ANDROID
    // Android v1 uses app-specific settings and a Java Keystore alias.
    class NativeBackend final : public SecretBackend {
    public:
        void write(const QString&, const QByteArray&, Done done) override { done(false, {}); }

        static constexpr auto legacyStore = "org/driscord/client/LegacySession";

        void read(const QString& key, ReadDone done) override {
            const QSettings settings("Driscord");
            const auto data = settings.value(key + "/data");
            if (settings.status() != QSettings::NoError)
                return done({.status = Status::Unavailable});
            if (!data.isValid())
                return done({.status = Status::Missing});
            auto bytes = QJniObject::callStaticMethod<QByteArray>(legacyStore, "read", key, data.toByteArray());
            if (bytes.isEmpty())
                return done({.status = Status::Unavailable});
            done({.status = Status::Found, .bytes = std::move(bytes)});
        }

        void remove(const QString& key, Done done) override {
            QSettings settings("Driscord");
            if (settings.contains(key + "/data") && !QJniObject::callStaticMethod<jboolean>(legacyStore, "remove", key))
                return done(false, {});
            settings.remove(key + "/data");
            settings.remove(key + "/type");
            settings.sync();
            done(settings.status() == QSettings::NoError, {});
        }
    };
#else
    QByteArray copyBytes(const native_keychain::SecureBytes& bytes) {
        return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
    }

    class NativeBackend final : public SecretBackend {
    public:
        void read(const QString& key, ReadDone done) override {
            const auto result = backend_->read(key.toStdString());
            switch (result.status) {
                case native_keychain::Status::Found:
                    return done({.status = Status::Found, .bytes = copyBytes(result.bytes)});
                case native_keychain::Status::Missing:
                    return done({.status = Status::Missing});
                case native_keychain::Status::Unavailable:
                    return done({.status = Status::Unavailable});
            }
            done({.status = Status::Unavailable});
        }

        void write(const QString& key, const QByteArray& bytes, Done done) override {
#ifdef Q_OS_WIN
            // Windows reads v1 credentials only. The worker stores v2 keys via DPAPI.
            Q_UNUSED(key)
            Q_UNUSED(bytes)
            done(false, {});
#else
            done(backend_->write(key.toStdString(), std::as_bytes(std::span(bytes))).has_value(), {});
#endif
        }

        void remove(const QString& key, Done done) override {
            done(backend_->remove(key.toStdString()).has_value(), {});
        }

    private:
        std::unique_ptr<native_keychain::Backend> backend_ = native_keychain::create_native_backend({
            .service = "Driscord",
            .kwallet_legacy_fallback = true,
            .kwallet_skip_suffix = "/master-key",
        });
    };
#endif
} // namespace

#ifdef Q_OS_WIN
QByteArray SecretBackend::dpapi(QByteArray data, bool protect) {
    const auto bytes = std::as_bytes(std::span(data));
    const auto result = protect ? native_keychain::dpapi_protect(bytes) : native_keychain::dpapi_unprotect(bytes);
    if (protect)
        native_keychain::secure_zero(data.data(), bytes.size());
    return result ? copyBytes(*result) : QByteArray{};
}
#endif

std::unique_ptr<SecretBackend> SecretBackend::native() { return std::make_unique<NativeBackend>(); }
