import QtQuick
import QtQuick.Window

// One page of a paged book: the drawn page, the search matches and links on
// it, and an area dragged across it to copy its words.
Item {
    id: sheet
    Accessible.role: Accessible.Graphic
    Accessible.name: qsTr("Page %1").arg(page + 1)

    required property int page
    // "/<background>/<foreground>" to color the page like the theme, or "".
    required property string tint
    required property color highlight
    // The area dragged across the page, as fractions of it; empty for none.
    property rect selected: Qt.rect(0, 0, 0, 0)
    readonly property bool hasSelection: selected.width > 0 && selected.height > 0
    // In panel view, the panel being read, as fractions of the page: the rest
    // of the page is dimmed around it. Empty for none.
    property rect spotlight: Qt.rect(0, 0, 0, 0)
    // The part of the page shown, as fractions of it: all of it, or only its
    // content when the white margins are trimmed.
    property rect crop: Qt.rect(0, 0, 1, 1)
    clip: crop.width < 1 || crop.height < 1
    readonly property bool drawn: image.status === Image.Ready

    // A link on the page: another page of the book, or a web address.
    signal follow(int target, string url)
    // A new drag began here, so other pages let go of theirs.
    signal selectionStarted()
    // A drag ended with an area marked, or a click landed on a highlight.
    signal selectionMade(rect area)
    signal highlightClicked(int index)
    signal tapped(real x, real y, double pressedAt)
    // The highlights' colors, by name, as the window paints them.
    property var highlightColors: ({})

    function clearSelection() { selected = Qt.rect(0, 0, 0, 0) }

    // The whole page, placed so the part shown fills the sheet; what is drawn
    // on it is placed as fractions of the whole page, as the book gives them.
    Item {
        id: full
        x: -sheet.crop.x * width
        y: -sheet.crop.y * height
        width: sheet.width / sheet.crop.width
        height: sheet.height / sheet.crop.height

        Rectangle {
            anchors.fill: parent
            color: "white"
            visible: image.status !== Image.Ready
            opacity: 0.08
        }

        Image {
            id: image
            objectName: "pageImage"
            anchors.fill: parent
            source: sheet.page < 0 ? "" : "image://omaread/page/" + backend.bookId + "/" + sheet.page + sheet.tint
            // Qt asks for this times the window's scale: the pixels the page covers.
            sourceSize: Qt.size(Math.round(width), Math.round(height))
            asynchronous: true
            retainWhileLoading: true
            fillMode: Image.PreserveAspectFit
        }

        // Dragging marks words to copy; a plain click lets go of them.
        MouseArea {
            anchors.fill: parent
            preventStealing: true
            cursorShape: Qt.IBeamCursor
            property point start
            onPressed: mouse => {
                if (mouse.source !== Qt.MouseEventNotSynthesized) {
                    mouse.accepted = false
                    return
                }
                start = Qt.point(mouse.x, mouse.y)
                sheet.clearSelection()
                sheet.selectionStarted()
            }
            onReleased: mouse => {
                if (sheet.hasSelection) {
                    sheet.selectionMade(sheet.selected)
                    return
                }
                // A click, not a drag: on a link it follows it. The links take
                // no presses of their own, so a drag can begin on one, as
                // across the lines of a contents page.
                const x = mouse.x / full.width, y = mouse.y / full.height
                const link = backend.links.find(l => l.page === sheet.page && x >= l.x && x <= l.x + l.width
                                                     && y >= l.y && y <= l.y + l.height)
                if (link) {
                    sheet.follow(link.target, link.url)
                    return
                }
                const at = backend.pageHighlightAt(sheet.page, x, y)
                if (at >= 0)
                    sheet.highlightClicked(at)
            }
            onPositionChanged: mouse => {
                const x = Math.max(0, Math.min(start.x, mouse.x)), y = Math.max(0, Math.min(start.y, mouse.y))
                const right = Math.min(width, Math.max(start.x, mouse.x)), bottom = Math.min(height, Math.max(start.y, mouse.y))
                if (right - x > 3 && bottom - y > 3)
                    sheet.selected = Qt.rect(x / width, y / height, (right - x) / width, (bottom - y) / height)
            }
        }

        // Touch taps on a page follow links, open highlights, clear an active
        // selection on either page of a spread, or turn pages / toggle controls.
        TapHandler {
            acceptedDevices: PointerDevice.TouchScreen
            gesturePolicy: TapHandler.DragThreshold
            property bool hadSelection: false
            property bool hadPopup: false
            property double pressedAt: 0
            onPressedChanged: {
                if (pressed) {
                    hadSelection = win.hasPageSelection()
                    hadPopup = win.popupOpen || win.popupClosedThisEvent
                    pressedAt = Date.now()
                }
            }
            onTapped: point => {
                if (win.lastGestureAt >= pressedAt || hadPopup || win.popupOpen || win.popupClosedThisEvent
                    || (Date.now() - pressedAt) >= 450)
                    return
                if (hadSelection) {
                    win.clearSelections()
                    return
                }
                const p = point.position
                const x = p.x / full.width, y = p.y / full.height
                const link = backend.links.find(l => l.page === sheet.page && x >= l.x && x <= l.x + l.width
                                                     && y >= l.y && y <= l.y + l.height)
                if (link) {
                    sheet.follow(link.target, link.url)
                    return
                }
                const at = backend.pageHighlightAt(sheet.page, x, y)
                if (at >= 0) {
                    sheet.highlightClicked(at)
                    return
                }
                const inSheet = full.mapToItem(sheet, p.x, p.y)
                sheet.tapped(inSheet.x, inSheet.y, pressedAt)
            }
        }

        Rectangle {
            visible: sheet.hasSelection
            x: sheet.selected.x * full.width
            y: sheet.selected.y * full.height
            width: sheet.selected.width * full.width
            height: sheet.selected.height * full.height
            color: Qt.rgba(sheet.highlight.r, sheet.highlight.g, sheet.highlight.b, 0.18)
            border.color: sheet.highlight
        }

        // Highlights on the page, under its search matches.
        Repeater {
            model: backend.highlights.filter(h => h.section === sheet.page && h.width > 0)
            delegate: Rectangle {
                required property var modelData
                x: modelData.x * full.width
                y: modelData.y * full.height
                width: modelData.width * full.width
                height: modelData.height * full.height
                color: sheet.highlightColors[modelData.color] || "yellow"
                opacity: 0.38
            }
        }

        Repeater {
            model: backend.pageHits.filter(hit => hit.page === sheet.page)
            delegate: Rectangle {
                required property var modelData
                x: modelData.x * full.width - 2
                y: modelData.y * full.height - 2
                width: modelData.width * full.width + 4
                height: modelData.height * full.height + 4
                radius: Math.min(2, theme.radius)
                color: Qt.rgba(sheet.highlight.r, sheet.highlight.g, sheet.highlight.b, modelData.current ? 0.45 : 0.2)
                border.color: modelData.current ? sheet.highlight : "transparent"
            }
        }

        Repeater {
            model: backend.links.filter(link => link.page === sheet.page)
            delegate: Item {
                required property var modelData
                x: modelData.x * full.width
                y: modelData.y * full.height
                width: modelData.width * full.width
                height: modelData.height * full.height
                HoverHandler { cursorShape: Qt.PointingHandCursor }
            }
        }

        // Everything but the panel being read, dimmed in the window's color.
        Item {
            id: shade
            anchors.fill: parent
            visible: sheet.spotlight.width > 0
            readonly property real edgeLeft: sheet.spotlight.x * full.width
            readonly property real edgeTop: sheet.spotlight.y * full.height
            readonly property real edgeRight: (sheet.spotlight.x + sheet.spotlight.width) * full.width
            readonly property real edgeBottom: (sheet.spotlight.y + sheet.spotlight.height) * full.height
            Repeater {
                model: [Qt.rect(0, 0, 1, 0), Qt.rect(0, 1, 1, 0), Qt.rect(0, 2, 0, 0), Qt.rect(1, 2, 0, 0)]
                delegate: Rectangle {
                    required property var modelData
                    x: modelData.y === 2 ? (modelData.x === 0 ? 0 : shade.edgeRight) : 0
                    y: modelData.y === 0 ? 0 : modelData.y === 1 ? shade.edgeBottom : shade.edgeTop
                    width: modelData.y === 2 ? (modelData.x === 0 ? shade.edgeLeft : full.width - shade.edgeRight) : full.width
                    height: modelData.y === 0 ? shade.edgeTop : modelData.y === 1 ? full.height - shade.edgeBottom : shade.edgeBottom - shade.edgeTop
                    color: theme.background
                    opacity: 0.82
                }
            }
        }
    }
}
