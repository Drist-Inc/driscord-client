#pragma once
#include <QByteArray>
#include <optional>
namespace driscord::aead {
    inline constexpr qsizetype kNonceBytes = 12;
    inline constexpr qsizetype kTagBytes = 16;
    QByteArray seal(const QByteArray& key, const QByteArray& aad, const QByteArray& bytes, QByteArrayView header = {});
    std::optional<QByteArray>
    open(const QByteArray& key, const QByteArray& aad, const QByteArray& envelope, QByteArrayView header = {});
} // namespace driscord::aead
