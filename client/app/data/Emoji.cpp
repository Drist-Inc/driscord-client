#include "data/Emoji.h"
#include "utils/log.hpp"
#include <QFile>
#include <QHash>
#include <QSettings>
#include <QVariantMap>
#include <algorithm>
#include <utility>
#include <vector>

namespace {
    constexpr QLatin1StringView kRecentKey("emoji/recent");

    struct Choice {
        QString emoji;
        QString graphic;
        QString name;
        QString group;
    };

    struct Catalog {
        std::vector<Choice> choices;
        QHash<QString, std::size_t> at;
    };

    Catalog load() {
        Catalog catalog;
        QFile file(QStringLiteral(":/emoji/emoji.tsv"));
        if (!file.open(QIODevice::ReadOnly)) {
            LOG_ERROR() << "[emoji] the emoji list is missing";
            return catalog;
        }
        while (!file.atEnd()) {
            auto line = QString::fromUtf8(file.readLine());
            if (line.endsWith(QLatin1Char('\n')))
                line.chop(1);
            // A comment starts with "# "; the keycap rows start with "#" alone.
            if (line.startsWith(QLatin1StringView("# ")))
                continue;
            const auto fields = line.split(QLatin1Char('\t'));
            if (fields.size() < 6 || fields[2] != QLatin1StringView("fully-qualified") ||
                fields[5].contains(QLatin1StringView("skin tone")))
                continue;
            catalog.at.insert(fields[0], catalog.choices.size());
            catalog.choices.push_back({
                .emoji = fields[0],
                .graphic = QStringLiteral("qrc:/emoji/svg/") + fields[1] + QStringLiteral(".svg"),
                .name = fields[5],
                .group = fields[3],
            });
        }
        return catalog;
    }

    const Catalog& catalog() {
        static const Catalog loaded = load();
        return loaded;
    }

    QVariantMap record(const Choice& choice, const QString& group) {
        return {{"emoji", choice.emoji}, {"graphic", choice.graphic}, {"name", choice.name}, {"group", group}};
    }

    QString recentGroup() { return Emoji::tr("Recent"); }

    std::vector<int> loadRecentIndices() {
        const auto& all = catalog();
        std::vector<int> indices;
        indices.reserve(static_cast<std::size_t>(Emoji::kRecent));
        for (const auto& emoji : QSettings().value(kRecentKey).toStringList()) {
            const auto it = all.at.constFind(emoji);
            if (it == all.at.cend())
                continue;
            const int idx = static_cast<int>(it.value());
            if (std::ranges::find(indices, idx) != indices.end())
                continue;
            indices.push_back(idx);
            if (static_cast<int>(indices.size()) >= Emoji::kRecent)
                break;
        }
        return indices;
    }

    const Choice* lookupChoice(int row,
                               bool searching,
                               const std::vector<int>& recentIndices,
                               const std::vector<int>& searchIndices,
                               bool* isRecent = nullptr) {
        if (row < 0)
            return nullptr;

        const auto& all = catalog().choices;
        if (searching) {
            const auto index = static_cast<std::size_t>(row);
            if (index >= searchIndices.size())
                return nullptr;
            if (isRecent)
                *isRecent = false;
            return &all[static_cast<std::size_t>(searchIndices[index])];
        }

        const auto recentCount = static_cast<int>(recentIndices.size());
        if (row < recentCount) {
            if (isRecent)
                *isRecent = true;
            return &all[static_cast<std::size_t>(recentIndices[static_cast<std::size_t>(row)])];
        }

        const auto catalogIndex = static_cast<std::size_t>(row - recentCount);
        if (catalogIndex >= all.size())
            return nullptr;
        if (isRecent)
            *isRecent = false;
        return &all[catalogIndex];
    }
} // namespace

EmojiModel::EmojiModel(QObject* parent)
    : QAbstractListModel(parent) {}

int EmojiModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid())
        return 0;

    ensureLoaded();
    if (m_searching)
        return static_cast<int>(m_searchIndices.size());
    return static_cast<int>(m_recentIndices.size() + catalog().choices.size());
}

QVariant EmojiModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.model() != this || index.column() != 0)
        return {};

    ensureLoaded();
    bool isRecent = false;
    const auto* choice = lookupChoice(index.row(), m_searching, m_recentIndices, m_searchIndices, &isRecent);
    if (!choice)
        return {};

    switch (role) {
        case EmojiRole:
            return choice->emoji;
        case GraphicRole:
            return choice->graphic;
        case NameRole:
            return choice->name;
        case GroupRole:
            return isRecent ? recentGroup() : choice->group;
    }
    return {};
}

QHash<int, QByteArray> EmojiModel::roleNames() const {
    static const QHash<int, QByteArray> roles{
        {EmojiRole, "emoji"},
        {GraphicRole, "graphic"},
        {NameRole, "name"},
        {GroupRole, "group"},
    };
    return roles;
}

QString EmojiModel::query() const { return m_query; }

void EmojiModel::setQuery(const QString& query) {
    if (m_query == query)
        return;

    m_query = query;
    const auto trimmed = query.trimmed();
    const bool nextSearching = !trimmed.isEmpty();

    if (!m_searching && !nextSearching) {
        emit queryChanged();
        return;
    }
    if (m_searching && nextSearching && m_trimmedQuery.compare(trimmed, Qt::CaseInsensitive) == 0) {
        emit queryChanged();
        return;
    }

    ensureLoaded();
    const int previousCount = rowCount();

    if (!nextSearching) {
        beginResetModel();
        m_searching = false;
        m_trimmedQuery.clear();
        m_searchIndices.clear();
        endResetModel();
    } else {
        const auto& all = catalog().choices;
        std::vector<int> nextIndices;
        if (m_searching && trimmed.contains(m_trimmedQuery, Qt::CaseInsensitive)) {
            nextIndices.reserve(m_searchIndices.size());
            for (const int idx : m_searchIndices) {
                if (all[static_cast<std::size_t>(idx)].name.contains(trimmed, Qt::CaseInsensitive))
                    nextIndices.push_back(idx);
            }
        } else {
            nextIndices.reserve(64);
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (all[i].name.contains(trimmed, Qt::CaseInsensitive))
                    nextIndices.push_back(static_cast<int>(i));
            }
        }

        beginResetModel();
        m_searching = true;
        m_trimmedQuery = trimmed;
        m_searchIndices = std::move(nextIndices);
        endResetModel();
    }

    if (rowCount() != previousCount)
        emit countChanged();
    emit queryChanged();
}

int EmojiModel::count() const { return rowCount(); }

QString EmojiModel::firstEmoji() const { return emojiAt(0); }

QString EmojiModel::emojiAt(int index) const {
    ensureLoaded();
    const auto* choice = lookupChoice(index, m_searching, m_recentIndices, m_searchIndices);
    return choice ? choice->emoji : QString{};
}

void EmojiModel::ensureLoaded() const {
    if (m_initialized)
        return;
    m_recentIndices = loadRecentIndices();
    m_initialized = true;
}

void EmojiModel::refreshRecent() {
    if (!m_initialized)
        return;

    const int previousCount = rowCount();
    auto nextRecent = loadRecentIndices();
    if (nextRecent == m_recentIndices)
        return;

    if (m_searching) {
        m_recentIndices = std::move(nextRecent);
        return;
    }

    beginResetModel();
    m_recentIndices = std::move(nextRecent);
    endResetModel();

    if (rowCount() != previousCount)
        emit countChanged();
}

Emoji::Emoji(QObject* parent)
    : QObject(parent)
    , m_model(new EmojiModel(this)) {
    connect(this, &Emoji::recentChanged, m_model, &EmojiModel::refreshRecent);
}

EmojiModel* Emoji::model() const { return m_model; }

QStringList Emoji::recent() const {
    QStringList recent;
    for (const auto& emoji : QSettings().value(kRecentKey).toStringList()) {
        if (catalog().at.contains(emoji) && !recent.contains(emoji) && recent.size() < kRecent)
            recent.append(emoji);
    }
    return recent;
}

QVariantList Emoji::choices() const {
    const auto& all = catalog();
    const auto recent = this->recent();
    QVariantList records;
    records.reserve(recent.size() + static_cast<qsizetype>(all.choices.size()));
    for (const auto& emoji : recent) records.append(record(all.choices[all.at.value(emoji)], recentGroup()));
    for (const auto& choice : all.choices) records.append(record(choice, choice.group));
    return records;
}

QVariantList Emoji::groups() const {
    const auto& all = catalog();
    const auto recent = this->recent();
    QVariantList groups;
    if (!recent.isEmpty()) {
        const auto& newest = all.choices[all.at.value(recent.front())];
        groups.append(QVariantMap{{"name", recentGroup()}, {"first", 0}, {"graphic", newest.graphic}});
    }
    for (std::size_t at = 0; at < all.choices.size(); ++at) {
        const auto& choice = all.choices[at];
        if (at == 0 || all.choices[at - 1].group != choice.group)
            groups.append(QVariantMap{{"name", choice.group},
                                      {"first", recent.size() + static_cast<qsizetype>(at)},
                                      {"graphic", choice.graphic}});
    }
    return groups;
}

QVariantList Emoji::search(const QString& text) const {
    const auto wanted = text.trimmed();
    QVariantList found;
    if (wanted.isEmpty())
        return found;
    for (const auto& choice : catalog().choices) {
        if (choice.name.contains(wanted, Qt::CaseInsensitive))
            found.append(record(choice, choice.group));
    }
    return found;
}

void Emoji::use(const QString& emoji) {
    auto recent = this->recent();
    if (!catalog().at.contains(emoji) || (!recent.isEmpty() && recent.front() == emoji))
        return;
    m_model->ensureLoaded();
    recent.removeAll(emoji);
    recent.prepend(emoji);
    if (recent.size() > kRecent)
        recent.removeLast();
    QSettings().setValue(kRecentKey, recent);
    emit recentChanged();
}
