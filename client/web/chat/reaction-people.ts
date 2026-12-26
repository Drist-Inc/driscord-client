import type { ReactionPerson } from "../driscord_web.js";

export function sameParticipant(a:ReactionPerson, b:ReactionPerson) {
    return a.id === b.id && a.name === b.name && a.avatar === b.avatar &&
        a.emojis.length === b.emojis.length && a.emojis.every((emoji,i)=>emoji===b.emojis[i]);
}

// Only the open MessageMenu needs the full list. UserCache also republishes
// messages, so request missing profiles only when a new unresolved ID appears.
export function reactionUpdates(read:(loadMissing:boolean)=>ReactionPerson[],
                                render:(people:ReactionPerson[], count:number)=>void) {
    const requested = new Set<string>();
    let previous:ReactionPerson[] | undefined;
    return () => {
        const prior = previous;
        let people = read(!prior);
        if (prior && people.some(person=>!person.name && !requested.has(person.id)))
            people = read(true);
        if (!prior || prior.length !== people.length || people.some((person,i)=>!sameParticipant(person,prior[i]))) {
            for (const person of people) if (!person.name) requested.add(person.id);
            previous = people;
            render(people,people.reduce((count,person)=>count+person.emojis.length,0));
        }
        return people.length > 0;
    };
}
