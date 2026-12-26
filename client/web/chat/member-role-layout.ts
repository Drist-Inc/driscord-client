// ServerMemberDialog.qml keeps the add button and the overflow count in the second row.
export function visibleRoleCount(
    width: number,
    badges: readonly number[],
    moreWidth: (hidden: number) => number,
    canAdd: boolean,
): number {
    type Line = { row: number; used: number };
    function place({row, used}: Line, item: number): Line {
        const end = used ? used + 4 + item : item;
        return used && end > width ? {row: row + 1, used: item} : {row, used: end};
    }
    const prefixes: Line[] = [{row: 1, used: 0}];
    for (const badge of badges) {
        const next = place(prefixes.at(-1)!, badge);
        if (next.row > 2) break;
        prefixes.push(next);
    }
    for (let count = prefixes.length - 1; count >= 0; --count) {
        const hidden = badges.length - count;
        let line = prefixes[count];
        if (hidden) line = place(line, moreWidth(hidden));
        if (canAdd) line = place(line, 24);
        if (line.row <= 2) return count;
    }
    return 0;
}
