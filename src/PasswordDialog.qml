import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// A locked PDF asks for its password, which is never kept.
Dialog {
    id: passwordDialog
    objectName: "passwordDialog"
    // There and gone at once, as in Plain and Folio.
    enter: Transition {}
    exit: Transition {}
    anchors.centerIn: Overlay.overlay
    modal: true
    Overlay.modal: win.dimmer
    Material.roundedScale: theme.radius
    background: DialogBackground {}
    padding: 22
    topPadding: 12
    header: Label {
        padding: 22
        bottomPadding: 0
        horizontalAlignment: Text.AlignLeft
        LayoutMirroring.enabled: win.rightToLeft
        text: qsTr("Password")
        color: theme.colors.bright_foreground || theme.foreground
        font.pixelSize: Math.round(win.uiSize * 4 / 3)
        font.weight: Font.DemiBold
    }
    onOpened: { passwordField.text = ""; passwordField.forceActiveFocus() }
    // The password is never kept, not even in the field.
    onClosed: passwordField.text = ""
    onAccepted: {
        const typed = passwordField.text
        passwordField.text = ""
        backend.unlock(typed)
    }
    onRejected: backend.cancelPassword()

    ColumnLayout {
        spacing: 12
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        Label {
            Layout.fillWidth: true
            Layout.preferredWidth: 340
            text: backend.passwordWrong ? qsTr("That password didn't open %1. Try again.").arg(backend.passwordFor)
                                        : qsTr("%1 is locked with a password.").arg(backend.passwordFor)
            color: backend.passwordWrong ? (theme.colors.red || theme.foreground) : theme.foreground
            wrapMode: Text.Wrap
        }
        TextField {
            id: passwordField
            objectName: "passwordField"
            Layout.fillWidth: true
            echoMode: TextInput.Password
            placeholderText: qsTr("Password")
            Material.roundedScale: theme.radius
            onAccepted: passwordDialog.accept()
        }
    }

    // Cancel, then Open, as in every Omarchy dialog; Enter in the field opens.
    footer: Item {
        implicitHeight: passwordButtons.implicitHeight + 22
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        RowLayout {
            id: passwordButtons
            anchors.right: parent.right
            anchors.rightMargin: 22
            anchors.top: parent.top
            spacing: 8
            DialogButton {
                text: qsTr("Cancel")
                formattedText: qsTr("<u>C</u>ancel")
                onClicked: passwordDialog.reject()
            }
            DialogButton {
                primary: true
                text: qsTr("Open")
                formattedText: qsTr("<u>O</u>pen")
                onClicked: passwordDialog.accept()
            }
        }
    }
    Shortcut { sequence: "Alt+C"; enabled: passwordDialog.opened; onActivated: passwordDialog.reject() }
    Shortcut { sequence: "Alt+O"; enabled: passwordDialog.opened; onActivated: passwordDialog.accept() }
}
