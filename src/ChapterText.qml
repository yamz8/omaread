import QtQuick

// A flowing book's chapter, in the theme's colors and the reading text size.
// Read-only, but its words can be selected. The window has one for the page
// being read and, for a book open at two pages, another for the page beside
// it. Both are set alike, so a place in the text is at the same point of each.
TextEdit {
    id: chapter
    readOnly: true
    selectByMouse: true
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
    // The end of a selection made with the mouse, a click on a highlight, or
    // a touchscreen tap to turn the page or toggle controls.
    PointHandler {
        acceptedButtons: Qt.LeftButton
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad | PointerDevice.TouchScreen | PointerDevice.Stylus
        property bool hadSelection: false
        property bool hadPopup: false
        property bool moved: false
        property bool touchPress: false
        property double pressedAt: 0
        onPointChanged: {
            if (!active)
                return
            if (Math.hypot(point.position.x - point.pressPosition.x, point.position.y - point.pressPosition.y) > 10)
                moved = true
            win.dragAcross(chapter, point.scenePosition)
        }
        onActiveChanged: {
            if (active) {
                touchPress = !!(point.device && point.device.type === PointerDevice.TouchScreen)
                hadSelection = prose.selectedText !== "" || facing.selectedText !== ""
                hadPopup = win.popupOpen || win.popupClosedThisEvent
                moved = false
                pressedAt = Date.now()
                return
            }
            win.endDrag()
            if (chapter.selectedText.trim() !== "" && !win.chosenLink && !win.finding) {
                win.showSelectionBar(-1)
            } else if (chapter.selectedText === "" && chapter.hoveredLink === ""
                       && chapter.linkAt(point.position.x, point.position.y) === "") {
                const at = backend.highlightAt(chapter.positionAt(point.position.x, point.position.y))
                if (at >= 0) {
                    win.showSelectionBar(at)
                } else if (touchPress && !moved && !hadSelection && !hadPopup
                           && !win.popupOpen && !win.popupClosedThisEvent
                           && win.reading && (Date.now() - pressedAt) < 450 && win.lastGestureAt < pressedAt) {
                    const inView = chapter.mapToItem(view, point.position.x, point.position.y)
                    win.handleReaderTap(inView.x, view.width)
                }
            }
        }
    }
    HoverHandler {
        cursorShape: chapter.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor
        onPointChanged: win.hoverHighlight(point.position)
        onHoveredChanged: if (!hovered) win.hoverHighlight(null)
    }
    onLinkActivated: link => win.openLink(link)
    onLinkHovered: link => win.hoverLink(link)
}
