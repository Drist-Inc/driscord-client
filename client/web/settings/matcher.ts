type Word = string[];

type Match = { category: number; edits: number; field: number; layout: number };
type QueryGroup = { tokens: Word[]; correctedChunk: Word };
type TokenMatch = { token: Word; match: Match };
type Score = { worst: number; sumClass: number; edits: number; field: number; layouts: number; order: number };

const layoutEnglish = Array.from("qwertyuiop[]asdfghjkl;'zxcvbnm,.");
const layoutRussian = Array.from("йцукенгшщзхъфывапролджэячсмитьбю");
const layoutKeys = new Set(Array.from("[];',."));

function normalized(value: string): string {
    return value.normalize("NFC").toLowerCase().replace(/ё/g, "е").replace(/[‘’ʼ]/g, "'");
}

function isLetterOrNumber(value: string): boolean {
    return /^[\p{L}\p{N}]$/u.test(value);
}

function words(value: string): Word[] {
    const result: Word[] = [];
    let word: Word = [];
    for (const character of Array.from(normalized(value))) {
        if (isLetterOrNumber(character)) word.push(character);
        else if (word.length) {
            result.push(word);
            word = [];
        }
    }
    if (word.length) result.push(word);
    return result;
}

function corrected(word: Word): Word {
    return word.map(character => {
        const english = layoutEnglish.indexOf(character);
        if (english >= 0) return layoutRussian[english];
        const russian = layoutRussian.indexOf(character);
        return russian >= 0 ? layoutEnglish[russian] : character;
    });
}

function queryGroups(query: string): QueryGroup[] {
    const result: QueryGroup[] = [];
    const seen = new Set<string>();
    let chunk: Word = [];
    const flush = () => {
        if (!chunk.length) return;
        const key = chunk.join("");
        if (!seen.has(key)) {
            seen.add(key);
            const tokens: Word[] = [];
            const tokenKeys = new Set<string>();
            for (const token of words(key)) {
                const tokenKey = token.join("");
                if (!tokenKeys.has(tokenKey)) {
                    tokenKeys.add(tokenKey);
                    tokens.push(token);
                }
            }
            const variant = corrected(chunk);
            const correctedChunk = variant.join("") !== key && variant.every(isLetterOrNumber) ? variant : [];
            if (tokens.length || correctedChunk.length) result.push({tokens, correctedChunk});
        }
        chunk = [];
    };
    for (const character of Array.from(normalized(query))) {
        if (isLetterOrNumber(character) || layoutKeys.has(character)) chunk.push(character);
        else flush();
    }
    flush();
    return result;
}

function distance(query: Word, candidate: Word, limit: number): number {
    const m = query.length;
    const n = candidate.length;
    const inf = limit + 1;
    if (n < m - limit) return inf;
    const end = Math.min(n, m + limit);
    const width = 2 * limit + 1;
    const rows = Array.from({length: m + 1}, () => Array<number>(width).fill(inf));
    const get = (i: number, j: number) => {
        if (i < 0 || j < 0 || j > end || Math.abs(i - j) > limit) return inf;
        return rows[i][j - i + limit];
    };
    for (let j = 0; j <= Math.min(end, limit); j++) rows[0][j + limit] = j;

    const positions = new Map<string, number[]>();
    for (let j = 1; j <= end; j++) {
        const character = candidate[j - 1];
        const list = positions.get(character) ?? [];
        list.push(j);
        positions.set(character, list);
    }
    const lastRow = new Map<string, number>();
    for (let i = 1; i <= m; i++) {
        if (i <= limit) rows[i][limit - i] = i;
        for (let j = Math.max(1, i - limit); j <= Math.min(end, i + limit); j++) {
            const previousRow = lastRow.get(candidate[j - 1]) ?? 0;
            const matching = positions.get(query[i - 1]) ?? [];
            let low = 0;
            let high = matching.length;
            while (low < high) {
                const middle = (low + high) >>> 1;
                if (matching[middle] < j) low = middle + 1;
                else high = middle;
            }
            const previousColumn = low ? matching[low - 1] : 0;
            let value = Math.min(
                get(i - 1, j) + 1,
                get(i, j - 1) + 1,
                get(i - 1, j - 1) + (query[i - 1] === candidate[j - 1] ? 0 : 1),
            );
            if (previousRow && previousColumn) {
                value = Math.min(value, get(previousRow - 1, previousColumn - 1)
                    + (i - previousRow - 1) + 1 + (j - previousColumn - 1));
            }
            rows[i][j - i + limit] = Math.min(value, inf);
        }
        lastRow.set(query[i - 1], i);
    }
    let best = inf;
    for (let j = Math.max(1, m - limit); j <= end; j++) best = Math.min(best, get(m, j));
    return best;
}

function compare(query: Word, candidate: Word): Match {
    const length = query.length;
    const limit = length <= 3 ? 0 : length <= 7 ? 1 : 2;
    if (candidate.length < length - limit) return {category: 3, edits: 0, field: 3, layout: 0};
    if (candidate.length === length && candidate.every((character, index) => character === query[index]))
        return {category: 0, edits: 0, field: 0, layout: 0};
    if (candidate.length >= length && query.every((character, index) => candidate[index] === character))
        return {category: 1, edits: 0, field: 0, layout: 0};
    const edits = distance(query, candidate, limit);
    return edits <= limit
        ? {category: 2, edits, field: 0, layout: 0}
        : {category: 3, edits: 0, field: 3, layout: 0};
}

function matchScore(match: Match): number[] {
    return [match.category, match.edits, match.field, match.layout];
}

function compareScore(first: number[], second: number[]): number {
    for (let index = 0; index < first.length; index++) {
        if (first[index] !== second[index]) return first[index] - second[index];
    }
    return 0;
}

function add(target: Score, match: Match): void {
    target.worst = Math.max(target.worst, match.category);
    target.sumClass += match.category;
    target.edits += match.edits;
    target.field += match.field;
    target.layouts += match.layout;
}

function scoreTuple(score: Score): number[] {
    return [score.worst, score.sumClass, score.edits, score.field, score.layouts, score.order];
}

function bestWord(query: Word, correctedOnly: boolean, fields: Word[][], cache: Map<string, Match>): TokenMatch {
    let best: TokenMatch = {token: query, match: {category: 3, edits: 0, field: 0, layout: 0}};
    const variants = [query, corrected(query)];
    for (let layout = correctedOnly ? 1 : 0; layout < 2; layout++) {
        if (!correctedOnly && layout && variants[0].join("") === variants[1].join("")) continue;
        for (let field = 0; field < fields.length; field++) {
            for (const candidate of fields[field]) {
                const variant = correctedOnly ? query : variants[layout];
                const limit = variant.length <= 3 ? 0 : variant.length <= 7 ? 1 : 2;
                if (candidate.length < variant.length - limit) continue;
                const key = variant.join("") + "\0" + candidate.join("");
                let result = cache.get(key);
                if (!result) {
                    result = compare(variant, candidate);
                    cache.set(key, result);
                }
                const current = {...result, field, layout};
                if (compareScore(matchScore(current), matchScore(best.match)) < 0) best = {token: variant, match: current};
            }
        }
    }
    return best;
}

function merge(target: Map<string, Match>, item: TokenMatch): void {
    const key = item.token.join("");
    const existing = target.get(key);
    if (!existing || compareScore(matchScore(item.match), matchScore(existing)) < 0) target.set(key, item.match);
}

function groupScore(matches: Map<string, Match>): Score {
    const result: Score = {worst: 0, sumClass: 0, edits: 0, field: 0, layouts: 0, order: 0};
    for (const match of matches.values()) add(result, match);
    return result;
}

export function rankSettings<T extends {title: string; hint: string; aliases: readonly string[]; path: string}>(
    entries: readonly T[], query: string,
): T[] {
    const groups = queryGroups(query);
    if (!groups.length) return [];
    const cache = new Map<string, Match>();
    const ranked: {entry: T; score: Score}[] = [];
    entries.forEach((entry, order) => {
        const fields = [words(entry.title), entry.aliases.flatMap(words), words(entry.hint)];
        const matchedTokens = new Map<string, Match>();
        let found = true;
        for (const group of groups) {
            const groupTokens = new Map<string, Match>();
            let groupFound = group.tokens.length > 0;
            for (const token of group.tokens) {
                const best = bestWord(token, false, fields, cache);
                if (best.match.category === 3) {
                    groupFound = false;
                    break;
                }
                merge(groupTokens, best);
            }
            if (group.correctedChunk.length) {
                const best = bestWord(group.correctedChunk, true, fields, cache);
                const correctedTokens = new Map<string, Match>();
                if (best.match.category !== 3) merge(correctedTokens, best);
                if (correctedTokens.size && (!groupFound
                    || compareScore(scoreTuple(groupScore(correctedTokens)), scoreTuple(groupScore(groupTokens))) < 0)) {
                    groupTokens.clear();
                    for (const [key, match] of correctedTokens) groupTokens.set(key, match);
                    groupFound = true;
                }
            }
            if (!groupFound) {
                found = false;
                break;
            }
            for (const [token, match] of groupTokens) {
                const existing = matchedTokens.get(token);
                if (!existing || compareScore(matchScore(match), matchScore(existing)) < 0) matchedTokens.set(token, match);
            }
        }
        if (!found) return;
        const score: Score = {worst: 0, sumClass: 0, edits: 0, field: 0, layouts: 0, order};
        for (const match of matchedTokens.values()) add(score, match);
        ranked.push({entry, score});
    });
    ranked.sort((first, second) => compareScore(scoreTuple(first.score), scoreTuple(second.score)));
    return ranked.map(result => result.entry);
}
