import QtQuick
import QtQuick.Window

// A book taken off the shelf and opened: it comes out from where it stood,
// turning to show its cover as it comes to the middle, the cover swings
// open on the page the book opens at, and that page grows into the window
// until it is the window. The book opens as the cover does, so its loading
// is hidden in the motion.
Item {
    id: opening

    readonly property bool running: motion.running || waiting || unfold.running || closing
    // From when the book is asked for, as it leaves the shelf, until it is
    // open and laid out, which is after it has landed.
    property bool waiting: false
    property var book: ({})
    // The cover's place in the window, square on, and how far it was
    // turned away on the shelf: where the book starts from.
    property rect from: Qt.rect(0, 0, 0, 0)
    property real fromAngle: 0
    // The reading view, drawn small on the page under the cover.
    property Item reader
    // Whether the book is open behind, for its page to show.
    property bool opened: false
    // Closing: the page as it was left, held still while the book behind
    // closes.
    property bool closing: false
    // Asked to go back while still opening: it goes once it's open, the
    // key not lost.
    property bool wantsBack: false
    signal backAsked()
    // Whether the book's own place on the shelf stands empty: all the way
    // out and back, but for the last of its turn home, as its spine shows.
    property bool landing: false
    readonly property bool away: running && !landing
    property url still: ""
    // The book's spine as it stood, a picture of it, and how thick it is for
    // the cover's width: the book is carried with it, turning from it to its
    // cover and back, as it turns on the shelf.
    property url spineArt: ""
    property string spineOf: ""
    property real spineRatio: 0
    // Drawn flat with a clear rim, then turned: the rim is what lets a
    // turned edge come out smooth rather than in steps.
    readonly property int rim: 2
    // How wide the book's text runs in the window; 0 for a book of pages,
    // whose page is the book's own shape. Closing, as it ran when closed.
    property real column: 0
    property real stillColumn: 0
    // How tall the window's footer and header are, which run the window's
    // width: on a page narrower than the window their ends would be cut at
    // the page's sides, so the page leaves them out until it grows into the
    // window.
    property real footer: 0
    property real header: 0
    property real stillFooter: 0
    property real stillHeader: 0
    readonly property real textWidth: closing ? stillColumn : column
    // Closing, as it was when the page was left: the book closes behind at
    // once, and its footer goes with it, but the picture of the page has one.
    readonly property real footerHeight: closing ? stillFooter : footer
    readonly property real headerHeight: closing ? stillHeader : header

    visible: running
    z: 100

    function start(book, from, angle, spine, ratio) {
        opening.book = book
        opening.from = from
        opening.fromAngle = angle
        opening.opened = false
        opening.waiting = false
        opening.wantsBack = false
        opening.opacity = 1
        flying.opacity = 1
        // Placed where it stands before anything is drawn, so the first
        // frame is the book on the shelf, not wherever it last went.
        flying.x = from.x; flying.y = from.y; flying.width = from.width; flying.height = from.height
        turn.angle = angle; hinge.angle = 0; cover.opacity = 1; dim.opacity = 0
        // Off once its spine is pictured, a frame or so: without one, at once.
        if (!takeSpine(book, spine, ratio, () => motion.restart()))
            motion.restart()
    }
    // A picture of the spine as it stands, at the screen's own sharpness;
    // then done(). False if there is none to be had.
    function takeSpine(book, spine, ratio, done) {
        if (!spine) {
            if (spineOf !== book.path)
                spineArt = ""
            return false
        }
        // Another book's spine is no picture of this one's.
        if (spineOf !== book.path)
            spineArt = ""
        spineRatio = ratio
        const scale = Window.window ? Window.window.devicePixelRatio : 1
        return spine.grabToImage(result => {
            spineArt = result.url
            spineOf = book.path
            done()
        }, Qt.size(Math.ceil(spine.width * scale), Math.ceil(spine.height * scale)))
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
        stillFooter = footer
        stillHeader = header
        closing = true
        const grabbing = reader.grabToImage(result => {
            still = result.url
            flying.x = 0; flying.y = 0
            flying.width = opening.width; flying.height = opening.height
            turn.angle = 0
            hinge.angle = -165
            cover.opacity = 0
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
            // Its spine afresh, as it now stands, in time for it to turn into view.
            if (at.spine)
                takeSpine(opening.book, at.spine, at.spineRatio, () => {})
        } else {
            to = Qt.rect((width - endWidth * 0.8) / 2, (height - endHeight * 0.8) / 2, endWidth * 0.8, endHeight * 0.8)
            toAngle = 0
        }
    }
    // The opening played backwards, step for step: the page shrinks back into
    // the book as the cover swings shut over it, falling shut as it fell open,
    // and only once it is shut does the book leave for the shelf, as it only
    // opened once it had come.
    SequentialAnimation {
        id: fold
        ParallelAnimation {
            NumberAnimation { target: flying; property: "x"; to: (opening.width - opening.endWidth) / 2; duration: 440; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "y"; to: (opening.height - opening.endHeight) / 2; duration: 440; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "width"; to: opening.endWidth; duration: 440; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "height"; to: opening.endHeight; duration: 440; easing.type: Easing.InOutCubic }
            SequentialAnimation {
                PauseAnimation { duration: 220 }
                NumberAnimation { target: cover; property: "opacity"; to: 1; duration: 220 }
            }
            SequentialAnimation {
                PauseAnimation { duration: 80 }
                NumberAnimation { target: hinge; property: "angle"; to: 0; duration: 560; easing.type: Easing.InCubic }
            }
        }
        // Where it goes is known only now the shelf is back, and an
        // animation's ends are fixed as it starts: so that one starts now.
        ScriptAction { script: { opening.home(); homing.restart() } }
    }
    // Back to the shelf, turning to stand as it stood, the shelf coming back.
    SequentialAnimation {
        id: homing
        ParallelAnimation {
            NumberAnimation { target: flying; property: "x"; to: opening.to.x; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "y"; to: opening.to.y; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "width"; to: opening.to.width; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "height"; to: opening.to.height; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: turn; property: "angle"; to: opening.toAngle; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: dim; property: "opacity"; to: 0; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "opacity"; to: opening.lost ? 0 : 1; duration: 480; easing.type: Easing.InOutCubic }
            SequentialAnimation {
                PauseAnimation { duration: 380 }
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

    // The book in hand: held well within the window, so the page filling it
    // is the large step, and the last.
    readonly property real endHeight: Math.round(Math.min(height * 0.45, width * 0.5))
    readonly property real endWidth: Math.round(endHeight * Math.max(0.5, Math.min(1, book.aspect > 0 ? book.aspect : 2 / 3)))


    Item {
        id: flying
        // The spine, at the cover's left edge, turned a right angle from it:
        // facing the room as the book stands, edge on as its cover does.
        // Both turn about the edge they share, so they meet there exactly.
        Item {
            id: spineFace
            readonly property real thick: flying.width * opening.spineRatio
            visible: opening.spineArt !== "" && thick >= 1
            x: -thick - opening.rim
            y: -opening.rim
            width: thick + 2 * opening.rim
            height: flying.height + 2 * opening.rim
            layer.enabled: visible
            layer.smooth: true
            transform: Rotation {
                origin.x: spineFace.width - opening.rim
                origin.y: spineFace.height / 2
                axis { x: 0; y: 1; z: 0 }
                angle: turn.angle - 90
            }
            Image {
                x: opening.rim
                y: opening.rim
                width: spineFace.thick
                height: flying.height
                source: opening.spineArt
                smooth: true
                mipmap: true
            }
        }

        // The book's body: the page, and the cover over it, turning about
        // the spine's edge, as it turned on the shelf.
        Item {
            id: body
            width: flying.width
            height: flying.height
            transform: Rotation {
                id: turn
                origin.x: 0
                origin.y: body.height / 2
                axis { x: 0; y: 1; z: 0 }
            }

            // The page under the cover: the reading view itself, at the scale of
            // the book in hand, a book's width of it about the middle. Grown to
            // the window's size it is the window, so the book takes over unseen.
            // Only there while the cover is open; shut, the cover hides it, and
            // its edge would only show round the cover's.
            // The page is the book's own shape, the cover's, and takes the
            // window's only as it grows into it, coming close: never wider
            // while it is still in hand.
            Rectangle {
                id: page
                width: flying.width
                height: flying.height
                visible: hinge.angle < -0.5 || flying.width > opening.endWidth + 1
                color: theme.background
                radius: inHand ? Math.min(4, theme.radius) : 0
                clip: true
                readonly property bool inHand: width < opening.width - 1
                // The window drawn on it: as much of the window's width as
                // the page's shape shows at its height, but at least the
                // book's lines, so none is cut; a book of pages, its page.
                readonly property real shows: Math.min(opening.width, Math.max(opening.textWidth,
                                                       opening.height * width / Math.max(1, height)))
                readonly property real zoom: Math.max(0.001, Math.min(height / Math.max(1, opening.height),
                                                                      width / Math.max(1, shows)))
                // How much of the window's width is still off the page's
                // sides: while any of the footer's ends would be, it is left
                // out, and it comes in as the page reaches the window's edges.
                readonly property real hidden: opening.width - width / zoom
                ShaderEffectSource {
                    x: Math.round((page.width - width) / 2)
                    y: Math.round((page.height - height) / 2)
                    width: opening.width * page.zoom
                    height: opening.height * page.zoom
                    visible: opening.opened && opening.reader !== null
                    sourceItem: visible ? opening.reader : null
                    live: true
                    hideSource: false
                }
                // Closing, the page as it was left, at the same scale.
                Image {
                    visible: opening.closing && opening.still !== ""
                    source: opening.still
                    x: Math.round((page.width - width) / 2)
                    y: Math.round((page.height - height) / 2)
                    width: opening.width * page.zoom
                    height: opening.height * page.zoom
                    smooth: true
                    mipmap: true
                }
                readonly property real bandsGone: Math.max(0, Math.min(1, (hidden - 8) / 48))
                Rectangle {
                    visible: opening.textWidth > 0 && opening.footerHeight > 0
                    width: page.width
                    height: Math.ceil(opening.footerHeight * page.zoom) + 1
                    y: Math.round((page.height + opening.height * page.zoom) / 2) - height + 1
                    color: theme.background
                    opacity: page.bandsGone
                }
                Rectangle {
                    visible: opening.textWidth > 0 && opening.headerHeight > 0
                    width: page.width
                    height: Math.ceil(opening.headerHeight * page.zoom) + 1
                    y: Math.round((page.height - opening.height * page.zoom) / 2) - 1
                    color: theme.background
                    opacity: page.bandsGone
                }
            }
            // The page's edge, over all of it, so nothing on it covers a side.
            Rectangle {
                anchors.fill: page
                visible: page.visible && page.inHand
                color: "transparent"
                radius: page.radius
                border.color: win.edge
                antialiasing: true
            }

            // The cover, swinging open about the spine. Drawn flat, rim and
            // all, and then swung, so its edges and its picture's turn
            // smoothly; and it fades as one.
            Item {
                id: cover
                x: -opening.rim
                y: -opening.rim
                width: flying.width + 2 * opening.rim
                height: flying.height + 2 * opening.rim
                layer.enabled: opening.running
                layer.smooth: true
                transform: Rotation {
                    id: hinge
                    origin.x: opening.rim
                    origin.y: cover.height / 2
                    axis { x: 0; y: 1; z: 0 }
                }
                readonly property bool inside: hinge.angle < -90 || hinge.angle > 90
                BookCover {
                    id: front
                    x: opening.rim
                    y: opening.rim
                    width: flying.width
                    height: flying.height
                    showsProgress: false
                    book: opening.book
                    // Past square only its inside shows: the picture is put
                    // away, or its edge would show round the inside's.
                    visible: !cover.inside
                }
                // Its inside, plain.
                Rectangle {
                    x: opening.rim
                    y: opening.rim
                    width: flying.width
                    height: flying.height
                    visible: cover.inside
                    color: win.panel
                    border.color: win.edge
                    radius: Math.min(4, theme.radius)
                }
            }
        }
    }

    // Out from the shelf to the middle, turning to face the reader: lifted
    // off gently, gathering pace, and set down gently. The book loads as it
    // flies, held back from the window until it has landed, so that the
    // library behind stays as it was and taking it in can't stop the flight.
    SequentialAnimation {
        id: motion
        ScriptAction { script: opening.take() }
        ParallelAnimation {
            NumberAnimation { target: flying; property: "x"; from: opening.from.x
                              to: (opening.width - opening.endWidth) / 2; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "y"; from: opening.from.y
                              to: (opening.height - opening.endHeight) / 2; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "width"; from: opening.from.width; to: opening.endWidth; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: flying; property: "height"; from: opening.from.height; to: opening.endHeight; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: turn; property: "angle"; from: opening.fromAngle; to: 0; duration: 480; easing.type: Easing.InOutCubic }
            NumberAnimation { target: hinge; property: "angle"; to: 0; duration: 0 }
            NumberAnimation { target: cover; property: "opacity"; to: 1; duration: 0 }
            // The shelf gives way entirely, so the book behind isn't seen early.
            NumberAnimation { target: dim; property: "opacity"; from: 0; to: 1; duration: 480 }
        }
        ScriptAction { script: opening.land() }
    }

    function take() {
        waiting = true
        backend.holdOpening(true)
        backend.holdContents(true)
        backend.openFile(book.path)
        giveUp.restart()
    }
    // Down in the middle, behind a dimmed library: the book, if it has come,
    // is taken in now.
    function land() {
        backend.holdOpening(false)
    }
    // Open and laid out: on at once, the page drawn with the cover's first
    // move. What else the window does with a new book is done by then.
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
        backend.holdOpening(false)
        backend.holdContents(false)
        wantsBack = false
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
    Timer { id: settle; interval: 0; onTriggered: opening.ready() }
    Timer { id: giveUp; interval: 6000; onTriggered: backend.open ? opening.ready() : opening.abandon() }

    // The cover swings open, the page taking the window's shape under it;
    // and before the cover is all the way open, the page is already growing
    // into the window, and is the book: one motion, not three.
    SequentialAnimation {
        id: unfold
        ParallelAnimation {
            // Falling open from the moment it is ready, rather than easing
            // into it: the book has just come to rest, and a second slow
            // start would read as a stop.
            NumberAnimation { target: hinge; property: "angle"; from: 0; to: -165; duration: 560; easing.type: Easing.OutCubic }
            SequentialAnimation {
                PauseAnimation { duration: 200 }
                ParallelAnimation {
                    NumberAnimation { target: flying; property: "x"; to: 0; duration: 440; easing.type: Easing.InOutCubic }
                    NumberAnimation { target: flying; property: "y"; to: 0; duration: 440; easing.type: Easing.InOutCubic }
                    NumberAnimation { target: flying; property: "width"; to: opening.width; duration: 440; easing.type: Easing.InOutCubic }
                    NumberAnimation { target: flying; property: "height"; to: opening.height; duration: 440; easing.type: Easing.InOutCubic }
                    NumberAnimation { target: cover; property: "opacity"; to: 0; duration: 220 }
                    NumberAnimation { target: dim; property: "opacity"; to: 1; duration: 440 }
                }
            }
        }
        // Over the book itself, now the same picture; gone at once.
        ScriptAction {
            script: {
                opening.opacity = 0
                opening.opened = false
                backend.holdContents(false)
            }
        }
        // Once it has ended, as the way back can't start while it runs.
        onFinished: if (opening.wantsBack) { opening.wantsBack = false; opening.backAsked() }
    }
}
