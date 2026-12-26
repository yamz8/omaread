import QtQuick

// What the voice is saying, marked on the page: the sentence in a pale wash,
// and over it the word, which glides from one to the next along the line. It
// lies under the text, so the letters stay as sharp and dark as ever.
Item {
    id: marks
    required property var prose
    readonly property var speaker: backend.speaker
    // A highlight's color covers what lies under the text, so there the word
    // is underlined instead, by a line the window draws over it.
    readonly property bool covered: {
        void backend.highlights
        return visible && speaker.wordStart >= 0 && backend.highlightAt(speaker.wordStart) >= 0
    }
    readonly property alias word: word
    // Counted up whenever the text is set anew, so the marks find their places again.
    property int layout: 0

    x: prose.x
    y: prose.y
    width: prose.width
    height: prose.height
    visible: speaker.active && !backend.paged

    // As strong as the mark can be with the text on it still read at 4.5:1.
    function wash(most) {
        const c = theme.accent
        for (let a = most; a > 0.08; a -= 0.03) {
            const laid = Qt.tint(theme.background, Qt.rgba(c.r, c.g, c.b, a))
            if (win.contrast(theme.foreground, laid) >= 4.5)
                return Qt.rgba(c.r, c.g, c.b, a)
        }
        return Qt.rgba(c.r, c.g, c.b, 0.08)
    }

    // One shape for the sentence, not a strip to a line: each line's wash
    // reaches down to the next one's.
    function joined(rects) {
        return rects.map((r, i) => {
            const next = i + 1 < rects.length ? rects[i + 1].y - r.y : 0
            return Qt.rect(r.x, r.y, r.width, next > 0 && next < r.height * 2 ? next : r.height)
        })
    }
    Repeater {
        id: sentence
        model: {
            void marks.layout
            return marks.visible ? marks.joined(backend.lineRects(marks.prose.textDocument, marks.speaker.sentenceStart, marks.speaker.sentenceEnd)) : []
        }
        delegate: Rectangle {
            id: line
            required property rect modelData
            required property int index
            readonly property real round: Math.min(4, theme.radius)
            objectName: "sentenceMark"
            x: modelData.x - 5
            y: modelData.y
            width: modelData.width + 10
            height: modelData.height
            topLeftRadius: index === 0 ? round : 0
            topRightRadius: index === 0 ? round : 0
            bottomLeftRadius: index === sentence.count - 1 ? round : 0
            bottomRightRadius: index === sentence.count - 1 ? round : 0
            color: marks.wash(theme.light ? 0.13 : 0.16)
            NumberAnimation on opacity { from: 0; to: 1; duration: 160; easing.type: Easing.OutQuad }
        }
    }

    Rectangle {
        id: word
        objectName: "wordMark"
        readonly property rect place: {
            void marks.layout
            const rects = marks.visible ? backend.lineRects(marks.prose.textDocument, marks.speaker.wordStart, marks.speaker.wordEnd) : []
            return rects.length > 0 ? rects[0] : Qt.rect(0, 0, 0, 0)
        }
        // Along a line it glides; to another line it's simply there.
        property bool gliding: false
        onPlaceChanged: {
            gliding = place.width > 0 && width > 6 && Math.abs(place.y - y) < 2
            x = place.x - 3
            y = place.y
            width = place.width + 6
            height = place.height
        }
        visible: place.width > 0
        radius: Math.min(4, theme.radius)
        color: marks.wash(theme.light ? 0.38 : 0.5)
        opacity: marks.speaker.state === "waking" ? 0.5 : 1
        Behavior on x { enabled: word.gliding; NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
        Behavior on width { enabled: word.gliding; NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
    }
}
