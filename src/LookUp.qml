import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// A word looked up in a dictionary installed here; with none, it says so
// and offers to look online, which happens only when chosen.
Popup {
    id: lookup
    // The page has the keys again, not whatever had them before.
    onClosed: if (backend.open) win.giveKeysBack()
    objectName: "lookup"
    // There and gone at once, as in Plain and Folio.
    enter: Transition {}
    exit: Transition {}
    property string word: ""
    property string definition: ""
    property bool waiting: false
    function ask(text) {
        word = text
        definition = ""
        waiting = backend.canLookUp()
        open()
        if (waiting)
            backend.lookUp(text)
    }
    x: Math.round((win.width - width) / 2)
    y: win.height - height - 8
    width: Math.min(680, win.width - 32)
    modal: false
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: 20
    background: Rectangle {
        color: win.panel
        border.color: win.edge
        radius: theme.radius
    }
    Connections {
        target: backend
        function onLookedUp(word, definition) {
            if (word === lookup.word) {
                lookup.definition = definition
                lookup.waiting = false
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: 10
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            text: lookup.word
            font.family: prose.font.family
            font.pixelSize: Math.round(win.readingSize * 1.1)
            font.bold: true
            elide: Text.ElideRight
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(definitionText.implicitHeight, Math.round(win.height * 0.35))
            visible: lookup.definition !== ""
            Label {
                id: definitionText
                width: lookup.availableWidth
                text: lookup.definition
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
            }
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            visible: lookup.definition === ""
            color: win.muted
            wrapMode: Text.Wrap
            text: lookup.waiting ? qsTr("Looking up…")
                : backend.canLookUp() ? qsTr("The dictionary has nothing for this.")
                : qsTr("No dictionary is installed. sdcv with a StarDict dictionary, or dictd, gives definitions here.")
        }
        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: qsTr("Esc to close")
                color: win.muted
                font.pixelSize: Math.round(win.uiSize * 6 / 7)
            }
            DialogButton {
                text: qsTr("Look up online")
                onClicked: {
                    // The Wiktionary in the interface's language.
                    const code = String(translator.language || "en").toLowerCase()
                    const host = code === "zh-cn" || code === "zh-tw" ? "zh" : code === "pt-br" ? "pt" : code === "es-mx" ? "es" : code.split("-")[0]
                    Qt.openUrlExternally("https://" + host + ".wiktionary.org/wiki/" + encodeURIComponent(lookup.word.toLocaleLowerCase(Qt.locale())))
                    lookup.close()
                }
            }
        }
    }
}
