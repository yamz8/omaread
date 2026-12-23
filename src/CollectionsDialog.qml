import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The reader's own collections: which ones the book chosen is in, and which
// the library shows. Space puts the book in or takes it out, Enter shows a
// collection, N names a new one, F2 renames and Delete removes one. The
// books in it stay in the library.
Popup {
    id: collectionsDialog
    objectName: "collectionsDialog"
    property string path: ""
    readonly property var book: backend.library.find(b => b.path === path) || null
    // The collection being renamed, or none for a new one.
    property string renaming: ""
    property bool taken: false
    function ask(entry) { path = entry ? entry.path : ""; open() }

    anchors.centerIn: Overlay.overlay
    width: Math.min(Math.round(win.uiSize * 30), win.width - 48)
    modal: true
    focus: true
    padding: 16
    // Out of the name field first, then away.
    closePolicy: nameField.activeFocus ? Popup.CloseOnPressOutside : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Overlay.modal: win.dimmer
    enter: Transition {}
    exit: Transition {}
    background: DialogBackground {}
    onAboutToShow: {
        renaming = ""
        taken = false
        nameField.text = ""
        list.currentIndex = Math.max(0, list.names.indexOf(backend.libraryCollection))
        // With none yet, straight to naming the first.
        backend.collections.length === 0 ? nameField.forceActiveFocus() : list.forceActiveFocus()
    }

    function toggle(name) {
        if (book && name !== "")
            backend.setInCollection(path, name, !book.collections.includes(name))
    }
    function show(name) {
        close()
        win.showCollection(name)
    }
    function rename(name) {
        if (name === "")
            return
        renaming = name
        nameField.text = name
        nameField.selectAll()
        nameField.forceActiveFocus()
    }
    function remove(name) {
        if (name === "")
            return
        const at = list.currentIndex
        win.removeCollection(name)
        list.currentIndex = Math.min(at, list.count - 1)
    }
    function leaveField() {
        renaming = ""
        taken = false
        nameField.text = ""
        list.forceActiveFocus()
    }
    function commit() {
        const name = nameField.text.trim().replace(/\s+/g, " ")
        if (name === "")
            return leaveField()
        if (!(renaming !== "" ? backend.renameCollection(renaming, name) : backend.addCollection(name))) {
            taken = true
            return
        }
        // A new one is made for the book chosen.
        const at = backend.collections.findIndex(c => c.toLowerCase() === name.toLowerCase())
        if (renaming === "" && book)
            backend.setInCollection(path, backend.collections[at >= 0 ? at : backend.collections.length - 1], true)
        leaveField()
        list.currentIndex = at >= 0 ? at + 1 : list.count - 1
    }

    contentItem: ColumnLayout {
        spacing: 10
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            text: qsTr("Collections")
            color: theme.colors.bright_foreground || theme.foreground
            font.pixelSize: Math.round(win.uiSize * 4 / 3)
            font.weight: Font.DemiBold
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            visible: collectionsDialog.book !== null
            text: collectionsDialog.book ? collectionsDialog.book.title : ""
            textFormat: Text.PlainText
            color: win.muted
            elide: Text.ElideRight
        }
        ListView {
            id: list
            objectName: "collectionList"
            readonly property var names: [""].concat(backend.collections)
            readonly property int rowHeight: Math.round(win.uiSize * 2.6)
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, rowHeight * 9, Math.round(win.height * 0.5))
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            highlightMoveDuration: 0
            model: names
            ScrollBar.vertical: ScrollBar {}
            Keys.onReturnPressed: collectionsDialog.show(names[currentIndex] || "")
            Keys.onEnterPressed: collectionsDialog.show(names[currentIndex] || "")
            Keys.onSpacePressed: collectionsDialog.toggle(names[currentIndex] || "")
            Keys.onDeletePressed: event => { if (!event.isAutoRepeat) collectionsDialog.remove(names[currentIndex] || "") }
            Keys.onPressed: event => {
                if (win.moveList(list, event)) {
                    event.accepted = true
                } else if (event.key === Qt.Key_N && !event.modifiers) {
                    nameField.forceActiveFocus()
                    event.accepted = true
                } else if (event.key === Qt.Key_F2) {
                    collectionsDialog.rename(names[currentIndex] || "")
                    event.accepted = true
                } else if (event.key === Qt.Key_C && !event.modifiers) {
                    collectionsDialog.close()
                    event.accepted = true
                }
            }
            delegate: Rectangle {
                id: row
                required property int index
                required property string modelData
                readonly property bool every: modelData === ""
                readonly property bool holds: !every && collectionsDialog.book !== null && collectionsDialog.book.collections.includes(modelData)
                readonly property bool lit: ListView.isCurrentItem && list.activeFocus
                width: ListView.view.width
                height: list.rowHeight
                radius: Math.min(4, theme.radius)
                color: lit ? theme.colors.selection : rowPointer.hovered ? Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06) : "transparent"
                Accessible.role: Accessible.ListItem
                Accessible.name: rowName.text
                Accessible.onPressAction: collectionsDialog.show(modelData)
                HoverHandler { id: rowPointer }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: collectionsDialog.show(row.modelData)
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 14
                    spacing: 10
                    // In it or not: a click here changes that, and shows nothing else.
                    Rectangle {
                        implicitWidth: Math.round(win.uiSize * 1.3)
                        implicitHeight: implicitWidth
                        radius: Math.min(3, theme.radius)
                        opacity: row.every || collectionsDialog.book === null ? 0 : 1
                        color: row.holds ? theme.accent : "transparent"
                        border.color: row.holds ? theme.accent : row.lit ? win.selectionInk : win.muted
                        Accessible.role: Accessible.CheckBox
                        Accessible.name: row.modelData
                        Accessible.checked: row.holds
                        Label {
                            anchors.centerIn: parent
                            visible: row.holds
                            text: "✓"
                            color: theme.accentForeground
                            font.pixelSize: Math.round(win.uiSize * 0.9)
                        }
                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -6
                            enabled: parent.opacity > 0
                            cursorShape: Qt.PointingHandCursor
                            onClicked: { list.currentIndex = row.index; collectionsDialog.toggle(row.modelData) }
                        }
                    }
                    Label {
                        id: rowName
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignLeft
                        text: row.every ? qsTr("All books") : row.modelData
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: row.lit ? win.selectionInk : theme.foreground
                        font.weight: backend.libraryCollection === row.modelData ? Font.DemiBold : Font.Normal
                    }
                    Label {
                        text: win.number(row.every ? backend.library.length
                                                   : backend.library.filter(b => b.collections.includes(row.modelData)).length)
                        font.family: win.mono
                        font.pixelSize: win.figureSize
                        color: row.lit ? win.selectionInk : win.muted
                    }
                }
            }
        }
        TextField {
            id: nameField
            objectName: "collectionName"
            Layout.fillWidth: true
            implicitHeight: Math.round(win.uiSize * 2.4)
            topPadding: 0
            bottomPadding: 0
            leftPadding: 10
            rightPadding: 10
            verticalAlignment: TextInput.AlignVCenter
            maximumLength: 60
            Accessible.name: nameHint.text
            background: Rectangle {
                radius: Math.min(4, theme.radius)
                color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.07)
            }
            Label {
                id: nameHint
                anchors.fill: parent
                anchors.leftMargin: 10
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignLeft
                visible: nameField.text === "" && nameField.preeditText === ""
                text: qsTr("New collection")
                color: win.muted
            }
            onTextEdited: collectionsDialog.taken = false
            Keys.onReturnPressed: collectionsDialog.commit()
            Keys.onEnterPressed: collectionsDialog.commit()
            Keys.onEscapePressed: collectionsDialog.leaveField()
            Keys.onUpPressed: collectionsDialog.leaveField()
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            text: collectionsDialog.taken ? qsTr("There is a collection of that name already.")
                : nameField.activeFocus ? qsTr("Enter to keep the name  ·  Esc to go back")
                : collectionsDialog.book ? qsTr("Space in or out  ·  Enter show  ·  N new  ·  F2 rename  ·  Del remove")
                : qsTr("Enter show  ·  N new  ·  F2 rename  ·  Del remove")
            color: collectionsDialog.taken ? win.problemColor : win.muted
            font.pixelSize: Math.round(win.uiSize * 6 / 7)
        }
    }
}
