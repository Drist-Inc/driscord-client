// Messages::attachClipboard prioritises local files, then an image without
// a text representation. Browsers can expose a screenshot as just "Files".
export function clipboardAttachment(data:Pick<DataTransfer, "files" | "types" | "items">) {
    const files = Array.from(data.files);
    const file = files[0];
    const urls = data.types.includes("text/uri-list");
    const screenshot = file && files.length === 1 && file.type === "image/png" &&
        (!file.name || file.name === "image.png");
    if (files.length && (urls || !screenshot)) return {kind:"files", files} as const;
    if (data.types.includes("text/plain")) return;
    const image = file ?? Array.from(data.items)
        .find(item=>item.kind==="file" && item.type.startsWith("image/"))?.getAsFile();
    if (image) return {kind:"image", image} as const;
}
