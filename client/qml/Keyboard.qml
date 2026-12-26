pragma Singleton
import QtQuick
import driscord

QtObject {
    function bottomInset(item: Item): real {
        if (!Platform.isMobile || item === null || (!InputMethod.visible && !InputMethod.animating))
            return 0;
        const reported = InputMethod.keyboardRectangle;
        if (reported.width <= 0 || reported.height <= 0)
            return 0;
        // Qt's Android input context reports the keyboard in native pixels.
        const pixelRatio = Platform.isAndroid ? item.Screen.devicePixelRatio : 1;
        const keyboard = Qt.rect(reported.x / pixelRatio, reported.y / pixelRatio,
                                 reported.width / pixelRatio, reported.height / pixelRatio);
        const bottom = item.mapToItem(null, 0, item.height);
        if (keyboard.x > bottom.x + 1 || keyboard.x + keyboard.width < bottom.x + item.width - 1)
            return 0;
        return Math.max(0, Math.min(item.height, bottom.y - keyboard.y));
    }
}
