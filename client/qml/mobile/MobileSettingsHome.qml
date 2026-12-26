pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

SettingsPage {
    id: root
    required property App.Profile profile
    required property App.AvatarTint avatarTint
    required property App.Directory directory
    signal pageRequested(int page)
    signal profileAppearanceRequested()
    signal logoutRequested()
    objectName: "mobileSettingsHome"
    mobile: true

    component Entry: AbstractButton {
        id: entry
        property string detail: ""
        property string symbol: ""
        implicitHeight: Math.max(Theme.touchTarget, contentItem.implicitHeight + Theme.space24)
        Layout.fillWidth: true
        padding: Theme.space12
        Accessible.name: text + (detail === "" ? "" : ", " + detail)
        background: Rectangle {
            color: entry.down ? Theme.bgSelected : entry.hovered ? Theme.bgHover : "transparent"
            radius: Theme.radiusControl
            border.width: entry.visualFocus ? 2 : 0
            border.color: Theme.focusRing
        }
        contentItem: RowLayout {
            spacing: Theme.space16
            IconBox {
                visible: entry.symbol !== ""
                source: entry.symbol
                size: Theme.space24
                color: Theme.textMuted
            }
            ColumnLayout {
                spacing: Theme.space4
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Text {
                    text: entry.text
                    textFormat: Text.PlainText
                    color: Theme.textStrong
                    font.pixelSize: Theme.fontLg
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                Text {
                    visible: entry.detail !== ""
                    text: entry.detail
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }
            IconBox {
                source: "qrc:/icons/arrow-right.svg"
                size: Theme.space16
                color: Theme.textMuted
            }
        }
    }

    AbstractButton {
        id: profileButton
        objectName: "mobileEditProfile"
        Layout.fillWidth: true
        implicitHeight: contentItem.implicitHeight + Theme.space32
        padding: Theme.space16
        Accessible.name: qsTr("Edit profile")
        onClicked: root.profileAppearanceRequested()
        background: Rectangle {
            color: profileButton.down ? Theme.bgSelected : "transparent"
            radius: Theme.radiusSurface
            border.width: profileButton.visualFocus ? 2 : 0
            border.color: Theme.focusRing
        }
        contentItem: ColumnLayout {
            spacing: Theme.space8
            AvatarBox {
                objectName: "mobileProfileAvatar"
                avatarTint: root.avatarTint
                displayName: root.profile.displayName || root.profile.username
                avatarUrl: root.profile.avatarUrl
                size: Theme.dp(88)
                Layout.preferredWidth: size
                Layout.preferredHeight: size
                Layout.alignment: Qt.AlignHCenter
            }
            Text {
                objectName: "mobileProfileName"
                text: root.profile.displayName || root.profile.username
                textFormat: Text.PlainText
                color: Theme.textStrong
                font { pixelSize: Theme.fontH1; weight: Font.DemiBold }
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
                Layout.fillWidth: true
            }
            Text {
                text: "@" + root.profile.username
                textFormat: Text.PlainText
                color: Theme.textMuted
                font.pixelSize: Theme.fontMd
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                Layout.fillWidth: true
            }
            Text {
                text: qsTr("Edit profile")
                color: Theme.linkText
                font.pixelSize: Theme.fontMd
                Layout.alignment: Qt.AlignHCenter
            }
        }
    }

    SettingsCard {
        objectName: "mobileProfileSettings"
        spacing: 0
        SettingCaption {
            text: qsTranslate("SettingsDialog", "My Profile")
            Layout.margins: Theme.space12
        }
        Entry {
            objectName: "mobileAccountSettings"
            text: qsTranslate("SettingsDialog", "Account")
            detail: root.profile.email === "" ? "@" + root.profile.username : root.profile.maskedEmail
            symbol: "qrc:/icons/user.svg"
            onClicked: root.pageRequested(0)
        }
        Divider { Layout.fillWidth: true }
        Entry {
            objectName: "mobileProfileAppearance"
            text: qsTranslate("ProfileAppearanceDialog", "Profile appearance")
            symbol: "qrc:/icons/space-effects.svg"
            onClicked: root.profileAppearanceRequested()
        }
        Divider { Layout.fillWidth: true }
        SettingRow {
            title: qsTr("Status")
            Layout.margins: Theme.space12
            DiscordComboBox {
                id: status
                objectName: "mobileProfileStatus"
                readonly property var statuses: ["online", "invisible", "dnd"]
                model: [qsTr("Online"), qsTr("Invisible"), qsTr("Do not disturb")]
                currentIndex: statuses.indexOf(root.profile.statusPreference)
                enabled: root.profile.statusAvailable && !root.profile.statusSaving
                Layout.fillWidth: true
                Accessible.name: qsTr("Status")
                onActivated: index => root.profile.updateStatus(statuses[index])
            }
        }
    }

    SettingsCard {
        spacing: 0
        SettingCaption { text: qsTr("Settings"); Layout.margins: Theme.space12 }
        Repeater {
            model: [
                {page: 1, title: qsTr("General"), detail: qsTr("Appearance, language and media"), icon: "settings"},
                {page: 2, title: qsTr("Audio"), detail: "", icon: "headphones"},
                {page: 3, title: qsTr("Video"), detail: "", icon: "video"},
                {page: 5, title: qsTr("Advanced"), detail: qsTr("Updates and diagnostics"), icon: "download"},
                {page: 6, title: qsTr("Spaces"), detail: "", icon: "space"},
                {page: 7, title: qsTranslate("SettingsDialog", "Client appearance"), detail: "", icon: "settings"}
            ]
            delegate: Entry {
                required property var modelData
                objectName: "mobileSettingsPage" + modelData.page
                visible: modelData.page !== 6 || root.directory.spacesEnabled
                text: modelData.title
                detail: modelData.detail
                symbol: "qrc:/icons/" + modelData.icon + ".svg"
                onClicked: root.pageRequested(modelData.page)
            }
        }
    }

    DiscordButton {
        objectName: "mobileSettingsLogout"
        text: qsTr("Log Out")
        variant: "danger"
        Layout.fillWidth: true
        Layout.minimumHeight: Theme.touchTarget
        onClicked: root.logoutRequested()
    }
}
