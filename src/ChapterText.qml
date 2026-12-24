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
    // The end of a selection made with the mouse, or a click on a highlight.
    PointHandler {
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
                // While listening, a click takes the voice to the sentence.
                else if (win.speaker.active && !win.busy)
                    win.speaker.moveTo(chapter.positionAt(point.position.x, point.position.y))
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
