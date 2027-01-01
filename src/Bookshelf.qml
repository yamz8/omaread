import QtQuick
import QtQuick.Controls

// The library as a bookshelf: each book standing on a ledge, as thick as
// its file is large, row after row, spine out or, as a shop shows them,
// face out and a little turned. A click opens a book. Held, by the mouse
// or Space, it comes half out and turns to show its cover, and goes back
// when let go.
Flickable {
    id: shelf

    // The books shown, as win.shelf gives them.
    property var model: []
    // Covers to the room, rather than spines.
    property bool faceOut: false
    // The case as wide as the window, whose edges are its sides, and as
    // tall: so many shelves fill the view exactly, a board along its foot,
    // and it scrolls a whole shelf at a time.
    property bool fullBleed: false
    // Something over the lowest shelf in view, the find bar: one shelf more
    // to scroll, so the last books can come up from under it.
    property bool footCovered: false
    // The spines: "printed", the edge of each one's cover with its title and
    // rules printed round the spine; "cover", its picture and title alone;
    // "wash", its colors alone; "cloth", plain, in the theme's colors.
    property string spineStyle: "printed"
    readonly property bool coverEdge: spineStyle === "printed" || spineStyle === "cover"
    // A printed rule's weight.
    readonly property real rule: 1.25
    property int currentIndex: 0
    // The book held out to look at, or -1.
    property int peeking: -1
    // True when peeking was opened by a touch tap (stays out after lift).
    property bool touchPeek: false
    onPeekingChanged: if (peeking < 0) touchPeek = false
    // Keep the cover out and the room behind it shaded until the reader
    // takes over, even if Space is released while the spine is being grabbed.
    property bool takingPreview: false
    // Following the pointer must not change which book Enter will open.
    property int pointed: -1
    // A shelf moving under a still cursor also causes positionChanged.
    // Follow only movement in the window, so a key keeps its selection.
    property point lastPointer: Qt.point(-1, -1)
    function pointAt(index, at) {
        if (Math.abs(at.x - lastPointer.x) < 0.5 && Math.abs(at.y - lastPointer.y) < 0.5)
            return
        lastPointer = at
        if (win.shelfKeys && !scrolling && !resizingBooks)
            pointed = index
    }
    readonly property bool scrolling: moving || glide.running
    onScrollingChanged: if (scrolling) pointed = -1
    onVisibleChanged: if (!visible) { pointed = -1; peeking = -1 }
    onFaceOutChanged: { pointed = -1; peeking = -1 }
    readonly property int count: model.length
    onCountChanged: {
        currentIndex = Math.max(0, Math.min(currentIndex, count - 1))
        if (pointed >= count) pointed = -1
        if (peeking >= count) peeking = -1
    }
    // The book chosen, looked up when wanted: a Repeater says nothing as it fills.
    function currentBook(): Item { return count > 0 ? books.itemAt(Math.min(currentIndex, count - 1)) : null }
    // Clicked: the window opens it.
    signal activated()
    // Ctrl and the wheel, or a pinch: a step nearer (-1) or further (1).
    signal zoomAsked(int by)
    // Right-clicked, on a book or the wall between them (index -1): the
    // window shows its menu there, in the shelf's own coordinates.
    signal menuAsked(int index, real x, real y)

    clip: true
    contentWidth: width
    contentHeight: layout.used
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: ScrollBar {}

    // The tallest a book would stand for the window's width; the rest are a
    // little shorter, each its own height.
    // How far a shelf's last book leans, with nothing to hold it up.
    readonly property real leanAngle: 7
    function naturalFor(w) { return Math.round(Math.max(170, Math.min(250, w / 4.4))) }
    readonly property real naturalBook: naturalFor(across) * unit
    // As many shelves as fit the view at about that height, stretched or
    // pressed a little to fill it exactly.
    function perViewFor(w, h) { return Math.max(1, Math.round(h / (naturalFor(w) + 43))) }
    readonly property int perView: fullBleed ? perViewFor(across, down) : 0
    readonly property real rowHeight: fullBleed && height > 0 ? (resizingBooks ? rowAt(unit) : height / perView)
                                                              : headroom + naturalBook - setBack + surface + edge
    function bookHeightFor(row) { return Math.max(120, Math.round(row - (22 - 5 + 14 + 12))) }
    readonly property int tallest: bookHeightFor(rowHeight / unit)
    readonly property real bookHeight: Math.max(Math.round(120 * unit), Math.round(rowHeight - (headroom - setBack + surface + edge)))
    // The bookcase: its sides, the room above the tallest book, a board's top
    // as seen from a little above, and its front edge.
    // Each is so many points at the books' usual size, and as much larger
    // or smaller as the books are drawn.
    readonly property real side: fullBleed ? 0 : 14 * unit
    readonly property real headroom: Math.round(22 * unit)
    readonly property real surface: Math.round(14 * unit)
    readonly property real edge: Math.round(12 * unit)
    // The books stand this far back on the board's top.
    readonly property real setBack: Math.round(5 * unit)
    // Where the first compartment starts, under the case's top board.
    readonly property real caseTop: fullBleed ? 0 : 6 * unit + edge
    // Where a row's books stand.
    function floorOf(row) { return caseTop + row * rowHeight + headroom + bookHeight }
    // Books start a little in from the sides.
    readonly property int inset: fullBleed ? 24 : 14 + 10
    // How far a book is turned from spine on (0) to cover on (90): as it
    // stands, and when held out.
    readonly property real resting: faceOut ? 70 : 0
    readonly property real turned: faceOut ? 90 : 62
    function shown(w, c, angle) {
        const a = angle * Math.PI / 180
        return w * Math.cos(a) + c * Math.sin(a)
    }
    // A cover's width at a height: its own shape, as BookCover shows it.
    function coverWidth(book, h) {
        return Math.round(h * Math.max(0.5, Math.min(1, book.aspect > 0 ? book.aspect : 2 / 3)))
    }

    function hash(text) {
        let h = 0
        for (let i = 0; i < text.length; ++i)
            h = (h * 31 + text.charCodeAt(i)) % 1000003
        return h
    }
    // A thin book for a short one, a thick one for a long: by its length in
    // words once it's been counted, a novella of 20,000 a slim one and War
    // and Peace as thick as a spine goes; until then by its file's size, by
    // the logarithm, so a scanned PDF's megabytes count for less.
    // Never thinner than its title needs, though: one too long for a line
    // down the spine is given the width for two, or more, as a short book
    // with a long title is bound with a wider spine to letter it. The
    // shorter the books stand, in a small window, the more it takes.
    function spineWidth(book, h) {
        const byLength = (book.length || 0) > 0
            ? 18 + 8.5 * Math.log2(1 + book.length / 20000)
            : 24 + 9 * Math.log2(1 + (book.size || 0) / 1048576)
        return Math.round(Math.max(titleWidth(book, h), Math.min(58, byLength)))
    }
    // The least width that letters a title, at the smallest size it's set
    // in: a line of it or more down a spine this tall, with room for
    // a word not breaking where it would.
    function titleWidth(book, h) {
        const lines = Math.ceil((book.title || "").length * 6.5 / (h * 0.74 * 0.85))
        return lines <= 1 ? 22 : lines === 2 ? 32 : lines === 3 ? 44 : 56
    }
    // A series stands at one height, as a set is bound.
    function heightOf(book, tallest) {
        return Math.round(tallest * (0.8 + 0.2 * (hash(book.series || book.title || "") % 100) / 100))
    }

    // The books packed along a row until it's full, then the next: for a
    // case so wide, its tallest book so tall.
    function pack(across, tallest) {
        const slots = []
        let x = inset, row = 0
        for (const book of model) {
            const h = heightOf(book, tallest), w = spineWidth(book, h)
            // The room it takes along the ledge, as it stands.
            const span = faceOut ? Math.ceil(shown(w, coverWidth(book, h), resting)) + 16 : w + 2
            if (x + span > across - inset && x > inset) {
                ++row
                x = inset
            }
            slots.push({ x: x, row: row, w: w, h: h, span: span })
            x += span
        }
        return { slots: slots, row: row }
    }

    // The books' size. A book, a board, a rule or a letter is so many
    // points at the usual size, 1, and drawn as much larger or smaller as
    // this: the case is laid out as one so much smaller or larger would be
    // at the usual size, across by down, and each thing in it drawn to size
    // where it then stands, sharp at any size. It follows how tall a shelf
    // is asked to be, or, stepped back from, what shows every shelf.
    property real unit: 1
    readonly property real across: width / unit
    readonly property real down: height / unit
    // How tall a shelf is to stand, or 0 for the usual; and whether the
    // case is stepped back from, to show them all.
    property real shelfHeight: 0
    property bool overview: false
    // The shelves the view holds at the usual size, the most it shows at
    // once, and how tall a shelf is with so many in view, as is kept.
    readonly property int usualShelves: perViewFor(width, height)
    readonly property int mostShelves: most(width, height)
    function shelfHeightFor(shelves) { return shelves === usualShelves ? 0 : height / shelves }
    readonly property real near: fullBleed ? unitFor(width, height, shelvesFor(width, height, shelfHeight)) : 1
    readonly property real wanted: overview ? Math.min(near, fitUnit(width, height)) : near
    // Stepped back from, and the books not all in view anyway, as when a
    // search leaves a few.
    readonly property bool far: overview && wanted < near
    // Asked to be larger or smaller, the case grows or shrinks to it rather
    // than changing at once, as a page does when it's zoomed: the books
    // stay standing in their order, each growing where it stands, and as a
    // shelf runs out of room its last book goes down to the next shelf's
    // start, or comes back up as room is made. Not so when it's the window
    // that changes, or when there are too many books to move well.
    property bool moves: true
    property bool resizingBooks: false
    property real fromUnit: 1
    property real toUnit: 1
    property real fromRow: 0
    property real toRow: 0
    // The shelves it shows, or is on its way to showing, and whether the
    // books fill no more than those: what a step more or fewer goes by,
    // not by how many it happens to show part way there.
    readonly property int shelves: resizingBooks ? perViewFor(width / toUnit, height / toUnit) : perView
    readonly property bool allInView: resizingBooks
        ? pack(width / toUnit, bookHeightFor(height / toUnit / shelves)).row + 1 + (footCovered ? 1 : 0) <= shelves
        : layout.rows <= perView
    // The shelf at the view's top stays there as the case changes under it.
    property int heldRow: 0
    property real askedHeight: 0
    property bool askedOverview: false
    property bool ready: false
    onWantedChanged: {
        const asked = ready && (shelfHeight !== askedHeight || overview !== askedOverview)
        askedHeight = shelfHeight
        askedOverview = overview
        if (wanted === unit && !resizingBooks)
            return
        if (asked && moves && visible && height > 0 && count <= 250) {
            glide.stop()
            // From where it is, which is part way if it was already on its
            // way: a shelf's height then is what it had come to.
            const row = rowHeight
            if (!resizingBooks) {
                heldRow = Math.round(contentY / row)
                movingLayout = restLayout
            }
            growth.stop()
            lands.stop()
            toRow = height / perViewFor(width / wanted, height / wanted)
            fromUnit = unit
            toUnit = wanted
            fromRow = row
            resizingBooks = true
            growth.restart()
            return
        }
        growth.stop()
        resizingBooks = false
        if (asked)
            settling.restart()
        unit = wanted
        // The chosen book's shelf in view, where the books now stand.
        if (asked)
            Qt.callLater(() => showNow(currentIndex))
    }
    Component.onCompleted: { askedHeight = shelfHeight; askedOverview = overview; unit = wanted; ready = true }
    // How far along it is, from the size it was to the size asked: by as
    // much again each moment, as a thing coming nearer grows.
    // The case's shelves: as many as the books and the view need, and while
    // it grows or shrinks never fewer than it had, as each is made anew
    // when their number changes, and that many times over is slow.
    property int boards: 0
    readonly property int rowsNeeded: layout.rows
    onRowsNeededChanged: if (!resizingBooks || rowsNeeded > boards) boards = rowsNeeded

    // The size is all that changes, a moment at a time, and the books are
    // stood once for each: a shelf's height on the way goes by the size.
    property real grown: 1
    function rowAt(size) {
        const whole = Math.log(toUnit / fromUnit)
        return Math.abs(whole) < 0.0001 ? toRow : fromRow * Math.pow(toRow / fromRow, Math.log(size / fromUnit) / whole)
    }
    onGrownChanged: {
        if (!resizingBooks)
            return
        unit = fromUnit * Math.pow(toUnit / fromUnit, grown)
        movingLayout = stand()
        contentY = Math.max(0, Math.min(heldRow * rowHeight, layout.used - height))
    }
    onResizingBooksChanged: if (!resizingBooks) boards = rowsNeeded
    // Once there, each book is laid out for the size it now is: a few at a
    // time from the top, as all of them at once is a moment nothing moves.
    property int landed: 0
    readonly property bool landing: lands.running
    FrameAnimation {
        id: lands
        onTriggered: {
            shelf.landed += 24
            if (shelf.landed >= shelf.count)
                stop()
        }
    }
    function land() { landed = 0; lands.restart() }
    function drawnAsPlaced(index) { return !resizingBooks && (!lands.running || index < landed) }
    NumberAnimation {
        id: growth
        target: shelf
        property: "grown"
        from: 0
        to: 1
        duration: 520
        easing.type: Easing.InOutCubic
        onFinished: {
            shelf.land()
            shelf.resizingBooks = false
            shelf.unit = shelf.wanted
            Qt.callLater(() => { shelf.scrollToRow(Math.round(shelf.contentY / shelf.rowHeight)); shelf.positionViewAtIndex(shelf.currentIndex) })
        }
    }

    readonly property real nearest: 4
    // The size that shows so many shelves in a view so large.
    function unitFor(across, down, shelves) {
        if (!(across > 0 && down > 0) || shelves < 1 || shelves === perViewFor(across, down))
            return 1
        // The books' usual size goes by the case's width, which goes by this.
        let size = 1
        for (let i = 0; i < 8; ++i)
            size = down / (shelves * (naturalFor(across / size) + 43))
        return Math.max(farthest, Math.min(nearest, size))
    }
    // The shelves a view so large shows, each about so tall, or, at 0, as
    // many as stand in it at the books' usual size.
    function shelvesFor(across, down, tall) {
        return tall > 0 ? Math.max(1, Math.min(most(across, down), Math.round(down / tall))) : perViewFor(across, down)
    }
    // The most shelves it shows at once, drawn no smaller than its smallest.
    function most(across, down) {
        let shelves = 1
        while (shelves < 12 && down / ((shelves + 1) * (naturalFor(across / farthest) + 43)) >= farthest)
            ++shelves
        return shelves
    }
    // Cached covers are 480 points tall: drawn large, a spine reads all of that.
    readonly property real sharp: wanted > 1.2 ? 1.5 : 1

    // Stepped back from, the case shows every shelf at once: how small it's
    // drawn for that, in a view so large: more books to a shelf and more
    // shelves, filling the view, rather than the same shelves shrunk to a
    // strip down the middle. Never so small its books are specks: a library
    // too large for that still scrolls, a shelf at a time.
    readonly property real farthest: 0.3
    function fitUnit(across, down) {
        if (!(across > 0 && down > 0) || model.length === 0)
            return 1
        for (let i = 50; i > farthest * 50; --i) {
            const size = i / 50
            const shelves = perViewFor(across / size, down / size)
            const rows = pack(across / size, bookHeightFor(down / size / shelves)).row + 1
            if (rows + (footCovered ? 1 : 0) <= shelves)
                return size
        }
        return farthest
    }

    // A book's place drawn to size: its edges each to a whole point, so
    // neighbours meet as they did, and its spine with as much room either
    // side. What it measures at the usual size is kept, for its lettering.
    function toSize(slot) {
        if (unit === 1)
            return Object.assign(slot, { usualW: slot.w, usualH: slot.h, y: floorOf(slot.row) - slot.h })
        const x = Math.round(slot.x * unit)
        const span = Math.max(2, Math.round((slot.x + slot.span) * unit) - x)
        const room = faceOut ? 0 : 2 * Math.round((slot.span - slot.w) * unit / 2)
        const h = Math.round(slot.h * unit)
        return { x: x, y: floorOf(slot.row) - h, row: slot.row, span: span, lean: slot.lean,
                 w: faceOut ? slot.w * unit : Math.max(2, span - room), h: h,
                 usualW: slot.w, usualH: slot.h }
    }

    // Where each book stands. At rest it follows whatever it goes by. While
    // the case grows or shrinks it's worked out once for each size on the
    // way, not once for each thing that changes with the size: that many
    // times over, for every book, is too slow to move smoothly.
    readonly property var layout: resizingBooks ? movingLayout : (restLayout || movingLayout)
    readonly property var restLayout: resizingBooks ? null : stand()
    property var movingLayout: null
    function stand() {
        // Stood at the usual size, in a case as much smaller or larger.
        const packed = pack(across, tallest)
        const slots = packed.slots, row = packed.row
        // Every full row spread to the far side, the room left over shared
        // between the books, as a shelf filled by hand is; the last row
        // stands as it falls, from the start.
        const gap = faceOut ? 16 : 2
        // While the case grows or shrinks the room is left at the far side
        // instead, but for the first and last of the way: shared out, every
        // book of a shelf would step aside at once each time one more came
        // up to it or left it, and the whole case go by fits and starts.
        const spread = resizingBooks ? Math.pow(2 * grown - 1, 4) : 1
        for (let first = 0; first < slots.length;) {
            let last = first
            while (last + 1 < slots.length && slots[last + 1].row === slots[first].row)
                ++last
            if (slots[first].row < row && last > first) {
                const spare = (across - inset) - (slots[last].x + slots[last].span - gap)
                for (let i = first; i <= last; ++i)
                    slots[i].x += Math.round(spare * spread * (i - first) / (last - first))
            }
            first = last + 1
        }
        // Empty shelves below the books, down past the foot of the view, as a
        // bookcase goes on below a window's edge; only the books scroll.
        const used = model.length > 0 ? row + 1 : 0
        if (fullBleed) {
            // As many as fill the view, of whatever height they are just now.
            const rows = Math.max(used + (footCovered ? 1 : 0), resizingBooks ? Math.ceil(height / rowHeight - 0.001) : perView)
            // The last book of a shelf with room left leans on the one
            // before it, as a book does with nothing to hold it up: on its
            // foot's near corner, its head against its neighbour's, or its
            // side if it's the shorter; the foot as far out as that takes.
            if (!faceOut && slots.length > 1) {
                const last = slots[slots.length - 1], before = slots[slots.length - 2]
                if (before.row === last.row) {
                    const t = leanAngle * Math.PI / 180
                    const out = last.h * Math.cos(t) >= before.h ? before.h * Math.tan(t) : last.h * Math.sin(t)
                    const x = before.x + before.w + Math.round(out)
                    if (x + 1 + last.w * Math.cos(t) + 4 <= across - inset) {
                        last.x = x
                        last.lean = leanAngle
                    }
                }
            }
            return { slots: slots.map(toSize), rows: rows, height: rows * rowHeight, used: rows * rowHeight }
        }
        const rows = Math.max(used, Math.ceil((height - caseTop) / rowHeight), 1)
        return { slots: slots.map(toSize), rows: rows, height: caseTop + rows * rowHeight + 6 * unit,
                 used: Math.max(height, caseTop + used * rowHeight + 6 * unit) }
    }

    // Along a shelf, or to the nearest book at the same place on another.
    function move(key, rightToLeft) {
        if (count === 0)
            return
        pointed = -1
        peeking = -1
        const slots = layout.slots
        const at = Math.min(currentIndex, count - 1)
        if (key === Qt.Key_Home || key === Qt.Key_End) {
            currentIndex = key === Qt.Key_Home ? 0 : count - 1
        } else if (key === Qt.Key_Left || key === Qt.Key_Right) {
            const forward = (key === Qt.Key_Right) !== rightToLeft
            currentIndex = Math.max(0, Math.min(count - 1, at + (forward ? 1 : -1)))
        } else {
            const page = key === Qt.Key_PageUp || key === Qt.Key_PageDown
            const step = page ? Math.max(1, perView - (footCovered ? 1 : 0)) : 1
            const down = key === Qt.Key_Down || key === Qt.Key_PageDown
            const row = Math.max(0, Math.min(slots[count - 1].row, slots[at].row + (down ? step : -step)))
            const middle = slots[at].x + slots[at].span / 2
            let best = -1
            for (let i = 0; i < slots.length; ++i)
                if (slots[i].row === row && (best < 0 || Math.abs(slots[i].x + slots[i].span / 2 - middle)
                                                         < Math.abs(slots[best].x + slots[best].span / 2 - middle)))
                    best = i
            if (best >= 0)
                currentIndex = best
        }
        positionViewAtIndex(currentIndex)
    }
    // As a ListView's: scroll just enough that the book's row shows whole.
    function positionViewAtIndex(index) {
        if (index < 0 || index >= count)
            return
        if (fullBleed) {
            const row = layout.slots[index].row
            const first = Math.round(scrollTarget() / rowHeight)
            const seen = Math.max(1, perView - (footCovered ? 1 : 0))
            if (row < first)
                scrollToRow(row)
            else if (row >= first + seen)
                scrollToRow(row - seen + 1)
            return
        }
        const rowTop = caseTop + layout.slots[index].row * rowHeight - edge
        const rowBottom = rowTop + rowHeight + edge
        const seen = height - bottomMargin
        if (rowTop < contentY)
            contentY = Math.max(0, rowTop)
        else if (rowBottom > contentY + seen)
            contentY = Math.min(Math.max(0, contentHeight + bottomMargin - height), rowBottom - seen)
    }

    // The same, at once, for a book being put back to land where it shows.
    function showNow(index) {
        positionViewAtIndex(index)
        if (glide.running)
            glide.complete()
    }

    // The books chosen and their order, as words: when they change, the
    // shelf's new books come in softly rather than all at once.
    property string arrangement: ""
    property real settled: 1
    onArrangementChanged: {
        if (!ready)
            return
        // A query can leave only a handful of books on the top board.
        // Never leave the selection on a now-empty shelf below them.
        pointed = -1
        peeking = -1
        currentIndex = 0
        glide.stop()
        contentY = 0
        if (moves)
            settling.restart()
    }
    NumberAnimation {
        id: settling
        target: shelf
        property: "settled"
        from: 0.35
        to: 1
        duration: 240
        easing.type: Easing.OutCubic
    }

    // Scrolling a shelf at a time: the view always ends on a board.
    readonly property int lastRow: Math.max(0, layout.rows - perView)
    function scrollTarget() { return glide.running ? glide.to : contentY }
    function scrollToRow(row) {
        const to = Math.max(0, Math.min(lastRow, row)) * rowHeight
        if (Math.abs(to - scrollTarget()) < 0.5 && !glide.running && Math.abs(contentY - to) < 0.5)
            return
        glide.stop()
        glide.from = contentY
        glide.to = to
        glide.start()
    }
    NumberAnimation {
        id: glide
        target: shelf
        property: "contentY"
        duration: 260
        easing.type: Easing.OutCubic
    }
    // Dragged or flicked: on to the shelf it was going toward.
    property real dragFrom: 0
    onMovementStarted: { glide.stop(); dragFrom = contentY; if (peeking >= 0) peeking = -1 }
    onMovementEnded: {
        if (!fullBleed)
            return
        const at = contentY / rowHeight
        const moved = contentY - dragFrom
        scrollToRow(Math.abs(moved) < rowHeight * 0.15 ? Math.round(at)
                    : moved > 0 ? Math.ceil(at - 0.15) : Math.floor(at + 0.15))
    }
    // The wheel and the touchpad: a shelf at a time, as the keys go.
    ScrollSteps {
        enabled: shelf.fullBleed
        view: shelf
        step: shelf.rowHeight
        last: shelf.lastRow * shelf.rowHeight
        heading: shelf.scrollTarget()
        goTo: row => shelf.scrollToRow(row)
        zoomBy: shelf.fullBleed ? by => shelf.zoomAsked(by) : null
    }
    // A pinch: a step for each good part of it, apart or together.
    PinchHandler {
        target: null
        enabled: shelf.fullBleed
        property real from: 1
        onActiveChanged: from = 1
        onActiveScaleChanged: {
            if (activeScale / from > 1.3) {
                shelf.zoomAsked(-1)
                from = activeScale
            } else if (activeScale / from < 0.77) {
                shelf.zoomAsked(1)
                from = activeScale
            }
        }
    }
    // A new size or fewer books: back onto a shelf.
    onRowHeightChanged: if (fullBleed && !resizingBooks) Qt.callLater(() => scrollToRow(Math.round(contentY / rowHeight)))
    onLastRowChanged: if (fullBleed && !resizingBooks && contentY > lastRow * rowHeight) Qt.callLater(() => scrollToRow(lastRow))

    // The bookcase, in the theme's colors: a wall a shade below the page,
    // boards and sides in the panels' color.
    readonly property color wall: Qt.tint(theme.background, Qt.rgba(0, 0, 0, theme.light ? 0.07 : 0.22))
    readonly property color board: win.panel
    readonly property color boardTop: Qt.tint(win.panel, Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.05))
    // How deep the shadows fall: on a pale theme's case, as a lit room's,
    // they're about half as dark, or the case goes grey.
    readonly property real shade: theme.light ? 0.5 : 1
    readonly property color line: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.10)

    Item {
        id: bookcase
        width: shelf.width
        height: shelf.layout.height

        // Each compartment: its back wall, shaded under the board above and
        // beside the case's sides, then the board the books stand on.
        Repeater {
            model: shelf.boards
            delegate: Item {
                required property int index
                y: shelf.caseTop + index * shelf.rowHeight
                width: bookcase.width
                height: shelf.rowHeight

                Rectangle {
                    x: shelf.side
                    width: parent.width - 2 * shelf.side
                    height: shelf.headroom + shelf.bookHeight
                    color: shelf.wall
                    // The light, from the room in front and above: it falls
                    // on the wall low down, and leaves it dark under the board.
                    Rectangle {
                        anchors.fill: parent
                        gradient: Gradient {
                            GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.42 * shelf.shade) }
                            GradientStop { position: 0.3; color: "transparent" }
                            GradientStop { position: 1; color: Qt.rgba(1, 1, 1, 0.035) }
                        }
                    }
                    // A grain too faint to see over the wall's long, gentle
                    // shading: a screen has only so many levels of a colour,
                    // and drawn smooth the shading came out in bands a few
                    // dozen points tall, each a flat step. Moving each point
                    // by up to a couple of levels, at random, blends the
                    // steps. Pale on a dark wall and dark on a pale one, as
                    // only then can it move a point at all, and as strong as
                    // the wall's own lightness needs for those few levels,
                    // whatever the theme's colors.
                    Image {
                        readonly property real light: (shelf.wall.r + shelf.wall.g + shelf.wall.b) / 3
                        anchors.fill: parent
                        source: light < 0.5 ? "image://omaread/grain/white" : "image://omaread/grain/black"
                        fillMode: Image.Tile
                        smooth: false
                        cache: true
                        opacity: 2.5 / 255 / Math.max(0.05, light < 0.5 ? 1 - light : light)
                    }
                    // Beside the sides.
                    Rectangle {
                        width: 22 * shelf.unit
                        height: parent.height
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.25 * shelf.shade) }
                            GradientStop { position: 1; color: "transparent" }
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: 22 * shelf.unit
                        height: parent.height
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0; color: "transparent" }
                            GradientStop { position: 1; color: Qt.rgba(0, 0, 0, 0.25 * shelf.shade) }
                        }
                    }
                }
                // The board's top, seen from a little above, from the wall
                // forward: darker at the back, where the books stand and the
                // light doesn't reach, lit towards the front.
                Rectangle {
                    id: upper
                    x: shelf.side
                    y: shelf.headroom + shelf.bookHeight - shelf.setBack
                    width: parent.width - 2 * shelf.side
                    height: shelf.surface
                    gradient: Gradient {
                        GradientStop { position: 0; color: Qt.tint(shelf.boardTop, Qt.rgba(0, 0, 0, 0.35 * shelf.shade)) }
                        GradientStop { position: 0.45; color: shelf.boardTop }
                        GradientStop { position: 1; color: Qt.tint(shelf.boardTop, Qt.rgba(1, 1, 1, 0.04)) }
                    }
                }
                // Its front, a plane of its own: the rounded corner where it
                // meets the top catches the light, softly, over a few points
                // rather than as a drawn line, and the face falls into shade
                // towards its foot. Two planes, lit differently, are what
                // make the board read as a thick one seen from above.
                Rectangle {
                    y: upper.y + upper.height
                    width: parent.width
                    height: shelf.edge
                    gradient: Gradient {
                        GradientStop { position: 0; color: Qt.tint(shelf.board, Qt.rgba(1, 1, 1, theme.light ? 0.5 : 0.1)) }
                        GradientStop { position: 0.3; color: Qt.tint(shelf.board, Qt.rgba(0, 0, 0, theme.light ? 0.03 : 0)) }
                        GradientStop { position: 1; color: Qt.tint(shelf.board, Qt.rgba(0, 0, 0, theme.light ? 0.1 : 0.2)) }
                    }
                    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Qt.rgba(0, 0, 0, 0.3 * shelf.shade) }
                }
            }
        }
        // The top board, and the sides, the height of the case.
        Rectangle {
            visible: !shelf.fullBleed
            y: 6 * shelf.unit
            width: parent.width
            height: shelf.edge
            color: shelf.board
            Rectangle { width: parent.width; height: 1; color: shelf.line }
        }
        Repeater {
            model: shelf.fullBleed ? 0 : 2
            delegate: Rectangle {
                required property int index
                x: index === 0 ? 0 : bookcase.width - width
                y: 6 * shelf.unit
                width: shelf.side
                height: bookcase.height - y
                color: shelf.board
                Rectangle {
                    x: index === 0 ? parent.width - 1 : 0
                    width: 1
                    height: parent.height
                    color: shelf.line
                }
            }
        }
    }

    // Each book's shadows, behind every book: on the wall beside it, away
    // from the light, and on the board at its foot. Where it stands, not
    // where it's lifted to, as a shadow on the wall stays.
    Repeater {
        model: shelf.count
        delegate: Item {
            required property int index
            readonly property var place: shelf.layout.slots[index] || { x: 0, y: 0, row: 0, w: 0, h: 0, span: 0 }
            // As its book's: drawn as it stood while the case grows or shrinks.
            property var drawn: place
            Binding on drawn { value: place; when: shelf.drawnAsPlaced(index); restoreMode: Binding.RestoreNone }
            readonly property real grown: drawn.span > 0 ? place.span / drawn.span : 1
            readonly property real grownTall: drawn.h > 0 ? place.h / drawn.h : 1
            readonly property real shown: shelf.shown(drawn.w, shelf.coverWidth(shelf.model[index] || ({}), drawn.h), shelf.resting)
            readonly property real start: place.x + Math.max(0, (drawn.span - shown) / 2) * grown
            x: win.rightToLeft ? shelf.width - start - shown * grown : start
            y: place.y + place.h - drawn.h
            width: shown
            height: drawn.h
            visible: place.span > 0
            // Not while its book is on its way to another shelf.
            readonly property var book: shelf.resizingBooks ? books.itemAt(index) : null
            opacity: book && book.hopping ? 0 : shelf.settled
            // Leaning as its book does, and standing as it stands up.
            property real lean: index === shelf.currentIndex || index === shelf.peeking ? 0 : place.lean || 0
            Behavior on lean { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
            transform: [ Rotation {
                origin.x: win.rightToLeft ? width : 0
                origin.y: height
                angle: win.rightToLeft ? lean : -lean
            }, Scale { origin.y: height; xScale: grown; yScale: grownTall } ]
            Rectangle {
                x: win.rightToLeft ? -width : parent.width
                y: Math.round(parent.height * 0.06)
                width: 12 * shelf.unit
                height: parent.height - y
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: Qt.rgba(0, 0, 0, win.rightToLeft ? 0 : 0.34 * shelf.shade) }
                    GradientStop { position: 1; color: Qt.rgba(0, 0, 0, win.rightToLeft ? 0.34 * shelf.shade : 0) }
                }
            }
            Rectangle {
                x: -3 * shelf.unit
                y: parent.height + x
                width: parent.width - 2 * x
                height: 7 * shelf.unit
                radius: 3 * shelf.unit
                gradient: Gradient {
                    GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.45 * shelf.shade) }
                    GradientStop { position: 1; color: "transparent" }
                }
            }
        }
    }

    // A right click on the wall, between the books or past the last.
    MouseArea {
        width: shelf.contentWidth
        height: Math.max(shelf.contentHeight, shelf.height)
        acceptedButtons: Qt.RightButton
        onClicked: mouse => {
            const at = mapToItem(shelf, mouse.x, mouse.y)
            shelf.menuAsked(-1, at.x, at.y)
        }
    }

    // Recede behind the jacket being inspected. A single shade keeps the
    // shadows, lettering and pictures of the other bindings opaque together.
    Rectangle {
        z: 2
        y: shelf.contentY
        width: shelf.width
        height: shelf.height
        color: "black"
        visible: opacity > 0
        opacity: shelf.peeking >= 0 || shelf.takingPreview ? 0.36 * shelf.shade : 0
        Behavior on opacity { enabled: shelf.moves; NumberAnimation { duration: 210; easing.type: Easing.OutCubic } }
        // Tapping or swiping the shaded backdrop puts a touch-peeked book back.
        TapHandler {
            acceptedDevices: PointerDevice.TouchScreen
            enabled: shelf.peeking >= 0
            onTapped: shelf.peeking = -1
        }
        Item {
            id: shadeDismissGrab
            visible: false
            width: 1
            height: 1
        }
        DragHandler {
            target: shadeDismissGrab
            acceptedDevices: PointerDevice.TouchScreen
            grabPermissions: PointerHandler.CanTakeOverFromAnything | PointerHandler.ApproachWithinBounds
            enabled: shelf.peeking >= 0
            onActiveChanged: if (!active) { shadeDismissGrab.x = 0; shadeDismissGrab.y = 0 }
            onTranslationChanged: if (active && Math.hypot(translation.x, translation.y) >= 48) shelf.peeking = -1
        }
    }

    // The books by count, each reading its own entry: the library's list
    // is new whenever a cover or a place is saved, and rebuilding every book
    // then would lose a click pressed across it.
    Repeater {
        id: books
        model: shelf.count
        delegate: Item {
            id: slot
            required property int index
            readonly property var modelData: shelf.model[index] || ({})
            readonly property var place: shelf.layout.slots[index] || { x: 0, y: 0, row: 0, w: 0, h: 0, span: 0 }
            readonly property bool current: index === shelf.currentIndex
            // The cover, as tall as the book and its own shape.
            readonly property real coverWidth: shelf.coverWidth(modelData, height)

            // While the case grows or shrinks, a book is drawn as it stood,
            // only larger or smaller, where it then stands: laying out all
            // that's on it again for each size on the way, a shelf of them
            // can't keep up. Once there, it's laid out for its new size.
            property var drawn: place
            Binding on drawn { value: slot.place; when: shelf.drawnAsPlaced(slot.index); restoreMode: Binding.RestoreNone }
            x: win.rightToLeft ? shelf.width - place.x - place.span : place.x
            y: place.y + place.h - drawn.h + dy
            width: drawn.span
            height: drawn.h
            // Its width and its height each by its own: a shelf's height is
            // the window's shared out, and doesn't go quite as the books' size.
            readonly property real grownWide: drawn.span > 0 ? place.span / drawn.span : 1
            readonly property real grownTall: drawn.h > 0 ? place.h / drawn.h : 1
            // Its lettering by one measure both ways, the lesser, so it
            // stays on its spine: letters made wider or narrower than they
            // are don't read as the book's.
            readonly property real lettersBy: Math.min(grownWide, grownTall)
            readonly property real lettersWide: grownWide > 0 ? lettersBy / grownWide : 1
            readonly property real lettersTall: grownTall > 0 ? lettersBy / grownTall : 1
            // How wide its spine is, and how much larger or smaller than
            // usual it's drawn.
            readonly property real spineWidth: drawn.w
            readonly property real size: drawn.usualH > 0 ? height / drawn.usualH : shelf.unit
            // As the case grows or shrinks it stands where it stood, unless
            // its shelf has no more room for it, or the one above has room
            // again: then it's on the other shelf, set down onto it from
            // above or lifted to it from below, as text goes to the next
            // line. Not flown there, across every book between.
            property real dy: 0
            property int seenRow: -1
            readonly property bool hopping: hop.running
            onPlaceChanged: {
                if (shelf.resizingBooks && seenRow >= 0 && place.row !== seenRow) {
                    dy = (place.row > seenRow ? -0.16 : 0.16) * place.h
                    hop.restart()
                }
                seenRow = place.row
            }
            NumberAnimation { id: hop; target: slot; property: "dy"; to: 0; duration: 240; easing.type: Easing.OutCubic }
            readonly property bool held: index === shelf.peeking || (current && shelf.takingPreview)
            readonly property bool pointed: shelf.pointed === index
            z: held || angle > shelf.resting ? 3 : current ? 1.5 : pointed ? 1 : 0
            // Gone from the shelf while it's taken down and opened.
            opacity: (current && opening.away ? 0 : 1) * shelf.settled
            // A shelf's last book leans; chosen, held or opened, it stands up
            // straight first, and leans back once let be. It leans from its
            // foot's corner nearest its neighbour, its click with it.
            property real lean: current || held ? 0 : place.lean || 0
            Behavior on lean { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
            transform: [ Rotation {
                origin.x: win.rightToLeft ? box.x + box.width : box.x
                origin.y: slot.height
                angle: win.rightToLeft ? slot.lean : -slot.lean
            }, Scale { origin.y: slot.height; xScale: slot.grownWide; yScale: slot.grownTall } ]

            Accessible.role: Accessible.ListItem
            Accessible.name: win.bookDescription(modelData)
            Accessible.selected: current
            Accessible.onPressAction: { shelf.currentIndex = index; shelf.activated() }

            // How far it's turned: as it stands, or held out to show its cover.
            property real angle: held ? shelf.turned : shelf.resting
            Behavior on angle { enabled: shelf.moves; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
            // Turned part way, and in view or nearly: its spine and its cover
            // are then each drawn whole and turned as one picture, which
            // books out of sight needn't keep.
            readonly property bool pictured: angle > 1 && angle < 89
                && y + height > shelf.contentY - height && y < shelf.contentY + shelf.height + height
            readonly property real spineShown: spineWidth * Math.cos(angle * Math.PI / 180)
            readonly property real coverShown: coverWidth * Math.sin(angle * Math.PI / 180)

            // Its cover, square to the reader, where it stands now and how far
            // it's turned: the opening takes the book up from just there.
            // Also the spine, for the book to be carried off with it, and how
            // thick it is for the cover's width.
            function coverPlace(target) {
                const at = box.mapToItem(target, front.x, front.y, slot.coverWidth, slot.height)
                return { rect: Qt.rect(at.x, at.y, at.width, at.height), angle: 90 - angle,
                         spine: spine, spineRatio: spine.width / Math.max(1, slot.coverWidth) }
            }

            // Spine and cover meet at the hinge, the corner nearest the eye;
            // both turn away from it. Kept centred on the book's place.
            Item {
                id: box
                // Kept inside the case, at a row's ends.
                x: Math.max(4 * shelf.unit - slot.x, Math.min(shelf.width - 4 * shelf.unit - slot.x - width, (slot.width - width) / 2))
                // Lift from the ledge, with just enough clearance under the next board.
                readonly property real lift: slot.held ? 16 * shelf.unit : slot.current ? Math.max(12 * shelf.unit, 6)
                                                      : slot.pointed ? 7 * shelf.unit : 0
                y: -Math.round(Math.min(shelf.headroom - 1, lift))
                Behavior on y { enabled: shelf.moves; NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
                width: slot.spineShown + slot.coverShown
                height: slot.height


                Rectangle {
                    id: spine
                    x: slot.spineShown - width
                    width: slot.spineWidth
                    height: slot.height
                    radius: Math.min(2, theme.radius) * shelf.unit
                    // What it measures at the usual size: its lettering is
                    // set for that, and drawn as much larger or smaller.
                    readonly property real usualWidth: slot.drawn.usualW || width
                    readonly property real usualHeight: slot.drawn.usualH || height
                    readonly property real lettered: usualHeight > 0 ? height / usualHeight : shelf.unit
                    // Leaning, everything on it is drawn with softened edges:
                    // laid square to the screen's pixels and then turned, a rule
                    // or a picture's edge would come out in steps. Nothing on
                    // it reaches past it, so it needn't clip, which would cut
                    // those edges hard again.
                    readonly property bool leaning: slot.lean !== 0
                    opacity: slot.modelData.exists === false ? 0.45 : 1
                    color: shelf.spineStyle === "cloth" && slot.modelData.tone ? cloth
                           : Qt.tint(theme.background, Qt.rgba(hue.r, hue.g, hue.b, shelf.spineStyle === "cloth" ? 0.42 : 0.5))
                    // Cloth dyed the cover's color, as a binder would match a
                    // jacket: deeper and richer than the print, as bookcloth is.
                    readonly property color cloth: Qt.hsla(hue.hslHue, Math.min(0.62, hue.hslSaturation * 1.35 + 0.1),
                                                           Math.max(0.17, Math.min(0.3, hue.hslLightness * 0.75)), 1)
                    // Cloth is lettered and banded in gilt: pale gold on dark
                    // cloth, as a cover's own color makes it, deep gold on light.
                    readonly property bool darkCloth: 0.2126 * color.r + 0.7152 * color.g + 0.0722 * color.b < 0.45
                    readonly property color gilt: Qt.tint(darkCloth ? "#f4f1ea" : theme.foreground, Qt.rgba(gold.r, gold.g, gold.b, 0.55))
                    readonly property color gold: theme.colors.yellow || theme.accent
                    antialiasing: true
                    // Turned from the eye it's drawn a third as wide or less:
                    // its rules and letters, each set for its full width and
                    // squeezed to that one by one, came out broken and in
                    // steps. Drawn whole first, a little past its edges so
                    // those are soft too, and then turned as one picture.
                    layer.enabled: slot.pictured
                    layer.smooth: true
                    // As tall as it's shown and twice as wide: as wide as it
                    // is, it would be shrunk to a third in one go, which blurs
                    // its letters or breaks them.
                    layer.textureSize: Qt.size(Math.ceil((width + 4) * Math.max(0.3, Math.cos(shelf.resting * Math.PI / 180)) * 2 * Screen.devicePixelRatio),
                                               Math.ceil((height + 4) * Screen.devicePixelRatio))
                    layer.sourceRect: Qt.rect(-2, -2, width + 4, height + 4)
                    transform: Rotation {
                        origin.x: spine.width
                        origin.y: spine.height / 2
                        axis { x: 0; y: 1; z: 0 }
                        // Qt's positive turn brings the left edge nearer; the spine's goes back.
                        angle: -slot.angle
                    }
                    // The cover's own color, a series' volumes each their own;
                    // for a book without one, the same color as the cover the
                    // library draws for it.
                    readonly property color hue: slot.modelData.tone ? slot.modelData.tone : drawnHue
                    readonly property color drawnHue: {
                        const names = ["blue", "green", "magenta", "cyan", "red", "yellow"]
                        return theme.colors[names[shelf.hash(slot.modelData.title || "") % names.length]] || theme.accent
                    }

                    // The cover's edge by the spine, as a printed jacket wraps
                    // round; or its colors alone, as a wash: its picture, above
                    // where a cover prints its title, shrunk to a few points and
                    // drawn large, so the spine takes its colors and none of its
                    // shapes. Darkened for the title to stand on. Cloth has none.
                    readonly property bool washed: shelf.spineStyle === "wash"
                    // The cover's edge from its top, where its picture is: its
                    // upper part only, grown to the spine's height, as the lower
                    // part is where a cover prints its own title.
                    Image {
                        id: edgeArt
                        width: parent.width
                        height: parent.height
                        antialiasing: spine.leaning
                        source: shelf.coverEdge ? slot.modelData.cover || "" : ""
                        fillMode: Image.PreserveAspectCrop
                        horizontalAlignment: Image.AlignLeft
                        verticalAlignment: Image.AlignTop
                        sourceSize.height: 320 * shelf.sharp
                        // Only the strip the spine shows, as wide at that height
                        // as the spine is for its own, not the whole picture:
                        // in steps, so a window being resized doesn't read it
                        // again at every size.
                        sourceClipRect: Qt.rect(0, 0, Math.ceil(width * 192 / height / 32 + 0.25) * 32 * shelf.sharp, 192 * shelf.sharp)
                        asynchronous: true
                        cache: true
                        // Read again at a new size, the strip it had stays till
                        // the new one's there.
                        retainWhileLoading: true
                        property bool had: false
                        onStatusChanged: if (status !== Image.Loading) had = status === Image.Ready
                        // Another book's picture, though, isn't kept for this one.
                        onSourceChanged: had = false
                        visible: status === Image.Ready || (status === Image.Loading && had)
                    }
                    Image {
                        id: washArt
                        width: parent.width
                        height: parent.height
                        source: spine.washed ? slot.modelData.cover || "" : ""
                        fillMode: Image.Stretch
                        sourceSize.width: 10
                        // Its upper part only, as tall as the spine, by the
                        // cover's shape: ten points across, so so many down.
                        sourceClipRect: Qt.rect(0, 0, 10, Math.max(1, Math.round(6 / (slot.modelData.aspect > 0 ? slot.modelData.aspect : 2 / 3))))
                        smooth: true
                        antialiasing: spine.leaning
                        asynchronous: true
                        cache: true
                        visible: status === Image.Ready
                    }
                    // Either, as the title and bands go by.
                    readonly property bool hasArt: edgeArt.visible || washArt.visible
                    // How light the cover is where the spine shows it, as the
                    // library measured it; else as its color says; else middling.
                    readonly property real toneLight: {
                        const t = slot.modelData.tone ? Qt.color(slot.modelData.tone) : null
                        return t ? 0.2126 * t.r + 0.7152 * t.g + 0.0722 * t.b : 0.3
                    }
                    readonly property real artLight: slot.modelData.edge >= 0 ? slot.modelData.edge : toneLight
                    // A pale cover keeps its paleness and is lettered in dark,
                    // as a cream or white jacket is; any other is darkened only
                    // as far as its pale lettering needs, so each keeps its color.
                    // Either way brought to about the same distance from its
                    // ink: a pale one lightened to over half, a dark
                    // one darkened to a little over a quarter, and no further.
                    // A wash is the whole picture's colors, not its edge's, so
                    // it's lettered pale and darkened as its color says.
                    readonly property bool paleArt: hasArt && !washed && artLight > 0.5
                    Rectangle {
                        anchors.fill: parent
                        visible: spine.hasArt
                        antialiasing: spine.leaning
                        // A busy picture a little further, so it doesn't break up the letters.
                        readonly property real busy: Math.min(0.15, (slot.modelData.edgeSpread || 0) * 0.7)
                        color: spine.washed ? Qt.rgba(0, 0, 0, 0.34 + Math.max(0, Math.min(0.2, (spine.toneLight - 0.3) * 0.7)))
                             : spine.paleArt ? Qt.rgba(1, 1, 1, Math.max(0.1, Math.min(0.35, (0.74 - spine.artLight) * 1.4)) + busy)
                             : Qt.rgba(0, 0, 0, Math.max(0.16, Math.min(0.45, 1 - 0.27 / Math.max(0.01, spine.artLight))) + busy)
                    }
                    // A double rule across the head and foot, printed in the
                    // title's ink, its two lines close as a jacket's are. The
                    // plain cover has none: its picture and title alone. Nor has
                    // a book standing cover out: so little of its spine shows
                    // that its rules are only marks at its corners.
                    readonly property bool flat: shelf.spineStyle === "cover"
                    Repeater {
                        model: shelf.spineStyle === "cloth" || spine.flat || shelf.faceOut ? 0 : 4
                        delegate: Rectangle {
                            required property int index
                            readonly property int head: Math.round(spine.height * 0.07)
                            readonly property int foot: Math.round(spine.height * 0.93)
                            readonly property int apart: Math.max(2, Math.round(5 * slot.size))
                            y: index === 0 ? head : index === 1 ? head + apart : index === 2 ? foot - apart : foot
                            width: spine.width
                            // A touch over a point: on a screen scaled by a fraction,
                            // drawn large and shrunk by the compositor, a hairline
                            // falls between the screen's pixels and comes out thin
                            // on one book and full on the next; this one doesn't.
                            height: Math.max(1, shelf.rule * slot.size)
                            antialiasing: spine.leaning
                            color: spine.paleArt ? Qt.rgba(0.12, 0.11, 0.1, 0.4)
                                 : spine.hasArt ? Qt.rgba(0.957, 0.945, 0.918, 0.45)
                                 : Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.35)
                        }
                    }
                    // Cloth is ruled in gilt instead, a thick line and a thin one
                    // inside it, as a library binding is.
                    Repeater {
                        model: shelf.spineStyle === "cloth" && !shelf.faceOut ? 4 : 0
                        delegate: Rectangle {
                            required property int index
                            readonly property bool thick: index === 0 || index === 3
                            readonly property int head: Math.round(spine.height * 0.07)
                            readonly property int foot: Math.round(spine.height * 0.93) - Math.round(2 * slot.size)
                            y: index === 0 ? head : index === 1 ? head + Math.max(2, Math.round(5 * slot.size))
                             : index === 2 ? foot - Math.max(2, Math.round(4 * slot.size)) : foot
                            width: spine.width
                            height: Math.max(1, Math.round((thick ? 2 : 1) * slot.size))
                            antialiasing: spine.leaning
                            color: Qt.rgba(spine.gilt.r, spine.gilt.g, spine.gilt.b, thick ? 0.75 : 0.6)
                        }
                    }
                    // How the title is set, chosen by the title as the color is,
                    // so a row is many books, not one book many times: bold, as
                    // most are; in a book weight; or, when short, in small capitals.
                    // A series' volumes are all set alike, in the book weight:
                    // its narrowest, so the longest title of the set still goes.
                    readonly property bool inSet: (slot.modelData.series || "") !== ""
                    readonly property int face: inSet ? 1 : shelf.hash((slot.modelData.title || "") + "·") % 3
                    readonly property string titleText: slot.modelData.title || ""
                    readonly property bool smallCaps: face === 2 && titleText.length <= 18
                    readonly property int titleSize: Math.round(Math.max(10, Math.min(15, spine.usualWidth * 0.42)))
                    readonly property int lines: spine.usualWidth >= 54 ? 4 : spine.usualWidth >= 42 ? 3 : spine.usualWidth >= 30 ? 2 : 1
                    // The author's surname at the foot, as spines have it, where
                    // the title still goes at its full size beside it: never at
                    // the title's cost.
                    readonly property string surname: {
                        const words = (slot.modelData.author || "").trim().split(/\s+/)
                        return words.length > 0 ? words[words.length - 1] : ""
                    }
                    readonly property real length: spine.usualHeight * 0.74
                    TextMetrics {
                        id: titleWidth
                        font: title.font
                        text: spine.titleText
                    }
                    TextMetrics {
                        id: authorWidth
                        font: byline.font
                        text: byline.text
                    }
                    // The name whole, or not at all; and no more than a fifth of
                    // the spine.
                    readonly property real authorLength: Math.ceil(authorWidth.advanceWidth) + 4
                    // Not on a series' volumes: standing together, a set says
                    // whose it is without each of them saying it again.
                    readonly property bool withAuthor: !inSet && surname.length > 1 && spine.usualWidth >= 24
                        && authorLength <= spine.usualHeight * 0.2
                        && titleWidth.advanceWidth <= (length - authorLength - 8) * (lines > 1 ? 1.7 : 1)
                    readonly property color ink: shelf.spineStyle === "cloth" ? spine.gilt : spine.paleArt ? "#1f1c18" : spine.hasArt ? "#f4f1ea" : theme.foreground
                    // The title, down the spine, between the bands: on one line
                    // if it will go, on two across a thick spine, a little
                    // smaller before it's cut short.
                    Label {
                        id: title
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: spine.withAuthor ? -(spine.authorLength + 8) / 2 * spine.lettered : 0
                        z: spine.flat ? 2 : 0
                        width: Math.round(spine.length - (spine.withAuthor ? spine.authorLength + 8 : 0))
                        height: spine.usualWidth - 6
                        rotation: 90
                        scale: spine.lettered
                        transform: Scale { origin.x: title.width / 2; origin.y: title.height / 2; xScale: slot.lettersWide; yScale: slot.lettersTall }
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: spine.titleText
                        font.family: "Noto Serif"
                        font.weight: spine.face === 1 ? Font.Normal : spine.smallCaps ? Font.DemiBold : Font.Bold
                        font.capitalization: spine.smallCaps ? Font.SmallCaps : Font.MixedCase
                        font.letterSpacing: spine.smallCaps ? 0.6 : 0
                        font.pixelSize: spine.titleSize
                        fontSizeMode: Text.Fit
                        minimumPixelSize: 9
                        // Unwrapped on one line, or the fitting sees nothing too
                        // wide and cuts the line it can't show.
                        wrapMode: spine.lines > 1 ? Text.WordWrap : Text.NoWrap
                        maximumLineCount: spine.lines
                        lineHeight: 0.9
                        elide: Text.ElideRight
                        color: spine.ink
                        // Edged faintly in dark over a picture, so a busy one
                        // doesn't break up its letters.
                        style: spine.hasArt ? Text.Outline : Text.Normal
                        styleColor: spine.paleArt ? Qt.rgba(1, 1, 1, 0.45) : Qt.rgba(0, 0, 0, 0.45)
                    }
                    Label {
                        id: byline
                        visible: spine.withAuthor
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: (spine.length / 2 - spine.authorLength / 2) * spine.lettered
                        z: spine.flat ? 2 : 0
                        width: spine.authorLength
                        height: spine.usualWidth - 6
                        rotation: 90
                        scale: spine.lettered
                        transform: Scale { origin.x: byline.width / 2; origin.y: byline.height / 2; xScale: slot.lettersWide; yScale: slot.lettersTall }
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: spine.surname.toUpperCase()
                        font.family: "Noto Serif"
                        font.pixelSize: Math.max(8, Math.min(10, Math.round(spine.titleSize * 0.66)))
                        font.letterSpacing: 0.8
                        color: spine.ink
                        opacity: 0.8
                    }
                    // Rounded, as a spine is: darker at its edges, over all that's
                    // printed on it, so the title and rules go round with it.
                    Rectangle {
                        anchors.fill: parent
                        z: 1
                        antialiasing: spine.leaning
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0; color: Qt.rgba(0, 0, 0, spine.flat ? 0.38 : 0.3) }
                            GradientStop { position: 0.22; color: Qt.rgba(1, 1, 1, 0.07) }
                            GradientStop { position: 0.55; color: "transparent" }
                            GradientStop { position: 1; color: Qt.rgba(0, 0, 0, spine.flat ? 0.42 : 0.32) }
                        }
                        // A jacket's gloss, faint, down the curve's crest.
                        Rectangle {
                            x: Math.round(parent.width * 0.2)
                            width: Math.max(1, Math.round(parent.width * 0.06))
                            height: parent.height
                            visible: spine.hasArt && shelf.spineStyle === "printed"
                            color: Qt.rgba(1, 1, 1, 0.06)
                            antialiasing: spine.leaning
                        }
                    }
                }

                // The front cover, edge on until the book turns.
                BookCover {
                    id: front
                    x: slot.spineShown
                    // Its size only once it's turned into sight: edge on,
                    // it needn't be laid out again whenever the book's is.
                    width: visible ? slot.coverWidth : 96
                    height: visible ? slot.height : 144
                    visible: slot.angle > 1
                    showsProgress: false
                    unit: slot.size
                    book: slot.modelData
                    // Its picture only where it can be seen, or is about to be:
                    // the chosen book, one held out or under the pointer, and
                    // any that's turned; not hundreds kept for spines alone.
                    active: visible || slot.current || slot.held || hover.containsMouse
                    // Turned, its edges and the line round it would be cut in
                    // steps: drawn whole, a little past its edges, and turned
                    // as one picture, as its spine is.
                    layer.enabled: slot.pictured
                    layer.smooth: true
                    layer.sourceRect: Qt.rect(-2, -2, width + 4, height + 4)
                    transform: Rotation {
                        origin.x: 0
                        origin.y: front.height / 2
                        axis { x: 0; y: 1; z: 0 }
                        angle: 90 - slot.angle
                    }
                }
            }

            // A click opens the book; held, it comes out to be looked at, and
            // goes back when let go. A held press is no click. A right click
            // chooses it and asks for its menu.
            MouseArea {
                id: hover
                anchors.fill: parent
                // Keep both the lifted top and the original foot clickable.
                anchors.topMargin: Math.min(0, box.y)
                hoverEnabled: true
                onPositionChanged: mouse => {
                    if (!pressed)
                        shelf.pointAt(slot.index, mapToItem(shelf, mouse.x, mouse.y))
                }
                onExited: if (shelf.pointed === slot.index) shelf.pointed = -1
                cursorShape: Qt.PointingHandCursor
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                pressAndHoldInterval: 300
                onClicked: mouse => {
                    // Touch taps go through touchHit below (tap to preview cover,
                    // tap cover again to open); mouse clicks open directly.
                    if (mouse.source !== Qt.MouseEventNotSynthesized)
                        return
                    // Not while the case grows or shrinks: the book under
                    // the pointer then isn't the one that was clicked for,
                    // as a double click's second finds.
                    if (shelf.resizingBooks)
                        return
                    shelf.currentIndex = slot.index
                    if (mouse.button === Qt.RightButton) {
                        const at = mapToItem(shelf, mouse.x, mouse.y)
                        shelf.menuAsked(slot.index, at.x, at.y)
                    } else {
                        shelf.activated()
                    }
                }
                onPressAndHold: mouse => {
                    if (mouse.source !== Qt.MouseEventNotSynthesized)
                        return
                    if (mouse.button !== Qt.LeftButton)
                        return
                    shelf.currentIndex = slot.index
                    shelf.touchPeek = false
                    shelf.peeking = slot.index
                }
                onReleased: if (shelf.peeking === slot.index && !shelf.touchPeek) shelf.peeking = -1
                onCanceled: if (shelf.peeking === slot.index && !shelf.touchPeek) shelf.peeking = -1
            }

            // Touch hit target spanning both the spine and the turned-out front
            // cover: first tap brings the cover out, tapping the shown cover
            // opens the book, and swiping away puts it back on the shelf.
            Item {
                id: touchHit
                x: box.x
                y: Math.min(0, box.y)
                width: box.width
                height: slot.height - Math.min(0, box.y)
                TapHandler {
                    acceptedDevices: PointerDevice.TouchScreen
                    longPressThreshold: 0.45
                    property bool menuOpened: false
                    onPressedChanged: if (pressed) menuOpened = false
                    onLongPressed: {
                        if (shelf.resizingBooks)
                            return
                        menuOpened = true
                        shelf.currentIndex = slot.index
                        const at = touchHit.mapToItem(shelf, point.position.x, point.position.y)
                        shelf.menuAsked(slot.index, at.x, at.y)
                    }
                    onTapped: {
                        if (shelf.resizingBooks || menuOpened)
                            return
                        shelf.currentIndex = slot.index
                        if (shelf.peeking === slot.index) {
                            shelf.activated()
                        } else {
                            shelf.touchPeek = true
                            shelf.peeking = slot.index
                        }
                    }
                }
                Item {
                    id: coverDismissGrab
                    visible: false
                    width: 1
                    height: 1
                }
                DragHandler {
                    target: coverDismissGrab
                    acceptedDevices: PointerDevice.TouchScreen
                    grabPermissions: PointerHandler.CanTakeOverFromAnything | PointerHandler.ApproachWithinBounds
                    enabled: shelf.peeking === slot.index
                    onActiveChanged: if (!active) { coverDismissGrab.x = 0; coverDismissGrab.y = 0 }
                    onTranslationChanged: if (active && Math.hypot(translation.x, translation.y) >= 48) shelf.peeking = -1
                }
            }
        }
    }

    // The board above shades the books' heads as it does the wall.
    Repeater {
        model: shelf.fullBleed ? shelf.boards : 0
        delegate: Rectangle {
            required property int index
            z: 10
            y: shelf.caseTop + index * shelf.rowHeight
            width: shelf.width
            height: Math.round(shelf.headroom + shelf.bookHeight * 0.22)
            gradient: Gradient {
                GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.3 * shelf.shade) }
                GradientStop { position: 1; color: "transparent" }
            }
        }
    }
}
