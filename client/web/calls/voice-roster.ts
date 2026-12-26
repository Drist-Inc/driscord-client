import type { Member, VoiceMember, VoiceRoom } from "../driscord_web.js";

type Participant = {
    identity: string;
    name: string;
    local: boolean;
    speaking: boolean;
    voice?: string;
    camera: boolean;
    screenSharing: boolean;
};

export type RoomSnapshot = {
    connected: boolean;
    room: string;
    participants: Participant[];
    roomStartedAtMs?: number | null;
};

export type JoinedRoom = {
    id: string;
    started: number;
    participants: Participant[];
};

// VoiceChannels::show uses the live participant model for the joined channel.
// A snapshot includes unsubscribed peers. Track events and speaking levels
// must not rebuild the sidebar or reset a stream preview.
export function updateJoinedRoom(previous: JoinedRoom | undefined, snapshot: RoomSnapshot,
    channel: string, self: string, now: number): JoinedRoom | undefined {
    if (!snapshot.connected || !channel || !self || !snapshot.participants?.length) return previous;
    const match = /^(?:(?!call:|space:)[a-z][a-z0-9-]{0,31}:)?([1-9]\d*)$/.exec(snapshot.room);
    if (match?.[1] !== channel || !snapshot.participants.some(p => p.local && p.identity === self)) return previous;
    const participants = snapshot.participants.filter(p => /^[1-9]\d*$/.test(p.identity));
    if (previous?.id === channel && previous.participants.length === participants.length &&
        previous.participants.every((p,i) => {
            const next = participants[i];
            return p.identity === next.identity && p.name === next.name && p.voice === next.voice &&
                p.camera === next.camera && p.screenSharing === next.screenSharing;
        })) return previous;
    const started = previous?.id === channel ? previous.started : snapshot.roomStartedAtMs ?? now;
    return { id: channel, started, participants };
}

export function projectVoiceRooms(listed: VoiceRoom[], joined: JoinedRoom | undefined,
    profiles: ReadonlyMap<string, Member>, receivedAt: number): VoiceRoom[] {
    if (!joined) return listed;
    const room = listed.find(entry => entry.id === joined.id);
    const known = new Map(room?.members.map(peer => [peer.id, peer]));
    const members = joined.participants.map((p): VoiceMember => {
        const profile = known.get(p.identity) ?? profiles.get(p.identity);
        return {
            ...profile, id:p.identity, name:profile?.name || p.name, online:true,
            muted:p.voice === "muted", deafened:p.voice === "deafened",
            screen:p.screenSharing, camera:p.camera,
        };
    });
    const live = {id:joined.id, elapsed:room?.elapsed ?? receivedAt - joined.started, members};
    return room ? listed.map(entry => entry === room ? live : entry) : [...listed, live];
}
