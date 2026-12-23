import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: notebook
    required property string typeface
    // As narrow as it may go: its filters on one line.
    readonly property real filtersWidth: {
        let w = leftPadding + rightPadding + 6 * (markChips.count - 1)
        for (let i = 0; i < markChips.count; i++) {
            const chip = markChips.itemAt(i)
            if (chip)
                w += chip.implicitWidth
        }
        return Math.ceil(w)
    }
    objectName: "notebook"
    // Which marks it lists: "all", "highlights", "notes" or "bookmarks".
    property string filter: "all"
    readonly property var filters: ["all", "highlights", "notes", "bookmarks"]
    function nextFilter() { filter = filters[(filters.indexOf(filter) + 1) % filters.length] }
    readonly property var marks: backend.notebook.filter(m =>
        filter === "all" || (filter === "bookmarks" ? m.kind === "bookmark"
                            : filter === "notes" ? m.kind === "highlight" && m.note !== ""
                            : m.kind === "highlight"))
    readonly property var currentMark: marks[noteList.currentIndex]
    function toggle() { visible ? close() : open() }
    anchors.centerIn: Overlay.overlay
    // Wider than the contents, for the words of a highlight and its
    // note; as tall as what it lists, up to most of the window. It grows
    // while open but never shrinks, so a filter listing less doesn't move it.
    width: Math.max(filtersWidth, Math.min(Math.round(win.uiSize * 30), win.width - 48))
    property real tallest: 0
    height: Math.min(Math.max(tallest, implicitHeight), Math.round(win.uiSize * 34), Math.round(win.height * 0.75))
    onImplicitHeightChanged: if (visible) tallest = Math.max(tallest, implicitHeight)
    modal: true
    focus: true
    padding: 12
    Overlay.modal: win.dimmer
    background: DialogBackground {}
    enter: Transition {}
    exit: Transition {}
    onAboutToShow: {
        tallest = implicitHeight
        noteList.currentIndex = 0
        noteList.forceActiveFocus()
    }
    onFilterChanged: noteList.currentIndex = 0
    onClosed: {
        backend.clearRemovals()
        win.giveKeysBack()
    }

    // A row: a bookmark or a highlight, gone to as the dialog closes.
    function choose(row) {
        const mark = marks[row]
        if (!mark)
            return
        close()
        if (mark.kind === "bookmark") {
            backend.goToBookmark(mark.index)
            Qt.callLater(win.restore)
        } else {
            backend.goToHighlight(mark.index)
        }
        win.hintBack()
    }
    function removeCurrent() {
        const mark = currentMark
        if (!mark)
            return
        const row = noteList.currentIndex
        if (mark.kind === "bookmark")
            backend.removeBookmark(mark.index)
        else if (filter === "notes")
            backend.removeNote(mark.index)
        else
            backend.removeHighlight(mark.index)
        noteList.currentIndex = Math.min(row, marks.length - 1)
        noteList.forceActiveFocus()
    }
    function undo() {
        backend.undoRemoval()
        noteList.forceActiveFocus()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 12
        Keys.onEscapePressed: notebook.close()
        Shortcut { sequence: "Ctrl+N"; enabled: notebook.opened; onActivated: notebook.close() }
        Shortcut { sequences: [StandardKey.Undo]; enabled: notebook.opened && backend.canUndoRemoval; onActivated: notebook.undo() }
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        // Which marks to list, as the library's filters are chosen.
        Flow {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                id: markChips
                model: [{ key: "all", label: qsTr("All") }, { key: "highlights", label: qsTr("Highlights") },
                        { key: "notes", label: qsTr("Notes") }, { key: "bookmarks", label: qsTr("Bookmarks") }]
                delegate: Rectangle {
                    id: markChip
                    required property var modelData
                    readonly property bool chosen: notebook.filter === modelData.key
                    implicitWidth: markChipLabel.implicitWidth + 14
                    implicitHeight: Math.round(win.uiSize * 1.9)
                    // Plain words, the chosen one in the accent: on the
                    // bare page a filled button would be the loudest thing.
                    color: "transparent"
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: modelData.label
                    Accessible.checked: chosen
                    Accessible.onPressAction: notebook.filter = modelData.key
                    Label {
                        id: markChipLabel
                        anchors.centerIn: parent
                        text: markChip.modelData.label
                        font.pixelSize: Math.round(win.uiSize * 6 / 7)
                        font.weight: markChip.chosen ? Font.DemiBold : Font.Normal
                        color: markChip.chosen ? win.accentInk : chipPointer.hovered ? theme.foreground : win.muted
                    }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        width: markChipLabel.implicitWidth
                        height: 2
                        color: theme.accent
                        visible: markChip.chosen
                    }
                    HoverHandler { id: chipPointer }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: notebook.filter = markChip.modelData.key
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: noteList.count === 0
            text: backend.notebook.length === 0
                  ? qsTr("No bookmarks or highlights yet. B marks the page; select words with the mouse to highlight them or write a note.")
                  : qsTr("Nothing of this kind yet.")
            color: win.muted
            wrapMode: Text.Wrap
        }
        ListView {
            id: noteList
            objectName: "notebookList"
            Accessible.name: qsTr("Notebook")
            Layout.fillWidth: true
            Layout.fillHeight: true
            implicitHeight: contentHeight
            visible: count > 0
            clip: true
            spacing: 4
            model: notebook.marks
            highlightMoveDuration: 0
            ScrollBar.vertical: ScrollBar {}
            Keys.onReturnPressed: if (currentIndex >= 0) notebook.choose(currentIndex)
            Keys.onEnterPressed: if (currentIndex >= 0) notebook.choose(currentIndex)
            Keys.onDeletePressed: event => { if (!event.isAutoRepeat) notebook.removeCurrent() }
            Keys.onTabPressed: notebook.nextFilter()
            Keys.onPressed: event => {
                if (win.moveList(noteList, event)) {
                    event.accepted = true
                } else if (event.key === Qt.Key_C && !(event.modifiers & Qt.ControlModifier)) {
                    backend.copyNotes()
                    win.say(qsTr("Copied as Markdown"))
                    event.accepted = true
                } else if (event.key === Qt.Key_E && !event.modifiers && backend.canSave) {
                    backend.pickNotesFolder()
                    event.accepted = true
                }
            }

            delegate: Rectangle {
                id: noteRow
                required property int index
                required property var modelData
                readonly property bool bookmark: modelData.kind === "bookmark"
                readonly property bool lit: (ListView.isCurrentItem && noteList.activeFocus) || notePointer.hovered
                readonly property color secondary: lit ? win.selectionInk : win.muted
                width: ListView.view.width
                height: highlightColumn.implicitHeight + 16
                radius: Math.min(4, theme.radius)
                color: lit ? theme.colors.selection : "transparent"
                Accessible.role: Accessible.ListItem
                Accessible.selected: ListView.isCurrentItem
                Accessible.name: (noteRow.bookmark ? qsTr("Bookmark: %1").arg(noteRow.modelData.text) : noteRow.modelData.text)
                                 + (noteRow.modelData.note ? ". " + qsTr("Note: %1").arg(noteRow.modelData.note) : "")
                Accessible.onPressAction: notebook.choose(noteRow.index)

                // A highlight's color down its side; a bookmark's ribbon.
                Rectangle {
                    visible: !noteRow.bookmark
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.margins: 8
                    width: 3
                    color: win.highlightInk(noteRow.modelData.color)
                }
                Canvas {
                    visible: noteRow.bookmark
                    anchors.left: parent.left
                    anchors.leftMargin: 6
                    anchors.top: parent.top
                    anchors.topMargin: 9
                    width: 8
                    height: 13
                    readonly property color ink: noteRow.lit ? win.selectedAccent : win.accentInk
                    onInkChanged: requestPaint()
                    onPaint: {
                        const g = getContext("2d")
                        g.reset()
                        g.fillStyle = ink
                        g.beginPath()
                        g.moveTo(0, 0)
                        g.lineTo(width, 0)
                        g.lineTo(width, height)
                        g.lineTo(width / 2, height - 3)
                        g.lineTo(0, height)
                        g.closePath()
                        g.fill()
                    }
                }
                ColumnLayout {
                    id: highlightColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: 22
                    anchors.rightMargin: 12
                    spacing: 3
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignLeft
                        text: noteRow.modelData.chapter
                        color: noteRow.secondary
                        font.pixelSize: Math.round(win.uiSize * 6 / 7)
                        elide: Text.ElideRight
                        // A PDF's bookmark is its page's name already.
                        visible: text !== "" && text !== noteRow.modelData.text
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignLeft
                        text: noteRow.modelData.text
                        visible: text !== ""
                        font.family: notebook.typeface
                        // A bookmark's page begins with these words; a highlight is them.
                        color: noteRow.bookmark || noteRow.lit ? noteRow.secondary : theme.foreground
                        wrapMode: Text.Wrap
                        maximumLineCount: noteRow.bookmark ? 2 : 3
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignLeft
                        visible: noteRow.modelData.note !== ""
                        text: noteRow.modelData.note
                        color: noteRow.secondary
                        font.italic: true
                        wrapMode: Text.Wrap
                        maximumLineCount: 4
                        elide: Text.ElideRight
                    }
                }
                HoverHandler {
                    id: notePointer
                    cursorShape: Qt.PointingHandCursor
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: notebook.choose(noteRow.index)
                }
            }
        }
        Item {
            Layout.fillHeight: true
            visible: !noteList.visible
        }
        // Del removes the mark chosen; only the way to take that back is shown.
        RowLayout {
            Layout.fillWidth: true
            visible: backend.canUndoRemoval || (backend.notebook.length > 0 && backend.canSave)
            // Where the notes are also kept, or the way to have them kept somewhere.
            Label {
                objectName: "notesFolder"
                Layout.fillWidth: true
                visible: backend.canSave
                horizontalAlignment: Text.AlignLeft
                textFormat: Text.PlainText
                text: (backend.notesFolder === "" ? qsTr("Save notes to a folder…") : qsTr("Saved in %1").arg(backend.notesFolder)) + "  (E)"
                font.pixelSize: Math.round(win.uiSize * 6 / 7)
                color: folderArea.containsMouse ? theme.foreground : win.muted
                elide: Text.ElideMiddle
                MouseArea {
                    id: folderArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: backend.pickNotesFolder()
                }
            }
            Button {
                objectName: "undoRemoval"
                visible: backend.canUndoRemoval
                flat: true
                focusPolicy: Qt.NoFocus
                text: qsTr("Undo") + "  (Ctrl+Z)"
                onClicked: notebook.undo()
            }
        }
    }
}
