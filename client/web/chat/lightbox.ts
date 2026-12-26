import type { Attachment } from "../driscord_web.js";

// ChatView.pictureNear skips voice notes, ordinary videos and downloads.
// The web bridge marks silent video animations with the GIF autoplay limit.
export function lightboxPictures(items: Attachment[]) {
    return items.filter(item => item.kind === "image" || (item.kind === "video" && item.autoPlayLimit !== undefined));
}

// Mirrors Messages::sizeText for both the upload and the downloaded attachment.
export function formatAttachmentSize(size: number, language = document.documentElement.lang) {
    const en = language === "en";
    const locale = en ? "en-US" : "ru";
    if (size < 1024) return size.toLocaleString(locale) + (en ? " B" : " Б");
    if (size < 1048576) return Math.round(size / 1024).toLocaleString(locale) + (en ? " KB" : " КБ");
    return (size / 1048576).toLocaleString(locale, {minimumFractionDigits:1, maximumFractionDigits:1}) +
        (en ? " MB" : " МБ");
}

// Lightbox.qml and Composer.qml use Text.ElideMiddle to keep the extension visible.
export function middleElide(name: string, fits: (value: string) => boolean): string {
    if (fits(name)) return name;
    const glyphs = typeof Intl.Segmenter === "function"
        ? Array.from(new Intl.Segmenter(undefined, {granularity: "grapheme"}).segment(name), part => part.segment)
        : Array.from(name);
    let low = 0, high = glyphs.length;
    const shorten = (count: number) => glyphs.slice(0, Math.ceil(count / 2)).join("") + "…" +
        glyphs.slice(glyphs.length - Math.floor(count / 2)).join("");
    while (high - low > 1) {
        const mid = Math.floor((high + low) / 2);
        if (fits(shorten(mid))) low = mid;
        else high = mid;
    }
    return shorten(low);
}

let measure: CanvasRenderingContext2D | null;
export function fitLightboxName(dialog: HTMLDialogElement) {
    const title = dialog.querySelector<HTMLElement>(".attachment-viewer-info strong");
    if (!title || !dialog.open) return;
    fitAttachmentName(title, dialog.ariaLabel ?? "", dialog.clientWidth / 2);
}

export function fitAttachmentName(title: HTMLElement, full: string, maximum: number) {
    title.title = full;
    const context = measure ??= document.createElement("canvas").getContext("2d");
    if (!context) {
        title.textContent = full;
        return;
    }
    context.font = getComputedStyle(title).font;
    title.textContent = middleElide(full, text => context.measureText(text).width <= maximum);
}
