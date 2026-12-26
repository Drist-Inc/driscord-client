import type { Conversation, PrivateCallState, Voice } from "../driscord_web.js";

// VoiceStatusPanel gives ringing priority over the transport state. Session::announceCalls
// separately silences the outgoing tone during a reconnect or gateway outage.
export function voiceBanner(voice: Voice, call: PrivateCallState | undefined, online: boolean) {
    const current = voice.state !== "off" && call?.id && voice.channel === "call:" + call.id ? call : undefined;
    return {
        title: current ? current.title || "Личный звонок" : undefined,
        status: current?.ringing ? "Вызов…" : {
            off: "", joining: "Подключение…", connected: "Голосовое соединение установлено",
            reconnecting: "Повторное подключение…"
        }[voice.state],
        outgoingUntil: online && voice.state !== "reconnecting" && current?.ringing ? current.outgoingUntil : ""
    };
}

// Session::showCallChat and Session::conversationCalling use the live call,
// even if an incoming call was accepted from an unrelated conversation.
export function privateCallChats(state: PrivateCallState | undefined, voice: string,
                                 conversations: readonly Pick<Conversation, "id">[]): string[] {
    if (!state?.id || voice !== "call:" + state.id) return [];
    const group = "group:" + state.conversation;
    if (conversations.some(item => item.id === group)) return [group];
    return state.peers.map(id => "dm:" + id);
}
