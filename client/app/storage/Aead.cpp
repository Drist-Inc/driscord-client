#include "storage/Aead.h"
#include <algorithm>
#include <memory>
#include <openssl/aead.h>
#include <openssl/rand.h>
namespace driscord::aead {
    namespace {
        using Cipher = std::unique_ptr<EVP_AEAD_CTX, decltype(&EVP_AEAD_CTX_free)>;

        Cipher cipher(const QByteArray& key) {
            return Cipher(EVP_AEAD_CTX_new(EVP_aead_aes_256_gcm(),
                                           reinterpret_cast<const uint8_t*>(key.constData()),
                                           key.size(),
                                           kTagBytes),
                          EVP_AEAD_CTX_free);
        }

    } // namespace
    QByteArray seal(const QByteArray& key, const QByteArray& aad, const QByteArray& bytes, QByteArrayView header) {
        auto context = cipher(key);
        if (!context)
            return {};

        QByteArray envelope(header.size() + kNonceBytes + bytes.size() + kTagBytes, Qt::Uninitialized);
        std::copy(header.begin(), header.end(), envelope.begin());
        auto* nonce = reinterpret_cast<uint8_t*>(envelope.data() + header.size());
        if (RAND_bytes(nonce, kNonceBytes) != 1)
            return {};

        size_t written = 0;
        if (EVP_AEAD_CTX_seal(context.get(),
                              reinterpret_cast<uint8_t*>(envelope.data() + header.size() + kNonceBytes),
                              &written,
                              bytes.size() + kTagBytes,
                              nonce,
                              kNonceBytes,
                              reinterpret_cast<const uint8_t*>(bytes.constData()),
                              bytes.size(),
                              reinterpret_cast<const uint8_t*>(aad.constData()),
                              aad.size()) != 1)
            return {};
        envelope.resize(header.size() + kNonceBytes + static_cast<qsizetype>(written));
        return envelope;
    }

    std::optional<QByteArray>
    open(const QByteArray& key, const QByteArray& aad, const QByteArray& envelope, QByteArrayView header) {
        if (envelope.size() < header.size() + kNonceBytes + kTagBytes || !QByteArrayView(envelope).startsWith(header))
            return {};
        auto context = cipher(key);
        if (!context)
            return {};

        QByteArray plain(envelope.size() - header.size() - kNonceBytes - kTagBytes, Qt::Uninitialized);
        size_t written = 0;
        const auto* data = reinterpret_cast<const uint8_t*>(envelope.constData());
        if (EVP_AEAD_CTX_open(context.get(),
                              reinterpret_cast<uint8_t*>(plain.data()),
                              &written,
                              plain.size(),
                              data + header.size(),
                              kNonceBytes,
                              data + header.size() + kNonceBytes,
                              envelope.size() - header.size() - kNonceBytes,
                              reinterpret_cast<const uint8_t*>(aad.constData()),
                              aad.size()) != 1)
            return {};
        plain.resize(static_cast<qsizetype>(written));
        return plain;
    }

} // namespace driscord::aead
