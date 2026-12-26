#include "media/CaptureTargets.h"
#include "media/ThumbnailProvider.h"
#include "utils/log.hpp"
#include "utils/match.hpp"
#include <QDebug>
#include <QHash>
#include <QImage>
#include <QSet>

namespace {
    namespace media = driscord::media;

    bool sameSelection(const media::CaptureSelection& a, const media::CaptureSelection& b) {
        return a.kind == b.kind && a.id == b.id;
    }

    bool isPortal(const media::DesktopCaptureTarget& target) {
        switch (target.selection.kind) {
            case media::DesktopCaptureKind::Screen:
            case media::DesktopCaptureKind::Window:
                return false;
            case media::DesktopCaptureKind::Portal:
                return true;
        }
        LOG_ERROR() << "[share] unknown capture kind" << static_cast<int>(target.selection.kind);
        return false;
    }

    QString thumbnailKey(const media::CaptureSelection& selection) {
        return QStringLiteral("%1:%2").arg(static_cast<int>(selection.kind)).arg(selection.id);
    }

    QString audioName(const AudioCaptureTarget& target) {
        const auto name = QString::fromStdString(target.name);
        switch (target.scope) {
            case AudioCaptureScope::Everything:
                return CaptureTargets::tr("All applications");
            case AudioCaptureScope::Device:
                return CaptureTargets::tr("All applications on %1").arg(name);
            case AudioCaptureScope::Process:
            case AudioCaptureScope::Application:
                return name;
            case AudioCaptureScope::EchoReference:
                break;
        }
        LOG_ERROR() << "[share] unknown audio capture scope" << static_cast<int>(target.scope);
        return name;
    }

    QString shareAudioName(media::ShareAudio audio) {
        switch (audio) {
            case media::ShareAudio::Source:
                return CaptureTargets::tr("Shared window or screen");
            case media::ShareAudio::Off:
                return CaptureTargets::tr("No sound");
            case media::ShareAudio::Target:
                return {};
        }
        LOG_ERROR() << "[share] unknown share audio" << static_cast<int>(audio);
        return {};
    }

    using TargetVariant = std::variant<media::DesktopCaptureTarget, AudioCaptureTarget, media::ShareAudio>;

    QString targetIdentity(const TargetVariant& target) {
        return utils::Match(
            target,
            [](const media::DesktopCaptureTarget& desktop) {
                return QStringLiteral("d:%1:%2")
                    .arg(static_cast<int>(desktop.selection.kind))
                    .arg(desktop.selection.id);
            },
            [](const AudioCaptureTarget& audio) {
                return QStringLiteral("a:%1:%2")
                    .arg(static_cast<int>(audio.scope))
                    .arg(QString::fromStdString(audio.id));
            },
            [](media::ShareAudio audio) { return QStringLiteral("s:%1").arg(static_cast<int>(audio)); });
    }

    QString targetName(const TargetVariant& target) {
        return utils::Match(
            target,
            [](const media::DesktopCaptureTarget& desktop) {
                return isPortal(desktop) ? CaptureTargets::tr("Screen or window")
                                         : QString::fromStdString(desktop.title);
            },
            [](const AudioCaptureTarget& audio) { return audioName(audio); },
            [](media::ShareAudio audio) { return shareAudioName(audio); });
    }
} // namespace

CaptureTargets::CaptureTargets(QObject* parent)
    : QAbstractListModel(parent)
    , m_thumbnails(std::make_shared<ThumbnailStore>()) {}

CaptureTargets::~CaptureTargets() = default;

void CaptureTargets::retranslate() {
    if (!m_rows.isEmpty())
        emit dataChanged(index(0), index(m_rows.size() - 1), {NameRole});
}

std::shared_ptr<const ThumbnailStore> CaptureTargets::thumbnails() const { return m_thumbnails; }

int CaptureTargets::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

QVariant CaptureTargets::data(const QModelIndex& index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid | CheckIndexOption::ParentIsInvalid))
        return {};
    const auto& row = m_rows.at(index.row());
    switch (static_cast<Role>(role)) {
        case TargetIdRole:
            return utils::Match(
                row.target,
                [](const media::DesktopCaptureTarget& target) { return QString::number(target.selection.id); },
                [](const AudioCaptureTarget& target) { return QString::fromStdString(target.id); },
                [](media::ShareAudio) { return QString(); });
        case NameRole:
            return targetName(row.target);
        case ThumbnailRole:
            return row.thumbnail;
        case PortalRole:
            return portal(row.target);
    }
    return {};
}

QHash<int, QByteArray> CaptureTargets::roleNames() const {
    return {
        {TargetIdRole, "targetId"},
        {NameRole, "name"},
        {ThumbnailRole, "thumbnail"},
        {PortalRole, "portal"},
    };
}

bool CaptureTargets::portal(const Target& target) {
    const auto* desktop = std::get_if<media::DesktopCaptureTarget>(&target);
    return desktop && isPortal(*desktop);
}

int CaptureTargets::count() const { return static_cast<int>(m_rows.size()); }

int CaptureTargets::preselected() const { return m_rows.size() == 1 && portal(m_rows.front().target) ? 0 : -1; }

std::optional<media::CaptureSelection> CaptureTargets::selection(int row) const {
    if (row < 0 || row >= m_rows.size())
        return std::nullopt;
    if (const auto* desktop = std::get_if<media::DesktopCaptureTarget>(&m_rows.at(row).target))
        return desktop->selection;
    return std::nullopt;
}

std::pair<media::ShareAudio, AudioCaptureTarget> CaptureTargets::audio(int row) const {
    using Choice = std::pair<media::ShareAudio, AudioCaptureTarget>;
    if (row < 0 || row >= m_rows.size())
        return {media::ShareAudio::Off, {}};
    return utils::Match(
        m_rows.at(row).target,
        [](const media::DesktopCaptureTarget&) { return Choice{media::ShareAudio::Off, {}}; },
        [](const AudioCaptureTarget& target) { return Choice{media::ShareAudio::Target, target}; },
        [](media::ShareAudio audio) { return Choice{audio, {}}; });
}

void CaptureTargets::showVideo(const std::vector<media::DesktopCaptureTarget>& targets) {
    QList<Row> rows;
    rows.reserve(static_cast<qsizetype>(targets.size()));
    for (const auto& target : targets) rows.append(Row{.target = target, .thumbnail = {}});
    show(std::move(rows));
}

void CaptureTargets::showAudio(const std::vector<AudioCaptureTarget>& targets) {
    QList<Row> rows{Row{.target = media::ShareAudio::Source, .thumbnail = {}},
                    Row{.target = media::ShareAudio::Off, .thumbnail = {}}};
    for (const auto& target : targets) rows.append(Row{.target = target, .thumbnail = {}});
    show(std::move(rows));
}

void CaptureTargets::show(QList<Row> rows) {
    QHash<QString, QString> existingThumbnails;
    QHash<QString, QString> existingThumbKeys;
    for (const auto& existing : std::as_const(m_rows)) {
        if (existing.thumbnail.isEmpty())
            continue;
        const auto id = targetIdentity(existing.target);
        existingThumbnails.insert(id, existing.thumbnail);
        if (const auto* desktop = std::get_if<media::DesktopCaptureTarget>(&existing.target))
            existingThumbKeys.insert(id, thumbnailKey(desktop->selection));
    }

    QList<QString> nextIds;
    QSet<QString> nextIdSet;
    nextIds.reserve(rows.size());
    nextIdSet.reserve(rows.size());
    for (auto& row : rows) {
        const auto id = targetIdentity(row.target);
        if (row.thumbnail.isEmpty()) {
            const auto found = existingThumbnails.constFind(id);
            if (found != existingThumbnails.cend())
                row.thumbnail = found.value();
        }
        nextIds.append(id);
        nextIdSet.insert(id);
    }

    bool anyThumbnailDeparted = false;
    for (auto it = existingThumbKeys.cbegin(); it != existingThumbKeys.cend(); ++it) {
        if (!nextIdSet.contains(it.key())) {
            anyThumbnailDeparted = true;
            break;
        }
    }
    if (anyThumbnailDeparted) {
        QList<std::pair<QString, QImage>> kept;
        for (auto it = existingThumbKeys.cbegin(); it != existingThumbKeys.cend(); ++it) {
            if (!nextIdSet.contains(it.key()))
                continue;
            QImage image = m_thumbnails->image(it.value());
            if (!image.isNull())
                kept.append({it.value(), std::move(image)});
        }
        m_thumbnails->clear();
        for (auto& [key, image] : kept) m_thumbnails->store(key, std::move(image));
    }

    for (qsizetype row = m_rows.size() - 1; row >= 0;) {
        if (nextIdSet.contains(targetIdentity(m_rows.at(row).target))) {
            --row;
            continue;
        }
        qsizetype first = row;
        while (first > 0 && !nextIdSet.contains(targetIdentity(m_rows.at(first - 1).target))) --first;
        beginRemoveRows({}, static_cast<int>(first), static_cast<int>(row));
        m_rows.erase(m_rows.begin() + first, m_rows.begin() + row + 1);
        endRemoveRows();
        row = first - 1;
    }

    for (qsizetype i = 0; i < rows.size();) {
        const auto& id = nextIds.at(i);
        qsizetype from = -1;
        for (qsizetype r = i; r < m_rows.size(); ++r) {
            if (targetIdentity(m_rows.at(r).target) == id) {
                from = r;
                break;
            }
        }
        if (from < 0) {
            qsizetype end = i;
            while (end + 1 < rows.size()) {
                bool exists = false;
                for (qsizetype r = i; r < m_rows.size(); ++r) {
                    if (targetIdentity(m_rows.at(r).target) == nextIds.at(end + 1)) {
                        exists = true;
                        break;
                    }
                }
                if (exists)
                    break;
                ++end;
            }
            beginInsertRows({}, static_cast<int>(i), static_cast<int>(end));
            if (i == m_rows.size()) {
                m_rows.reserve(m_rows.size() + (end - i + 1));
                for (qsizetype k = i; k <= end; ++k) m_rows.append(std::move(rows[k]));
            } else if (end == i) {
                m_rows.insert(i, std::move(rows[i]));
            } else {
                QList<Row> updated;
                updated.reserve(m_rows.size() + (end - i + 1));
                for (qsizetype k = 0; k < i; ++k) updated.append(std::move(m_rows[k]));
                for (qsizetype k = i; k <= end; ++k) updated.append(std::move(rows[k]));
                for (qsizetype k = i; k < m_rows.size(); ++k) updated.append(std::move(m_rows[k]));
                m_rows = std::move(updated);
            }
            endInsertRows();
            i = end + 1;
            continue;
        }
        if (from != i) {
            beginMoveRows({}, static_cast<int>(from), static_cast<int>(from), {}, static_cast<int>(i));
            m_rows.move(from, i);
            endMoveRows();
        }
        QList<int> changedRoles;
        if (targetName(m_rows.at(i).target) != targetName(rows.at(i).target))
            changedRoles.append(NameRole);
        if (m_rows.at(i).thumbnail != rows.at(i).thumbnail)
            changedRoles.append(ThumbnailRole);
        m_rows[i] = std::move(rows[i]);
        if (!changedRoles.isEmpty())
            emit dataChanged(index(static_cast<int>(i)), index(static_cast<int>(i)), changedRoles);
        ++i;
    }

    if (m_rows.size() > rows.size()) {
        beginRemoveRows({}, static_cast<int>(rows.size()), static_cast<int>(m_rows.size() - 1));
        m_rows.erase(m_rows.begin() + rows.size(), m_rows.end());
        endRemoveRows();
    }

    emit listed();
}

bool CaptureTargets::setThumbnail(const media::CaptureSelection& selection,
                                  const media::DesktopCaptureThumbnail& thumbnail) {
    if (thumbnail.rgba.empty() || thumbnail.width <= 0 || thumbnail.height <= 0)
        return false;
    if (thumbnail.rgba.size() < static_cast<size_t>(thumbnail.width) * static_cast<size_t>(thumbnail.height) * 4) {
        qWarning() << "[share] a thumbnail smaller than its size";
        return false;
    }
    for (qsizetype row = 0; row < m_rows.size(); ++row) {
        auto& shown = m_rows[row];
        const auto* desktop = std::get_if<media::DesktopCaptureTarget>(&shown.target);
        if (!desktop || !sameSelection(desktop->selection, selection))
            continue;
        const auto key = thumbnailKey(selection);
        const QImage image(thumbnail.rgba.data(), thumbnail.width, thumbnail.height, QImage::Format_RGBA8888);
        m_thumbnails->store(key, image.copy());
        const auto url = QStringLiteral("image://%1/%2").arg(QLatin1StringView(kThumbnailProvider), key);
        if (shown.thumbnail != url) {
            shown.thumbnail = url;
            const auto changed = index(static_cast<int>(row));
            emit dataChanged(changed, changed, {ThumbnailRole});
        }
        return true;
    }
    return false;
}
