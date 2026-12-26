import type { Member } from "../driscord_web.js";

export function memberState(member: Member) {
    return member.status ?? (member.online ? "online" : "unknown");
}

export function available(state: ReturnType<typeof memberState>) {
    return state === "online" || state === "dnd" || state === "unknown";
}

export const memberStatus = {
    online:"В сети", dnd:"Не беспокоить", invisible:"Невидимый",
    offline:"Не в сети", unknown:"Статусы недоступны"
};

// Directory::serverMembers separates unknown presence from online. Only members
// with confirmed online status get a section for a separately displayed role.
export function memberSections(members: Member[]) {
    type Section = {name:string; order:number; members:Member[]};
    const sections = new Map<string, Section>();
    for (const member of members) {
        const state = memberState(member);
        const unknown = state === "unknown";
        const offline = !available(state);
        const hoist = !unknown && !offline && member.sectionRole && member.roleLabel;
        const key = hoist ? "role:" + member.sectionRole : offline ? "offline" : unknown ? "unknown" : "online";
        let section = sections.get(key);
        if (!section) {
            section = {
                name: hoist || (offline ? "Не в сети" : unknown ? "Участники" : "В сети"),
                order: hoist ? 2 + (member.sectionPosition ?? 0) : offline ? 0 : 1,
                members:[]
            };
            sections.set(key, section);
        }
        section.members.push(member);
    }
    const result = [...sections.values()].sort((a,b) => b.order - a.order);
    for (const section of result) {
        section.members.sort((a,b) => {
            const left = a.name.toLowerCase(), right = b.name.toLowerCase();
            if (left !== right) return left < right ? -1 : 1;
            return a.id.length - b.id.length || (a.id < b.id ? -1 : a.id > b.id ? 1 : 0);
        });
    }
    return result;
}
