import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// A note on a highlight: Ctrl+Enter keeps it, Escape leaves it as it was.
Popup {
    id: noteEditor
    // The page has the keys again, not whatever had them before.
    onClosed: if (backend.open) win.giveKeysBack()
    objectName: "noteEditor"
    // There and gone at once, as in Plain and Folio.
    enter: Transition {}
    exit: Transition {}
    property int index: -1
    function edit(at) {
        index = at
        noteInput.text = at >= 0 && at < backend.highlights.length ? backend.highlights[at].note : ""
        open()
    }
    function keep() {
        backend.setHighlightNote(index, noteInput.text)
        close()
    }
    anchors.centerIn: Overlay.overlay
    width: Math.min(560, win.width - 64)
    modal: true
    // A click beside it doesn't close it: a note half written would go with it.
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: win.dimmer
    focus: true
    padding: 20
    background: DialogBackground {}
    onAboutToShow: noteInput.forceActiveFocus()
    Shortcut { sequence: "Alt+C"; enabled: noteEditor.opened; onActivated: noteEditor.close() }
    Shortcut { sequence: "Alt+K"; enabled: noteEditor.opened; onActivated: noteEditor.keep() }

    contentItem: ColumnLayout {
        spacing: 12
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            text: noteEditor.index >= 0 && noteEditor.index < backend.highlights.length
                  ? backend.highlights[noteEditor.index].text : ""
            font.family: prose.font.family
            font.italic: true
            color: win.muted
            wrapMode: Text.Wrap
            maximumLineCount: 4
            elide: Text.ElideRight
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(win.uiSize * 9)
            TextArea {
                id: noteInput
                objectName: "noteInput"
                placeholderText: qsTr("Your note")
                wrapMode: TextEdit.Wrap
                Material.roundedScale: theme.radius
                Keys.onPressed: event => {
                    if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && (event.modifiers & Qt.ControlModifier)) {
                        noteEditor.keep()
                        event.accepted = true
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: qsTr("Ctrl+Enter to keep  ·  Esc to cancel")
                color: win.muted
                font.pixelSize: Math.round(win.uiSize * 6 / 7)
            }
            // Alt and the underlined letter press them: the bare letter is
            // the note's.
            DialogButton {
                text: qsTr("Cancel")
                formattedText: qsTr("<u>C</u>ancel")
                onClicked: noteEditor.close()
            }
            DialogButton {
                primary: true
                text: qsTr("Keep")
                formattedText: qsTr("<u>K</u>eep")
                onClicked: noteEditor.keep()
            }
        }
    }
}
