import type { Message } from "../driscord_web.js";
import { avatarTint, removeAfterExit, setAvatar } from "../settings.js";
import { text } from "./controls.js";
import { deletionWarning, linkHostAt } from "./excerpt.js";

// ChatView owns these dialogs, including when its chat is in the call popout.
function confirmation(doc:Document, title:string, controls:HTMLElement[], accept:()=>void,
                      kind:"link"|"message"|"selection") {
    const dialog = doc.createElement("dialog");
    dialog.className = "web-panel chat-dialog message-confirm " + kind + "-confirmation";
    dialog.ariaLabel = title;
    const header = text("header", "");
    header.append(text("h2", title));
    const content = text("div", "");
    content.className = "confirmation-body";
    content.append(...controls);
    const footer = text("footer", "");
    const commit = doc.createElement("button");
    commit.className = kind === "link" ? "primary" : "danger";
    commit.textContent = kind === "link" ? "Открыть ссылку" : "Удалить";
    commit.onclick = () => {
        dialog.close();
        accept();
    };
    footer.append(commit);
    // ChatView.deleteSelectedDialog has only an accept action and closes on Escape.
    if (kind !== "selection") {
        const cancel = doc.createElement("button");
        cancel.textContent = "Отмена";
        cancel.onclick = () => dialog.close();
        footer.append(cancel);
        dialog.onpointerdown = event => {
            if (event.target !== dialog) return;
            const box = dialog.getBoundingClientRect();
            if (event.clientX < box.left || event.clientX >= box.right ||
                event.clientY < box.top || event.clientY >= box.bottom) dialog.close();
        };
    }
    dialog.append(header, content, footer);
    dialog.onclose = () => removeAfterExit(dialog);
    doc.body.append(dialog);
    dialog.showModal();
    // Only Tab or an explicit click should focus a destructive action.
    dialog.focus();
}

export function confirmLink(doc:Document, host:string, url:string) {
    if (!host) return;
    const controls = [text("p", "Ссылка откроется в браузере. Сначала проверьте адрес.")];
    const address = text("div", "");
    address.className = "link-address";
    const at = linkHostAt(url, host);
    if (at < 0) {
        controls.push(text("b", host));
        address.textContent = url;
    } else {
        address.append(url.slice(0, at), text("b", url.slice(at, at + host.length)), url.slice(at + host.length));
    }
    controls.push(address);
    confirmation(doc, "Открыть эту ссылку?", controls,
        () => doc.defaultView?.open(url, "_blank", "noopener,noreferrer"), "link");
}

export function confirmMessageDeletion(doc:Document, message:Message, roleColor:string|undefined, accept:()=>void) {
    const preview = text("div", "");
    preview.className = "direct-user";
    const avatar = text("span", Array.from(message.author)[0]?.toUpperCase() ?? "");
    avatar.className = "direct-avatar";
    avatar.style.backgroundColor = avatarTint(message.author);
    setAvatar(avatar, message.avatar);
    const info = text("div", "");
    const author = text("strong", message.author);
    if (roleColor) author.style.color = roleColor;
    const line = text("small", message.text || "Вложение");
    line.classList.toggle("attachment-only", !message.text);
    info.append(author, line);
    preview.append(avatar, info);
    const warning = deletionWarning(message.replies, doc.documentElement.lang);
    confirmation(doc, "Удалить сообщение?", [text("p", warning), preview], accept, "message");
}

export function confirmSelectionDeletion(doc:Document, count:number, accept:()=>void) {
    const warning = "Удалить выбранные сообщения (%1)? Это действие нельзя отменить.".replace("%1", String(count));
    confirmation(doc, "Удалить сообщения", [text("p", warning)], accept, "selection");
}
