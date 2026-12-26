pragma Singleton
import QtQuick

QtObject {
    readonly property string os: Qt.platform.os
    readonly property bool isAndroid: os === "android"
    readonly property bool isIos: os === "ios"
    readonly property bool isWindows: os === "windows"
    readonly property bool isWeb: os === "wasm"
    readonly property bool isMobile: isAndroid || isIos
    readonly property bool supportsSeparateWindows: !isMobile && !isWeb
}
