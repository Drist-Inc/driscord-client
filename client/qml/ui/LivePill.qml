import QtQuick
import driscord

Rectangle {
    implicitWidth: liveRow.implicitWidth + Theme.space8
    implicitHeight: 16
    radius: Theme.cornerRadius(Theme.radiusSmall)
    color: Theme.classicChrome && !Theme.classicHalfLife ? Theme.classicCrtBg : Theme.danger

    ClassicBevel {
        anchors.fill: parent
        visible: Theme.classicChrome
        raised: Theme.classicHalfLife
        singleLine: true
    }

    Row {
        id: liveRow
        anchors.centerIn: parent
        spacing: Theme.space4

        ClassicLed {
            visible: Theme.classicChrome && !Theme.classicHalfLife
            anchors.verticalCenter: parent.verticalCenter
            size: 7
            lit: true
            onColor: Theme.classicLedErr
        }

        Text {
            id: liveText
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("LIVE")
            color: Theme.classicChrome && !Theme.classicHalfLife ? Theme.classicTitleText : Theme.textOnAccent
            font { pixelSize: Theme.fontXxs; bold: true }
        }
    }
}
