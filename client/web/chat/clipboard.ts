// Browsers can offer the same copied image as a file, text and HTML.
// Only attach actual files. Leave text and URLs without image data to the editor.
export function clipboardAttachment(data:Pick<DataTransfer, "files" | "types" | "items">) {
    const files = Array.from(data.files);
    const file = files[0];
    const urls = data.types.includes("text/uri-list");
    const screenshot = file && files.length === 1 && file.type === "image/png" &&
        (!file.name || file.name === "image.png");
    if (files.length && (urls || !screenshot)) return {kind:"files", files} as const;
    if (screenshot) return {kind:"image", image:file} as const;
    for (const item of data.items) {
        if (item.kind !== "file" || !item.type.startsWith("image/")) continue;
        const image = item.getAsFile();
        if (image) return {kind:"image", image} as const;
    }
}
