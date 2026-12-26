// Browser audio operations can stay pending even after a device disappears.
export async function audioTimeout(operation, milliseconds = 1000) {
    let timer;
    try {
        return await Promise.race([operation, new Promise((_, reject) => {
            timer = setTimeout(() => reject(new Error("Audio setup timed out")), milliseconds);
        })]);
    } finally { clearTimeout(timer); }
}
