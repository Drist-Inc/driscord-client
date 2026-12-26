#include "SettingsSearchMatcher.h"
#include <QHash>
#include <QSet>
#include <algorithm>
#include <array>
#include <tuple>
#include <vector>

namespace {
    using Word = QList<char32_t>;
    QList<Word> words(QStringView text) {
        const auto chars =
            text.toString().normalized(QString::NormalizationForm_C).toCaseFolded().replace(u'ё', u'е').toUcs4();
        QList<Word> result;
        Word word;
        for (const auto ch : chars) {
            if (QChar::isLetterOrNumber(ch))
                word.append(ch);
            else if (!word.isEmpty()) {
                result.append(word);
                word.clear();
            }
        }
        if (!word.isEmpty())
            result.append(word);
        return result;
    }

    Word corrected(const Word& word) {
        static const auto en = QString::fromUtf8("qwertyuiop[]asdfghjkl;'zxcvbnm,.").toUcs4();
        static const auto ru = QString::fromUtf8("йцукенгшщзхъфывапролджэячсмитьбю").toUcs4();
        Word result = word;
        for (auto& ch : result) {
            auto index = en.indexOf(ch);
            if (index >= 0)
                ch = ru[index];
            else if ((index = ru.indexOf(ch)) >= 0)
                ch = en[index];
        }
        return result;
    }

    int distance(const Word& query, const Word& candidate, int limit) {
        const int m = int(query.size()), n = int(candidate.size()), inf = limit + 1;
        if (n < m - limit)
            return inf;
        const int end = std::min(n, m + limit), width = 2 * limit + 1;
        std::vector<std::vector<int>> rows(m + 1, std::vector<int>(width, inf));
        const auto get = [&](int i, int j) {
            if (i < 0 || j < 0 || j > end || std::abs(i - j) > limit)
                return inf;
            return rows[i][j - i + limit];
        };
        for (int j = 0; j <= std::min(end, limit); ++j) rows[0][j + limit] = j;
        QHash<char32_t, QList<int>> positions;
        for (int j = 1; j <= end; ++j) positions[candidate[j - 1]].append(j);
        QHash<char32_t, int> lastRow;
        for (int i = 1; i <= m; ++i) {
            if (i <= limit)
                rows[i][limit - i] = i;
            const auto matching = positions.value(query[i - 1]);
            for (int j = std::max(1, i - limit); j <= std::min(end, i + limit); ++j) {
                const int previousRow = lastRow.value(candidate[j - 1], 0);
                const auto pos = std::lower_bound(matching.cbegin(), matching.cend(), j);
                const int previousColumn = pos == matching.cbegin() ? 0 : *(pos - 1);
                int value = std::min(
                    {get(i - 1, j) + 1, get(i, j - 1) + 1, get(i - 1, j - 1) + (query[i - 1] != candidate[j - 1])});
                if (previousRow && previousColumn)
                    value = std::min(value,
                                     get(previousRow - 1, previousColumn - 1) + (i - previousRow - 1) + 1 +
                                         (j - previousColumn - 1));
                rows[i][j - i + limit] = std::min(value, inf);
            }
            lastRow[query[i - 1]] = i;
        }
        int best = inf;
        for (int j = std::max(1, m - limit); j <= end; ++j) best = std::min(best, get(m, j));
        return best;
    }

    struct Match {
        int category = 3, edits = 0, field = 0, layout = 0;
        auto score() const { return std::tuple(category, edits, field, layout); }
    };
    Match compare(const Word& query, const Word& candidate) {
        const int m = int(query.size()), limit = m <= 3 ? 0 : m <= 7 ? 1 : 2;
        if (candidate.size() < m - limit)
            return {};
        if (candidate == query)
            return {0, 0, 0, 0};
        if (candidate.size() >= m && std::equal(query.cbegin(), query.cend(), candidate.cbegin()))
            return {1, 0, 0, 0};
        const int edits = distance(query, candidate, limit);
        return edits <= limit ? Match{2, edits, 0, 0} : Match{};
    }
    struct Ranked {
        SettingsSearchHit hit;
        int worst = 0, sumClass = 0, edits = 0, field = 0, layouts = 0, order = 0;
        auto score() const { return std::tuple(worst, sumClass, edits, field, layouts, order); }
    };
    struct QueryGroup {
        QList<Word> tokens;
        Word correctedChunk;
    };
    struct TokenMatch {
        Word token;
        Match match;
    };

    QList<QueryGroup> queryGroups(QStringView query) {
        const auto chars =
            query.toString().normalized(QString::NormalizationForm_C).toCaseFolded().replace(u'ё', u'е').toUcs4();
        const auto keys = QString::fromUtf8("[];',.").toUcs4();
        QList<QueryGroup> groups;
        QList<Word> seenChunks;
        Word chunk;
        const auto flush = [&] {
            if (chunk.isEmpty())
                return;
            if (seenChunks.contains(chunk)) {
                chunk.clear();
                return;
            }
            seenChunks.append(chunk);
            const auto text = QString::fromUcs4(chunk.constData(), chunk.size());
            QueryGroup group;
            for (const auto& token : words(text))
                if (!group.tokens.contains(token))
                    group.tokens.append(token);
            const auto variant = corrected(chunk);
            if (variant != chunk &&
                std::all_of(variant.cbegin(), variant.cend(), [](char32_t ch) { return QChar::isLetterOrNumber(ch); }))
                group.correctedChunk = variant;
            if (!group.tokens.isEmpty() || !group.correctedChunk.isEmpty())
                groups.append(group);
            chunk.clear();
        };
        for (const auto ch : chars) {
            if (QChar::isLetterOrNumber(ch) || keys.contains(ch))
                chunk.append(ch);
            else
                flush();
        }
        flush();
        return groups;
    }
} // namespace

QList<SettingsSearchHit> matchSettings(QStringView query, std::span<const SettingsSearchDocument> documents) {
    const auto groups = queryGroups(query);
    if (groups.isEmpty())
        return {};
    QHash<QString, std::pair<int, int>> cache;
    QList<Ranked> ranked;
    for (const auto& document : documents) {
        std::array<QList<Word>, 3> fields;
        const std::array sources{document.titles, document.aliases, document.hints};
        for (int field = 0; field < 3; ++field)
            for (const auto& text : sources[field]) fields[field].append(words(text));
        Ranked result{{document.key, false, false}, 0, 0, 0, 0, 0, document.order};
        bool found = true;
        const auto matchWord = [&](const Word& token, bool correctedOnly) {
            TokenMatch best;
            const std::array variants{token, corrected(token)};
            for (int layout = correctedOnly ? 1 : 0; layout < 2; ++layout) {
                if (!correctedOnly && layout && variants[0] == variants[1])
                    continue;
                for (int field = 0; field < 3; ++field) {
                    for (const auto& candidate : fields[field]) {
                        // compare() rejects this necessary length bound too. Check it before
                        // allocating/hashing the full query in a cache key for every candidate.
                        const auto limit = token.size() <= 3 ? 0 : token.size() <= 7 ? 1 : 2;
                        if (candidate.size() < token.size() - limit)
                            continue;
                        const auto& variant = correctedOnly ? token : variants[layout];
                        const auto key = QString::fromUcs4(variant.constData(), variant.size()) + QChar(0) +
                                         QString::fromUcs4(candidate.constData(), candidate.size());
                        auto it = cache.constFind(key);
                        if (it == cache.cend()) {
                            const auto value = compare(variant, candidate);
                            it = cache.insert(key, {value.category, value.edits});
                        }
                        const Match current{it->first, it->second, field, layout};
                        if (current.score() < best.match.score())
                            best = {variant, current};
                    }
                }
            }
            return best;
        };
        const auto add = [](Ranked& target, const Match& best) {
            target.worst = std::max(target.worst, best.category);
            target.sumClass += best.category;
            target.edits += best.edits;
            target.field += best.field;
            target.layouts += best.layout;
        };
        const auto merge = [](QHash<QString, Match>& matches, const TokenMatch& tokenMatch) {
            const auto key = QString::fromUcs4(tokenMatch.token.constData(), tokenMatch.token.size());
            const auto it = matches.constFind(key);
            if (it == matches.cend() || tokenMatch.match.score() < it->score())
                matches.insert(key, tokenMatch.match);
        };
        const auto groupScore = [&](const QHash<QString, Match>& matches) {
            Ranked score{{}, 0, 0, 0, 0, 0, 0};
            for (const auto& match : matches) add(score, match);
            return score.score();
        };
        QHash<QString, Match> matchedTokens;
        for (const auto& group : groups) {
            QHash<QString, Match> groupTokens;
            bool groupFound = !group.tokens.isEmpty();
            for (const auto& token : group.tokens) {
                const auto best = matchWord(token, false);
                if (best.match.category == 3) {
                    groupFound = false;
                    break;
                }
                merge(groupTokens, best);
            }
            if (!group.correctedChunk.isEmpty()) {
                const auto best = matchWord(group.correctedChunk, true);
                QHash<QString, Match> correctedTokens;
                if (best.match.category != 3) {
                    merge(correctedTokens, best);
                }
                if (!correctedTokens.isEmpty() &&
                    (!groupFound || groupScore(correctedTokens) < groupScore(groupTokens))) {
                    groupTokens = correctedTokens;
                    groupFound = true;
                }
            }
            if (!groupFound) {
                found = false;
                break;
            }
            for (auto it = groupTokens.cbegin(); it != groupTokens.cend(); ++it) {
                const auto existing = matchedTokens.constFind(it.key());
                if (existing == matchedTokens.cend() || it->score() < existing->score())
                    matchedTokens.insert(it.key(), it.value());
            }
        }
        if (found) {
            for (const auto& match : matchedTokens) add(result, match);
            result.hit.fuzzy = result.worst == 2;
            result.hit.layoutCorrected = result.layouts > 0;
            ranked.append(result);
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.score() < b.score(); });
    QList<SettingsSearchHit> hits;
    QSet<QString> seen;
    for (const auto& result : ranked)
        if (!seen.contains(result.hit.key)) {
            seen.insert(result.hit.key);
            hits.append(result.hit);
        }
    return hits;
}
