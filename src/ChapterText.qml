import QtQuick

// A flowing book's chapter, in the theme's colors and the reading text size.
// Read-only, but its words can be selected. The window has one for the page
// being read and, for a book open at two pages, another for the page beside
// it. Both are set alike, so a place in the text is at the same point of each.
TextEdit {
    id: chapter
    readOnly: true
    selectByMouse: !touchSelecting
    persistentSelection: true
    // Never the keyboard's: the keys turn pages.
    activeFocusOnPress: false
    wrapMode: TextEdit.Wrap
    textFormat: backend.textFormat
    baseUrl: backend.baseUrl
    font.pixelSize: win.readingSize
    font.family: backend.typefaceFamily
    color: theme.foreground
    selectionColor: win.proseAgain ? Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.996) : theme.accent
    selectedTextColor: theme.accentForeground

    readonly property real paragraphGap: Math.round(win.readingSize * 0.75)
    function typeset() { backend.typeset(textDocument, win.lineHeight, paragraphGap, backend.justify) }
    onTextChanged: {
        backend.loadImages(textDocument)
        typeset()
        win.paintHighlights()
    }
    onParagraphGapChanged: typeset()
    Connections {
        target: backend
        function onSettingsChanged() { chapter.typeset() }
    }

    onSelectionStartChanged: win.matchSelection(chapter)
    onSelectionEndChanged: win.matchSelection(chapter)
    // The end of a selection made with the mouse, or a click on a highlight.
    PointHandler {
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        acceptedButtons: Qt.LeftButton
        onPointChanged: if (active) win.dragAcross(chapter, point.scenePosition)
        onActiveChanged: {
            if (active)
                return
            win.endDrag()
            if (chapter.selectedText.trim() !== "" && !win.chosenLink && !win.finding) {
                win.showSelectionBar(-1)
            } else if (chapter.selectedText === "" && chapter.hoveredLink === "") {
                const at = backend.highlightAt(chapter.positionAt(point.position.x, point.position.y))
                if (at >= 0)
                    win.showSelectionBar(at)
            }
        }
    }
    HoverHandler {
        cursorShape: chapter.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor
        onPointChanged: win.hoverHighlight(point.position)
        onHoveredChanged: if (!hovered) win.hoverHighlight(null)
    }
    // Press-and-hold on a word to begin a touch selection, then drag across
    // lines or paragraphs to extend it; lifting the finger opens the highlight
    // bar. Quick vertical swipes still turn pages via the DragHandler below.
    property bool touchSelecting: false
    property int touchAnchorStart: 0
    property int touchAnchorEnd: 0
    property point touchStart: Qt.point(0, 0)
    property bool touchMoved: false
    Timer {
        id: touchHold
        interval: 350
        onTriggered: {
            if (!touchSelect.active)
                return
            chapter.touchSelecting = true
            const pos = chapter.positionAt(touchSelect.point.position.x, touchSelect.point.position.y)
            chapter.cursorPosition = pos
            chapter.selectWord()
            if (chapter.selectionStart === chapter.selectionEnd && chapter.length > 0) {
                const start = Math.min(pos, chapter.length - 1)
                chapter.select(start, start + 1)
            }
            chapter.touchAnchorStart = chapter.selectionStart
            chapter.touchAnchorEnd = chapter.selectionEnd
        }
    }
    PointHandler {
        id: touchSelect
        acceptedDevices: PointerDevice.TouchScreen
        onActiveChanged: {
            if (active) {
                chapter.touchSelecting = false
                chapter.touchMoved = false
                chapter.touchStart = point.position
                touchHold.restart()
                return
            }
            touchHold.stop()
            if (chapter.touchSelecting) {
                chapter.touchSelecting = false
                win.endDrag()
                if (chapter.selectedText.trim() !== "" && !win.chosenLink && !win.finding)
                    win.showSelectionBar(-1)
            } else if (!chapter.touchMoved && chapter.hoveredLink === "") {
                const at = backend.highlightAt(chapter.positionAt(point.position.x, point.position.y))
                if (at >= 0) {
                    chapter.deselect()
                    win.showSelectionBar(at)
                } else if (chapter.selectedText !== "") {
                    chapter.deselect()
                }
            }
        }
        onPointChanged: {
            if (!active)
                return
            if (!chapter.touchSelecting) {
                if (Math.hypot(point.position.x - chapter.touchStart.x, point.position.y - chapter.touchStart.y) > 16) {
                    chapter.touchMoved = true
                    touchHold.stop()
                }
                return
            }
            const pos = chapter.positionAt(point.position.x, point.position.y)
            if (pos < chapter.touchAnchorStart)
                chapter.select(pos, chapter.touchAnchorEnd)
            else if (pos > chapter.touchAnchorEnd)
                chapter.select(chapter.touchAnchorStart, pos)
            else
                chapter.select(chapter.touchAnchorStart, chapter.touchAnchorEnd)
            win.dragAcross(chapter, point.scenePosition)
        }
    }
    onLinkActivated: link => win.openLink(link)
    onLinkHovered: link => win.hoverLink(link)
}
