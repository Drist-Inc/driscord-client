#pragma once
#include "api/spaces/scene/scene.hpp"
#include <QByteArray>
#include <QString>
#include <array>
#include <expected>

namespace spaces_documents {
    using Scenes = std::array<driscord::spaces::Scene, 3>;
    QByteArray encode(const Scenes& scenes);
    std::expected<Scenes, QString> decode(const QByteArray& bytes);
    std::expected<void, QString> save(const QString& path, const QByteArray& bytes);
    std::expected<Scenes, QString> load(const QString& path);
} // namespace spaces_documents
