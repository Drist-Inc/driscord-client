// MessageMenu.availableBounds and EmojiPicker share the overlay's safe area.
// The visual viewport already excludes a keyboard that resizes the viewport.
export function popupInsets(dialog:HTMLElement, zoom:number) {
    const style = dialog.ownerDocument.defaultView!.getComputedStyle(dialog);
    function inset(side:string) {
        const value = Number.parseFloat(style.getPropertyValue("--popup-safe-" + side));
        return Number.isFinite(value) ? value / zoom : 0;
    }
    return {left:inset("left"),top:inset("top"),right:inset("right"),bottom:inset("bottom")};
}
