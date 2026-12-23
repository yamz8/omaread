import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Asked to read aloud with no voice on the computer yet: what it takes to
// have one, before anything is downloaded.
Popup {
    id: voiceDialog
    objectName: "voiceDialog"
    function setUp() { close(); backend.speaker.setUp() }
    anchors.centerIn: Overlay.overlay
    width: Math.min(Math.round(win.uiSize * 34), win.width - 48)
    modal: true
    focus: true
    padding: 22
    Overlay.modal: win.dimmer
    enter: Transition {}
    exit: Transition {}
    background: DialogBackground {}
    onOpened: voiceSetUp.forceActiveFocus()
    onClosed: win.giveKeysBack()

    Shortcut { sequences: ["N", "Alt+N"]; enabled: voiceDialog.opened; onActivated: voiceDialog.close() }
    Shortcut { sequences: ["S", "Alt+S"]; enabled: voiceDialog.opened; onActivated: voiceDialog.setUp() }

    contentItem: ColumnLayout {
        spacing: 12
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            text: qsTr("Set up a voice to read aloud?")
            wrapMode: Text.Wrap
            color: theme.colors.bright_foreground || theme.foreground
            font.pixelSize: Math.round(win.uiSize * 4 / 3)
            font.weight: Font.DemiBold
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            text: qsTr("Omarchy has one that runs on this computer, so what you read stays here. It’s a download of about 1 GB, and uses about 2 GB of memory while it reads.")
            wrapMode: Text.Wrap
            lineHeight: 1.15
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            Layout.topMargin: 14
            spacing: 8
            DialogButton {
                id: voiceNotNow
                text: qsTr("Not now")
                formattedText: qsTr("<u>N</u>ot now")
                KeyNavigation.tab: voiceSetUp
                KeyNavigation.right: voiceSetUp
                onClicked: voiceDialog.close()
            }
            DialogButton {
                id: voiceSetUp
                objectName: "voiceSetUp"
                primary: true
                text: qsTr("Set up")
                formattedText: qsTr("<u>S</u>et up")
                KeyNavigation.tab: voiceNotNow
                KeyNavigation.left: voiceNotNow
                onClicked: voiceDialog.setUp()
            }
        }
    }
}
