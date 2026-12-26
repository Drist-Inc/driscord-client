export function regionLabel(code = "", name = "", index = 0) {
    const region = code.toLowerCase();
    const label = region === "ru" ? "Россия" : region === "cz" ? "Чехия" : name || code.toUpperCase();
    return label && index > 0 ? label + " (" + index + ")" : label;
}

export function regionFlag(code = "") {
    if (!/^[a-z]{2}$/i.test(code)) return "";
    const offset = 0x1f1e6 - 65;
    return String.fromCodePoint(...[...code.toUpperCase()].map(letter => offset + letter.charCodeAt(0)));
}
