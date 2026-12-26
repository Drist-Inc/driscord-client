const previewSize = 320;
const apertureSize = 256;
const minZoom = 1;
const maxZoom = 3;

const clamp = (value:number, min:number, max:number) => Math.max(min, Math.min(max, value));

export class AvatarCrop {
    private readonly fitScale:number;
    private _zoom = minZoom;
    private offsetX = 0;
    private offsetY = 0;

    constructor(readonly width:number, readonly height:number) {
        if (!Number.isFinite(width) || !Number.isFinite(height) || width <= 0 || height <= 0)
            throw new RangeError("Avatar dimensions must be positive finite numbers");
        this.fitScale = apertureSize / Math.min(width, height);
    }

    get zoom():number {
        return this._zoom;
    }

    get rect():{x:number;y:number;width:number;height:number} {
        const scale = this.scale;
        const width = this.width * scale;
        const height = this.height * scale;
        return {
            x: this.offsetX + (previewSize - width) / 2,
            y: this.offsetY + (previewSize - height) / 2,
            width,
            height,
        };
    }

    get source():{x:number;y:number;size:number} {
        const size = apertureSize / this.scale;
        return {
            x: clamp((this.width - size) / 2 - this.offsetX / this.scale, 0, this.width - size),
            y: clamp((this.height - size) / 2 - this.offsetY / this.scale, 0, this.height - size),
            size,
        };
    }

    pan(dx:number, dy:number):void {
        if (!Number.isFinite(dx) || !Number.isFinite(dy)) return;
        this.setOffset(this.offsetX + dx, this.offsetY + dy);
    }

    setZoom(zoom:number):void {
        if (!Number.isFinite(zoom)) return;
        this._zoom = clamp(zoom, minZoom, maxZoom);
        this.setOffset(this.offsetX, this.offsetY);
    }

    zoomAt(x:number, y:number, factor:number):void {
        if (![x, y, factor].every(Number.isFinite) || factor <= 0) return;
        const current = this._zoom;
        const next = clamp(current * factor, minZoom, maxZoom);
        const px = x - previewSize / 2;
        const py = y - previewSize / 2;
        this._zoom = next;
        this.setOffset(
            px - (px - this.offsetX) * next / current,
            py - (py - this.offsetY) * next / current,
        );
    }

    reset():void {
        this._zoom = minZoom;
        this.offsetX = 0;
        this.offsetY = 0;
    }

    private get scale():number {
        return this.fitScale * this._zoom;
    }

    private setOffset(x:number, y:number):void {
        const scale = this.scale;
        const limitX = Math.max(0, (this.width * scale - apertureSize) / 2);
        const limitY = Math.max(0, (this.height * scale - apertureSize) / 2);
        this.offsetX = clamp(x, -limitX, limitX);
        this.offsetY = clamp(y, -limitY, limitY);
    }
}
