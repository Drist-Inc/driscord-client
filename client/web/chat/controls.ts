import { avatarTint, setAvatar, svg } from "../settings.js";

export function text(tag: string, value: string) {
    const node = document.createElement(tag);
    node.textContent = value;
    return node;
}
export function face(name:string, src?:string) {
    const node = text("span", Array.from(name)[0]?.toUpperCase() ?? "");
    node.className = "avatar";
    node.style.backgroundColor = avatarTint(name);
    setAvatar(node,src);
    return node;
}

export function button(label: string, action: () => void, icon?: string) {
    const node = document.createElement("button");
    node.type = "button";
    node.title = node.ariaLabel = label;
    if (icon) node.append(svg(icon));
    else node.textContent = label;
    node.onclick = action;
    return node;
}
export function field(placeholder: string, value = "") {
    const node = document.createElement("input");
    node.placeholder = node.ariaLabel = placeholder;
    node.value = value;
    node.autocomplete = "off";
    return node;
}
