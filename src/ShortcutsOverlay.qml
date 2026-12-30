import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Popup {
    id: help
    // The page has the keys again, not whatever had them before.
    onClosed: if (backend.open) win.giveKeysBack()
    objectName: "help"
    // There and gone at once, as in Plain and Folio.
    enter: Transition {}
    exit: Transition {}

    // The shortcuts list's groups, each a title and its keys.
    readonly property var groups: [
        { title: qsTr("Reading"), keys: [
            { keys: "Space  PgDn", action: qsTr("Next page") },
            { keys: "Shift+Space  PgUp", action: qsTr("Previous page") },
            { keys: "→  ←", action: qsTr("Next or previous, as the book reads") },
            { keys: "↓ ↑  J K", action: qsTr("Next or previous page; scroll a PDF or comic") },
            { keys: "]  [  Home  End", action: qsTr("Next, previous, first or last section") },
            { keys: "S", action: qsTr("Reading settings: typeface, spacing, column") },
            { keys: "D", action: qsTr("One page, or two side by side") },
            { keys: "L", action: qsTr("Read aloud from this page, or pause") },
            { keys: "Shift+→  Shift+←", action: qsTr("Listening: on or back a sentence") },
            { keys: "<  >", action: qsTr("Listening: slower or faster") },
            { keys: "P", action: qsTr("Show time left, the page, or the percent read") },
            { keys: "A", action: qsTr("Change how pages turn") },
            { keys: "+  −  0", action: qsTr("Larger, smaller, or reset text and pages") },
            { keys: "F", action: qsTr("Full screen") } ] },
        { title: qsTr("Finding your way"), keys: [
            { keys: "T", action: qsTr("Contents") },
            { keys: "Ctrl+N", action: qsTr("Notebook: bookmarks, highlights and notes") },
            { keys: "G", action: qsTr("Skim the book, or go to a page") },
            { keys: "/  Ctrl+F", action: qsTr("Find in the book") },
            { keys: "N  Shift+N", action: qsTr("Next or previous match") },
            { keys: "Backspace", action: qsTr("Back after a jump; Shift+Backspace on again") },
            { keys: "Tab  Enter", action: qsTr("Choose a link or note on the page, and open it") } ] },
        { title: qsTr("Marking"), keys: [
            { keys: "B", action: qsTr("Bookmark the page, or remove its bookmark") },
            { keys: "H", action: qsTr("Highlight the words chosen; click one for a note or a color") },
            { keys: "Ctrl+C", action: qsTr("Copy the selected words") },
            { keys: "Delete", action: qsTr("Remove the selected mark, or just the note in Notes") },
            { keys: "Ctrl+Z", action: qsTr("Undo a removal in the notebook") },
            { keys: "Space  Shift+↑ ↓", action: qsTr("In the notebook: choose marks to copy; Ctrl+A for all") },
            { keys: "C", action: qsTr("In the notebook: copy as Markdown, those chosen or all") } ] },
        { title: qsTr("Comics and PDFs"), keys: [
            { keys: "W  I", action: qsTr("Fit to the width, tint like the theme") },
            { keys: "C", action: qsTr("Trim the white margins of a PDF's or comic's pages") },
            { keys: "V", action: qsTr("Read a comic panel by panel, or whole pages") },
            { keys: "R", action: qsTr("Read a comic or PDF right to left, as manga, or left to right") },
            { keys: "Ctrl+scroll", action: qsTr("Zoom a page around the pointer") } ] },
        { title: qsTr("Library"), keys: [
            { keys: "O", action: qsTr("Open a book or document") },
            { keys: "Space", action: qsTr("Hold to preview a book on the shelf") },
            { keys: "Enter  Delete", action: qsTr("Open or forget a book in the library") },
            { keys: "Home  End", action: qsTr("Shelf: the first or last book") },
            { keys: "PgUp  PgDn", action: qsTr("Shelf: a screen of shelves up or down") },
            { keys: "Ctrl+Z", action: qsTr("Put back the book just forgotten") },
            { keys: "/", action: qsTr("Search titles and authors") },
            { keys: "V", action: qsTr("Switch between shelves, grid and list") },
            { keys: "S", action: qsTr("Change the sort order") },
            { keys: "Tab", action: qsTr("Filter by reading progress") },
            { keys: "T", action: qsTr("Library: books, comics or documents, when it holds more than one") },
            { keys: "L", action: qsTr("Shelf: how the spines look") },
            { keys: "-  +  0  Z", action: qsTr("Shelf: a shelf more in view or a shelf fewer, the usual, or every shelf") },
            { keys: "M", action: qsTr("Library: mark a book finished, or not") },
            { keys: "Esc", action: qsTr("Back to the library") },
            { keys: "?  Q", action: qsTr("Show or hide the shortcuts; quit") } ] }
    ]
    // Put the current view first, even when the groups share two columns.
    readonly property var mainGroups: backend.open ? [groups[0], groups[4]] : [groups[4], groups[0]]
    readonly property var otherGroups: groups.slice(1, 4)
    readonly property var helpGroups: backend.open ? groups : [groups[4]].concat(groups.slice(0, 4))
    onAboutToShow: helpList.contentY = 0
    component HelpGroup: ColumnLayout {
        id: group
        required property var modelData
        Layout.alignment: Qt.AlignTop
        spacing: 5
        // Small capitals, as the contents names a book's parts.
        Label {
            text: group.modelData.title.toLocaleUpperCase()
            font.pixelSize: Math.round(win.uiSize * 0.8)
            font.letterSpacing: 1.2
            font.weight: Font.DemiBold
            color: win.muted
            bottomPadding: 2
        }
        GridLayout {
            columns: 2
            columnSpacing: 20
            rowSpacing: 3
            Repeater {
                model: group.modelData.keys
                // Keys in the first column, each a keycap as Folio
                // draws them; what they do in the second.
                delegate: Row {
                    required property var modelData
                    required property int index
                    Layout.row: index
                    Layout.column: 0
                    spacing: 4
                    Repeater {
                        model: parent.modelData.keys.split(/\s+/)
                        delegate: Rectangle {
                            required property string modelData
                            implicitWidth: Math.max(height, cap.implicitWidth + 12)
                            implicitHeight: Math.round(win.uiSize * 1.4)
                            radius: Math.min(4, theme.radius)
                            color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06)
                            border.color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.18)
                            Label {
                                id: cap
                                anchors.centerIn: parent
                                text: parent.modelData
                                font.family: win.mono
                                font.pixelSize: win.figureSize
                                color: theme.accent
                            }
                        }
                    }
                }
            }
            Repeater {
                model: group.modelData.keys
                delegate: Label {
                    required property var modelData
                    required property int index
                    Layout.row: index
                    Layout.column: 1
                    // On a narrow window a long line turns over instead of running off the card.
                    Layout.maximumWidth: Math.max(160, win.width - 300)
                    wrapMode: Text.WordWrap
                    text: modelData.action
                }
            }
        }
    }
    anchors.centerIn: Overlay.overlay
    modal: true
    Overlay.modal: win.dimmer
    focus: true
    // A modal popup keeps the window's shortcuts from the keys, so ? is
    // here again to put it away.
    Shortcut { sequence: "?"; enabled: help.opened; onActivated: help.close() }
    // And Escape, which the popup itself hears only while it has the focus.
    Shortcut { sequence: "Escape"; enabled: help.opened; onActivated: help.close() }
    padding: 24
    background: DialogBackground {}

    // The keys in groups, two columns of them on a wide window, one on a
    // narrow one, scrolling when even that doesn't fit.
    width: Math.min(win.width - 48, helpGrid.implicitWidth + leftPadding + rightPadding)
    height: Math.min(win.height - 32, helpGrid.implicitHeight + helpHeader.height + 12 + topPadding + bottomPadding)

    RowLayout {
        id: helpHeader
        anchors.left: parent.left
        anchors.right: parent.right
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignLeft
            text: qsTr("Keyboard shortcuts")
            color: theme.colors.bright_foreground || theme.foreground
            font.pixelSize: Math.round(win.uiSize * 4 / 3)
            font.weight: Font.DemiBold
        }
        Label {
            text: qsTr("Esc closes")
            color: win.muted
        }
    }

    Flickable {
        id: helpList
        anchors.fill: parent
        anchors.topMargin: helpHeader.height + 12
        // On a window too short for the whole list, the keys go through it.
        focus: true
        function scrollBy(distance) { contentY = Math.max(0, Math.min(Math.max(0, contentHeight - height), contentY + distance)) }
        Keys.onDownPressed: scrollBy(48)
        Keys.onUpPressed: scrollBy(-48)
        Keys.onSpacePressed: event => scrollBy(event.modifiers & Qt.ShiftModifier ? -height * 0.9 : height * 0.9)
        Keys.onPressed: event => {
            if (event.key === Qt.Key_PageDown) scrollBy(height * 0.9)
            else if (event.key === Qt.Key_PageUp) scrollBy(-height * 0.9)
            else if (event.key === Qt.Key_Home) scrollBy(-contentHeight)
            else if (event.key === Qt.Key_End) scrollBy(contentHeight)
            else if (event.key === Qt.Key_J) scrollBy(48)
            else if (event.key === Qt.Key_K) scrollBy(-48)
            else return
            event.accepted = true
        }
        contentWidth: helpGrid.implicitWidth
        contentHeight: helpGrid.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}

        // Two columns of groups on a wide window, each running on by
        // itself, so neither waits for the other's rows; one on a narrow one.
        GridLayout {
            id: helpGrid
            readonly property bool wide: win.width > 1100
            columns: wide ? 2 : 1
            columnSpacing: 40
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                spacing: 12
                Repeater {
                    model: helpGrid.wide ? help.mainGroups : help.helpGroups
                    delegate: HelpGroup {}
                }
            }
            ColumnLayout {
                Layout.alignment: Qt.AlignTop
                visible: helpGrid.wide
                spacing: 12
                Repeater {
                    model: helpGrid.wide ? help.otherGroups : []
                    delegate: HelpGroup {}
                }
            }
        }
    }
}
