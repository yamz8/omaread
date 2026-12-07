import QtQuick
import QtQuick.Controls

// A book taken off the shelf and opened: it comes out from where it stood,
// turning to show its cover as it comes to the middle, the cover swings
// open on the page the book opens at, and that page grows into the window
// until it is the window. The book opens as the cover does, so its loading
// is hidden in the motion.
Item {
    id: opening

    readonly property bool running: motion.running || waiting || unfold.running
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

    visible: running
    z: 100

    function start(book, from, angle) {
        opening.book = book
        opening.from = from
        opening.fromAngle = angle
        opening.opened = false
        opening.waiting = false
        opening.opacity = 1
        motion.restart()
    }

    // The library dims behind it as it comes out.
    Rectangle {
        id: dim
        anchors.fill: parent
        color: theme.background
        opacity: 0
    }

    readonly property real endHeight: Math.round(Math.min(height * 0.62, width * 0.6))
    readonly property real endWidth: Math.round(endHeight / 1.5)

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
            ShaderEffectSource {
                anchors.fill: parent
                visible: opening.opened && opening.reader !== null
                sourceItem: visible ? opening.reader : null
                live: true
                hideSource: false
                readonly property real first: Math.min(opening.width, Math.max(opening.endHeight > 0 ? opening.endWidth * opening.height / opening.endHeight : 0,
                                                                                opening.column))
                readonly property real small: opening.endWidth / Math.max(1, first)
                readonly property real grown: Math.max(0, Math.min(1, (flying.width - opening.endWidth) / Math.max(1, opening.width - opening.endWidth)))
                readonly property real scale: small + (1 - small) * grown
                readonly property real wide: flying.width / Math.max(0.001, scale)
                sourceRect: Qt.rect((opening.width - wide) / 2, 0, wide, flying.height / Math.max(0.001, scale))
            }
        }

        BookCover {
            id: front
            width: flying.width
            height: flying.height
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
