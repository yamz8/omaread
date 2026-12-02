import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Removing a book with highlights or bookmarks: they go with it, so it
// asks. Escape, a click outside or Enter on Cancel keeps the book.
Popup {
    id: forgetDialog
    objectName: "forgetDialog"
    property var book: ({})
    function ask(entry) { book = entry; open() }
    function remove() { close(); backend.forgetPath(book.path) }
    anchors.centerIn: Overlay.overlay
    width: Math.min(Math.round(win.uiSize * 32), win.width - 48)
    modal: true
    focus: true
    padding: 22
    Overlay.modal: win.dimmer
    enter: Transition {}
    exit: Transition {}
    background: DialogBackground {}
    onOpened: forgetCancel.forceActiveFocus()

    Shortcut { sequences: ["C", "Alt+C"]; enabled: forgetDialog.opened; onActivated: forgetDialog.close() }
    Shortcut { sequences: ["R", "Alt+R"]; enabled: forgetDialog.opened; onActivated: forgetDialog.remove() }

    contentItem: ColumnLayout {
        spacing: 12
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            text: qsTr("Remove %1 from the library?").arg(forgetDialog.book.title || "")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: theme.colors.bright_foreground || theme.foreground
            font.pixelSize: Math.round(win.uiSize * 4 / 3)
            font.weight: Font.DemiBold
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            text: qsTr("Its highlights, notes and bookmarks go with it.")
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            Layout.topMargin: 14
            spacing: 8
            DialogButton {
                id: forgetCancel
                objectName: "forgetCancel"
                text: qsTr("Cancel")
                formattedText: qsTr("<u>C</u>ancel")
                KeyNavigation.tab: forgetRemove
                KeyNavigation.right: forgetRemove
                onClicked: forgetDialog.close()
            }
            DialogButton {
                id: forgetRemove
                objectName: "forgetRemove"
                primary: true
                text: qsTr("Remove")
                formattedText: qsTr("<u>R</u>emove")
                KeyNavigation.tab: forgetCancel
                KeyNavigation.left: forgetCancel
                onClicked: forgetDialog.remove()
            }
        }
    }
}
