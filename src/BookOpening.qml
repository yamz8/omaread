import QtQuick

// A book taken off the shelf and opened: it comes out from where it stood,
// turning to show its cover as it comes to the middle, the cover swings
// open on the page the book opens at, and that page grows into the window
// until it is the window. The book opens as the cover does, so its loading
// is hidden in the motion.
Item {
    id: opening

    readonly property bool running: motion.running || waiting || unfold.running || closing
    // Held still in the middle while the book loads and is laid out, which
    // can stop the window a moment: a pause on a still book, not a stutter.
    property bool waiting: false
    property var book: ({})
    // The cover's place in the window, square on, and how far it was
    // turned away on the shelf: where the book starts from.
    property rect from: Qt.rect(0, 0, 0, 0)
    property real fromAngle: 0
    // The reading view, drawn small on the page under the cover.
    property Item reader
    // How wide the book's text runs in the window, for its page to show
    // whole lines; 0 for a book of pages, whose page fits as it is.
    property real column: 0
    // Whether the book is open behind, for its page to show.
    property bool opened: false
    // Closing: the page as it was left, held still while the book behind
    // closes, and how wide its text ran then.
    property bool closing: false
    // Whether the book's own place on the shelf stands empty: all the way
    // out and back, but for the last of its turn home, as its spine shows.
    property bool landing: false
    readonly property bool away: running && !landing
    property url still: ""
    property real stillColumn: 0
    readonly property real textWidth: closing ? stillColumn : column

    visible: running
    z: 100

    function start(book, from, angle) {
        opening.book = book
        opening.from = from
        opening.fromAngle = angle
        opening.opened = false
        opening.waiting = false
        opening.opacity = 1
        flying.opacity = 1
        motion.restart()
    }

    // The book put back: the page as it's left shrinks into the book in the
    // middle, the cover swings shut, and the book goes back to its place
    // on the shelf, turning to stand spine out, as the opening ran the other
    // way. The book is closed behind it at once, the shelf showing as the
    // book goes home. place() gives where it stands, once the shelf's there.
    property var place: null
    function close(book, place) {
        if (running || !reader)
            return false
        opening.book = book
        opening.place = place
        stillColumn = column
        closing = true
        const grabbing = reader.grabToImage(result => {
            still = result.url
            flying.x = 0; flying.y = 0
            flying.width = opening.width; flying.height = opening.height
            turn.angle = 0
            hinge.angle = -165
            front.opacity = 0
            dim.opacity = 1
            opening.opacity = 1
            flying.opacity = 1
            backend.close()
            fold.restart()
        })
        // No picture to be had of the page, as in a window not yet shown:
        // the book simply closes.
        if (!grabbing)
            closing = false
        return grabbing
    }
    property rect to: Qt.rect(0, 0, 0, 0)
    property real toAngle: 90
    // Not on the shelf shown, as in a filter it's no longer in: it sinks
    // back a little where it is, and is gone.
    property bool lost: false
    function home() {
        const at = place ? place() : null
        lost = !at
        if (at) {
            to = at.rect
            toAngle = at.angle
        } else {
            to = Qt.rect((width - endWidth * 0.8) / 2, (height - endHeight * 0.8) / 2, endWidth * 0.8, endHeight * 0.8)
            toAngle = 0
        }
    }
    SequentialAnimation {
        id: fold
        // The page shrinks back into the book.
        ParallelAnimation {
            NumberAnimation { target: flying; property: "x"; to: (opening.width - opening.endWidth) / 2; duration: 300; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "y"; to: (opening.height - opening.endHeight) / 2; duration: 300; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "width"; to: opening.endWidth; duration: 300; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "height"; to: opening.endHeight; duration: 300; easing.type: Easing.InOutCubic }
            SequentialAnimation {
                PauseAnimation { duration: 140 }
                NumberAnimation { target: front; property: "opacity"; to: 1; duration: 160 }
            }
        }
        // The cover swings shut.
        NumberAnimation { target: hinge; property: "angle"; to: 0; duration: 480; easing.type: Easing.InOutCubic }
        // Where it goes is known only now the shelf is back, and an
        // animation's ends are fixed as it starts: so the rest starts now.
        ScriptAction { script: { opening.home(); homing.restart() } }
    }
    // Back to the shelf, turning to stand as it stood, the shelf coming back.
    SequentialAnimation {
        id: homing
        ParallelAnimation {
            NumberAnimation { target: flying; property: "x"; to: opening.to.x; duration: 420; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "y"; to: opening.to.y; duration: 420; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "width"; to: opening.to.width; duration: 420; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "height"; to: opening.to.height; duration: 420; easing.type: Easing.InOutCubic }
            NumberAnimation { target: turn; property: "angle"; to: opening.toAngle; duration: 420; easing.type: Easing.InOutCubic }
            NumberAnimation { target: dim; property: "opacity"; to: 0; duration: 420; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "opacity"; to: opening.lost ? 0 : 1; duration: 420; easing.type: Easing.InOutCubic }
            SequentialAnimation {
                PauseAnimation { duration: 330 }
                ScriptAction { script: opening.landing = true }
            }
        }
        ScriptAction { script: { opening.opacity = 0; opening.closing = false; opening.landing = false; opening.still = ""; opening.place = null } }
    }

    // The library dims behind it as it comes out.
    Rectangle {
        id: dim
        anchors.fill: parent
        color: theme.background
        opacity: 0
    }

    readonly property real endHeight: Math.round(Math.min(height * 0.62, width * 0.6))
    readonly property real endWidth: Math.round(endHeight * Math.max(0.5, Math.min(1, book.aspect > 0 ? book.aspect : 2 / 3)))

    Item {
        id: flying
        transform: Rotation {
            id: turn
            // About the spine's edge, as it turned on the shelf.
            origin.x: 0
            origin.y: flying.height / 2
            axis { x: 0; y: 1; z: 0 }
        }

        // The page under the cover: the reading view itself, at the scale of
        // the book in hand, a book's width of it about the middle. Grown to the
        // window's size it is the window, so the book takes over unseen.
        Rectangle {
            anchors.fill: parent
            color: theme.background
            border.color: win.edge
            border.width: flying.width < opening.width - 1 ? 1 : 0
            radius: flying.width < opening.width - 1 ? Math.min(4, theme.radius) : 0
            clip: true
            // In the book's hand, as much of the window as holds its lines,
            // at the book's shape; grown to the window, all of it. The scale
            // goes from one to the other as the page grows, so it keeps its
            // shape throughout.
            id: page
            readonly property real first: Math.min(opening.width, Math.max(opening.endHeight > 0 ? opening.endWidth * opening.height / opening.endHeight : 0,
                                                                            opening.textWidth))
            readonly property real small: opening.endWidth / Math.max(1, first)
            readonly property real grown: Math.max(0, Math.min(1, (flying.width - opening.endWidth) / Math.max(1, opening.width - opening.endWidth)))
            readonly property real zoom: small + (1 - small) * grown
            ShaderEffectSource {
                anchors.fill: parent
                visible: opening.opened && opening.reader !== null
                sourceItem: visible ? opening.reader : null
                live: true
                hideSource: false
                readonly property real wide: flying.width / Math.max(0.001, page.zoom)
                sourceRect: Qt.rect((opening.width - wide) / 2, 0, wide, flying.height / Math.max(0.001, page.zoom))
            }
            // Closing, the page as it was left, at the same scale.
            Image {
                visible: opening.closing && opening.still !== ""
                source: opening.still
                x: Math.round((flying.width - opening.width * page.zoom) / 2)
                width: opening.width * page.zoom
                height: opening.height * page.zoom
                smooth: true
            }
        }

        BookCover {
            id: front
            width: flying.width
            height: flying.height
            showsProgress: false
            book: opening.book
            // Fades as one, or its art would show through its inside.
            layer.enabled: opening.running
            transform: Rotation {
                id: hinge
                origin.x: 0
                origin.y: front.height / 2
                axis { x: 0; y: 1; z: 0 }
            }
            // Past square, it shows its inside, plain.
            Rectangle {
                anchors.fill: parent
                visible: hinge.angle < -90 || hinge.angle > 90
                color: win.panel
                border.color: win.edge
                radius: Math.min(4, theme.radius)
            }
        }
    }

    SequentialAnimation {
        id: motion
        // Out from the shelf to the middle, turning to face the reader.
        ParallelAnimation {
            NumberAnimation { target: flying; property: "x"; from: opening.from.x
                              to: (opening.width - opening.endWidth) / 2; duration: 420; easing.type: Easing.OutCubic }
            NumberAnimation { target: flying; property: "y"; from: opening.from.y
                              to: (opening.height - opening.endHeight) / 2; duration: 420; easing.type: Easing.OutCubic }
            NumberAnimation { target: flying; property: "width"; from: opening.from.width; to: opening.endWidth; duration: 420; easing.type: Easing.OutCubic }
            NumberAnimation { target: flying; property: "height"; from: opening.from.height; to: opening.endHeight; duration: 420; easing.type: Easing.OutCubic }
            NumberAnimation { target: turn; property: "angle"; from: opening.fromAngle; to: 0; duration: 420; easing.type: Easing.OutCubic }
            NumberAnimation { target: hinge; property: "angle"; to: 0; duration: 0 }
            NumberAnimation { target: front; property: "opacity"; to: 1; duration: 0 }
            // The shelf gives way entirely, so the book behind isn't seen early.
            NumberAnimation { target: dim; property: "opacity"; from: 0; to: 1; duration: 420 }
        }
        ScriptAction { script: opening.take() }
    }

    function take() {
        waiting = true
        backend.openFile(book.path)
        giveUp.restart()
    }
    // Open and laid out: a moment more for the page to be drawn, then on.
    function ready() {
        if (!waiting)
            return
        waiting = false
        giveUp.stop()
        opened = true
        unfold.restart()
    }
    // It didn't open, or asks for a password first: out of the way.
    function abandon() {
        waiting = false
        giveUp.stop()
        motion.stop()
        unfold.stop()
        opened = false
    }
    Connections {
        target: backend
        enabled: opening.waiting
        function onBookChanged() { if (backend.open) settle.restart() }
        function onErrorChanged() { if (backend.error !== "") opening.abandon() }
        function onPasswordChanged() { if (backend.passwordFor !== "") opening.abandon() }
    }
    Timer { id: settle; interval: 120; onTriggered: opening.ready() }
    Timer { id: giveUp; interval: 6000; onTriggered: backend.open ? opening.ready() : opening.abandon() }

    SequentialAnimation {
        id: unfold
        // The cover swings open.
        NumberAnimation { target: hinge; property: "angle"; from: 0; to: -165; duration: 520; easing.type: Easing.InOutCubic }
        // The page grows into the window, and is the book.
        ParallelAnimation {
            NumberAnimation { target: flying; property: "x"; to: 0; duration: 300; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "y"; to: 0; duration: 300; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "width"; to: opening.width; duration: 300; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "height"; to: opening.height; duration: 300; easing.type: Easing.InOutCubic }
            NumberAnimation { target: front; property: "opacity"; to: 0; duration: 160 }
            NumberAnimation { target: dim; property: "opacity"; to: 1; duration: 300 }
        }
        // Over the book itself, now the same picture; gone at once.
        ScriptAction { script: { opening.opacity = 0; opening.opened = false } }
    }
}
