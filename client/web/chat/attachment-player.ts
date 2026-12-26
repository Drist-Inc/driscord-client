// ChatView.qml owns a single AttachmentPlayer. Even a paused track or a pending
// manual download reserves it until the next selection or a change of chat.
export class AttachmentPlayer {
    private current?: { row: HTMLElement; manual: boolean; release: () => void };
    private volume = 1;
    private manualMuted = false;

    get busy() { return !!this.current; }
    get row() { return this.current?.row; }

    owns(row: HTMLElement) { return this.current?.row === row; }
    isManual(row: HTMLElement) { return this.current?.row === row && this.current.manual; }

    select(row: HTMLElement, manual: boolean, release: () => void) {
        if (!manual && this.busy) return false;
        this.close();
        this.current = {row, manual, release};
        return true;
    }

    bind(row: HTMLElement, media: HTMLMediaElement) {
        const session = this.current;
        if (!session || session.row !== row) return;
        media.volume = this.volume;
        media.muted = !session.manual || this.manualMuted;
        media.loop = !session.manual;
        media.addEventListener("volumechange", () => {
            if (session !== this.current) return;
            if (!media.muted) this.takeControl(row, media);
            this.volume = media.volume;
            if (session.manual) this.manualMuted = media.muted;
        });
    }

    takeControl(row: HTMLElement, media: HTMLMediaElement) {
        if (this.current?.row !== row) return;
        this.current.manual = true;
        media.loop = false;
    }

    leaveViewport(row: HTMLElement) {
        if (this.current?.row !== row) return;
        if (!this.current.manual) this.close();
        else if (!row.contains(row.ownerDocument.fullscreenElement)) row.querySelector("video")?.pause();
    }

    close() {
        const session = this.current;
        this.current = undefined;
        session?.release();
    }
}
