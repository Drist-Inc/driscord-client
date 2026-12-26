export async function loadVoice(load = () => import("../voice.js")) {
    let timer: number | undefined;
    try {
        return await Promise.race([
            load(),
            new Promise<never>((_, reject) => {
                timer = setTimeout(() => reject(new Error("Voice module timed out.")), 15000);
            }),
        ]);
    } finally { clearTimeout(timer); }
}
