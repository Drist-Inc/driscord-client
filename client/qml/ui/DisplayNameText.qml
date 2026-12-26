pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import driscord

Text {
    id: root

    property var decoration: null
    property bool compactDecoration: false
    property bool appearancePreview: false
    property color baseColor: Theme.textStrong
    property color surfaceColor: Theme.bgPrimary

    readonly property var currentDecoration: Theme.simpleAppearance && !root.appearancePreview ? null : root.decoration
    readonly property string nameEffect: root.compactDecoration ? "" : (root.currentDecoration?.style ?? "")
    readonly property string nameFont: root.currentDecoration?.font ?? ""
    readonly property string nameFamily: Theme.displayNameFontFamily(root.nameFont)
    readonly property real nameLetterSpacing: Theme.displayNameFontLetterSpacing(root.nameFont)
    readonly property color primaryColor: root.currentDecoration?.color
        ? Theme.withContrast(root.currentDecoration.color, root.surfaceColor) : root.baseColor
    readonly property color secondaryColor: root.currentDecoration?.accent
        ? Theme.withContrast(root.currentDecoration.accent, root.surfaceColor) : root.primaryColor
    readonly property bool gradientActive: root.nameEffect === "gradient" && root.visible && root.text !== ""
        && GraphicsInfo.api !== GraphicsInfo.Software && GraphicsInfo.api !== GraphicsInfo.Unknown

    textFormat: Text.PlainText
    renderType: root.compactDecoration ? Text.NativeRendering : Text.QtRendering
    color: root.gradientActive ? "transparent" : root.primaryColor
    font.letterSpacing: root.nameLetterSpacing
    style: root.nameEffect === "outline" || (root.nameEffect === "gradient" && !root.gradientActive)
        ? Text.Outline : root.nameEffect === "shadow" ? Text.Raised : Text.Normal
    styleColor: root.secondaryColor

    Binding {
        target: root
        property: "font.family"
        when: root.nameFamily !== ""
        value: root.nameFamily
    }

    Loader {
        id: gradientLoader
        anchors.fill: parent
        active: root.gradientActive && root.visible
        sourceComponent: Item {
            Accessible.ignored: true

            Rectangle {
                id: gradientFill
                anchors.fill: parent
                visible: false
                layer.enabled: true
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: root.primaryColor }
                    GradientStop { position: 1; color: root.secondaryColor }
                }
            }

            Text {
                id: glyphMask
                anchors.fill: parent
                visible: false
                layer.enabled: true
                text: root.text
                textFormat: Text.PlainText
                color: Theme.mask
                font: root.font
                elide: root.elide
                wrapMode: root.wrapMode
                maximumLineCount: root.maximumLineCount
                lineHeight: root.lineHeight
                lineHeightMode: root.lineHeightMode
                horizontalAlignment: root.horizontalAlignment
                verticalAlignment: root.verticalAlignment
                renderType: root.renderType
            }

            MultiEffect {
                anchors.fill: parent
                source: gradientFill
                maskEnabled: true
                maskSource: glyphMask
                maskThresholdMin: 0.5
                maskSpreadAtMin: 1
            }
        }
    }
}
