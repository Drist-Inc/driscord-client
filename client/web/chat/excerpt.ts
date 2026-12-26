import type { IncomingMessage, Message, MessageExcerpt, Reply } from "../driscord_web.js";

const greetings = [
    "%1 только что присоединился к серверу.", "Все, поприветствуйте %1!",
    "Появился %1!", "%1 присоединился к серверу.", "%1 только что заглянул на сервер.",
    "Рады тебе, %1.", "%1 только что появился!", "Поздоровайтесь с %1!"
];

function callDuration(seconds:number) {
    if (seconds < 60) return "несколько секунд";
    const hours = seconds >= 3600;
    return (hours ? "%1 ч %2 мин" : "%1 мин %2 с")
        .replace("%1",String(Math.floor(seconds/(hours ? 3600 : 60))))
        .replace("%2",String(Math.floor(seconds/(hours ? 60 : 1))%60));
}

// Messages::incoming uses the channel/group as title and prefixes the
// author once. The limit applies to the message, before adding the prefix.
export function notificationCopy(data:IncomingMessage) {
    const direct = data.notificationType === "direct";
    const title = data.notificationTitle || (direct ? data.author || "Новое сообщение" :
        data.notificationType === "group" ? "Групповая переписка" : "Текстовый канал");
    const plain = (data.notificationText ?? "").replace(/\s+/gu, " ").trim();
    const preview = data.notificationPreview === "gif" ? "Отправил GIF" :
        !plain ? "Отправил вложение" : plain.length <= 200 ? plain :
        plain.slice(0,199).replace(/[\uD800-\uDBFF]$/, "") + "…";
    const body = data.system ? summary(data) : direct || !data.author ? preview : data.author + ": " + preview;
    return {title, body, photo:direct ? data.avatar : undefined};
}

function systemPhrase(message:MessageExcerpt) {
    switch (message.system) {
        case "join":
            if (message.groupEvent) return message.actorId ? "%2 добавил пользователя %1 в группу." : "%1 присоединился к группе.";
            // Message ids are decimal int64 strings, so keep the low bits for the same greeting as Messages.cpp.
            return greetings[Number(BigInt.asUintN(64,BigInt(message.id)) % BigInt(greetings.length))];
        case "leave": return message.groupEvent ? "%1 покинул группу." : "%1 покинул сервер.";
        case "kick": return message.groupEvent ? "%1 удалён из группы." : "%1 исключён с сервера.";
        case "call":
            if (message.duration === undefined) return "%1 начал звонок.";
            return message.missed ? "Вы пропустили звонок от %1 длительностью %2." : "%1 звонил %2.";
        default: return "%1";
    }
}

export function systemParts(message:MessageExcerpt) {
    return systemPhrase(message).split(/(%[12])/).map(part => {
        if (part === "%1") return {label:message.author,id:message.authorId};
        if (part === "%2" && message.actorId) return {label:message.actor ?? "",id:message.actorId};
        if (part === "%2") return {label:callDuration(message.duration ?? 0)};
        return {label:part};
    });
}

// Messages::summaries and replyExcerpt share the same 200-character preview.
function excerpt(message:MessageExcerpt, content:string, gif:boolean) {
    if (message.system) return systemParts(message).map(part=>part.label).join("");
    if (gif) return "GIF";
    const line=content.replace(/\s+/gu," ").trim();
    if (line.length>200) return line.slice(0,199).replace(/[\uD800-\uDBFF]$/u,"")+"…";
    if (line) return line;
    switch (message.attachment) {
        case "image": return "Фото";
        case "animation": case "gif": return "GIF";
        case "audio": return "Аудио";
        case "video": return "Видео";
        case "file": case "unknown": return "Файл";
        default: return "";
    }
}

export function summary(message:Message) {
    return excerpt(message,message.plain ?? (message.text || message.source || ""),!!message.linked);
}

export function replyExcerpt(reply:Reply) {
    if (!reply.authorId) return "Исходное сообщение удалено";
    return reply.quoted ? reply.text : excerpt(reply,reply.text,reply.still!==undefined);
}

function replyNoun(replies:number) {
    const form = new Intl.PluralRules("ru").select(replies);
    return form === "one" ? "ответ" : form === "few" ? "ответа" : "ответов";
}

export function threadLabel(replies:number, language:string, inMenu:boolean) {
    if (language === "en") {
        const noun = replies === 1 ? "reply" : "replies";
        return inMenu ? `Open thread (${replies} ${noun})` : `Open thread with ${replies} ${noun}`;
    }
    const noun = replyNoun(replies);
    return inMenu ? `Открыть ветку (${replies} ${noun})`
        : `Открыть ветку с ${replies} ${noun === "ответ" ? "ответом" : "ответами"}`;
}

export function deletionWarning(replies = 0, language = "ru") {
    if (replies <= 0) return "Сообщение и его вложения будут удалены у всех. Это действие нельзя отменить.";
    if (language === "en") {
        const noun = replies === 1 ? "reply" : "replies";
        return `It disappears for everyone with its attachments and ${replies} thread ${noun}. This can't be undone.`;
    }
    const noun = replyNoun(replies);
    return `Сообщение, его вложения и ${replies} ${noun} в ветке будут удалены у всех. Это действие нельзя отменить.`;
}

// LinkConfirmDialog.hostAt only locates the core-validated host for display.
// Keep the sender's spelling and never highlight a username, query or path.
export function linkHostAt(url:string, host:string) {
    const start = url.indexOf("://") + 3;
    const boundary = url.slice(start).search(/[/?#]/);
    const end = boundary < 0 ? url.length : start + boundary;
    const at = Math.max(start, url.lastIndexOf("@", end) + 1);
    return host && at + host.length <= end &&
        url.slice(at, at + host.length).toLowerCase() === host.toLowerCase() ? at : -1;
}

// MessageRow.qml animates the entry only when motion is enabled.
export function flashTiming(enter:number, hold:number, fade:number) {
    const duration=enter+hold+fade;
    return {duration, visibleAt:enter/duration, fadeAt:(enter+hold)/duration};
}
