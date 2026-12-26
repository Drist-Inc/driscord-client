pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window
import driscord
import driscord as App

Window {
    id: root
    objectName: "activityAuthorizationWindow"

    required property App.ActivityAuthorization authorization
    required property string appName
    readonly property App.CefActivityBrowser loginBrowser: login.item as App.CefActivityBrowser
    readonly property url displayedUrl: root.loginBrowser === null
                                        ? root.authorization.startUrl : root.loginBrowser.url
    readonly property bool loadFailed: root.loginBrowser !== null && root.loginBrowser.error !== ""
    title: qsTr("Вход для %1").arg(root.appName)
    width: 600
    height: 740
    minimumWidth: 400
    minimumHeight: 480
    color: Theme.bgPrimary
    modality: Qt.WindowModal
    visible: root.authorization.active

    Rectangle {
        id: heading
        anchors.top: parent.top
        width: parent.width
        height: Theme.navigationHeaderHeight
        color: Theme.bgSecondary

        Column {
            anchors.fill: parent
            anchors.margins: Theme.space8
            spacing: Theme.space2
            Text {
                width: parent.width
                text: qsTr("Вход для %1").arg(root.appName)
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.textNormal
                font.pixelSize: Theme.fontMd
            }
            Text {
                width: parent.width
                text: root.authorization.displayHost(root.displayedUrl)
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }
        }
    }

    Loader {
        id: login
        objectName: "activityAuthorizationBrowser"
        active: root.authorization.active
        anchors.top: heading.bottom
        anchors.bottom: footer.top
        width: parent.width
        sourceComponent: Component {
            App.CefActivityBrowser {
                authorization: root.authorization
                backgroundColor: Theme.bgPrimary
                audioMuted: true
            }
        }
    }

    Text {
        anchors.centerIn: login
        width: login.width - Theme.space32
        visible: root.loadFailed
        text: qsTr("Не удалось открыть страницу входа. Закройте окно и попробуйте ещё раз.")
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.pixelSize: Theme.fontMd
        wrapMode: Text.WordWrap
        horizontalAlignment: Text.AlignHCenter
    }

    Rectangle {
        id: footer
        anchors.bottom: parent.bottom
        width: parent.width
        height: Theme.controlHeight + 2 * Theme.space12
        color: Theme.bgSecondary

        Text {
            anchors.left: parent.left
            anchors.leftMargin: Theme.space12
            anchors.right: cancelButton.left
            anchors.rightMargin: Theme.space12
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("Проверьте адрес сайта перед вводом пароля.")
            textFormat: Text.PlainText
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.WordWrap
        }
        App.DiscordButton {
            id: cancelButton
            anchors.right: parent.right
            anchors.rightMargin: Theme.space12
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("Отмена")
            variant: "neutral"
            onClicked: root.authorization.cancel(App.ActivityAuthorization.UserCancelled)
        }
    }

    onClosing: root.authorization.cancel(App.ActivityAuthorization.WindowClosed)
}
