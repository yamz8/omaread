import QtQuick

// The wheel and the touchpad move a view a whole row at a time, never
// freely: a mouse's notch is a row, and so is a short two-finger swipe, with
// a row more for each good length a long swipe goes on. The view glides to
// the row and rests there, the row's top at the view's.
WheelHandler {
    id: steps

    required property Flickable view
    // A row's height, and the scroll offsets of the first row and the last.
    property real step: 0
    property real first: 0
    property real last: 0
    // The offset the view is at, or gliding to; and how to go to a row.
    // A view with its own glide (the bookshelf) gives both.
    property real heading: glide.running ? glide.to : view.contentY
    property var goTo: null
    // With Ctrl held, a view that can be seen from nearer or further is
    // told so instead: a step nearer (-1) or further (1).
    property var zoomBy: null
    property real zoomed: 0

    // A swipe's travel since its last row, in pixels, and the rows it has moved.
    property real gathered: 0
    property int swiped: 0
    property double lastSwiped: 0
    // A wheel's turn not yet a whole notch: a finer wheel sends one in parts.
    property real notched: 0

    target: null
    // Qt on Wayland calls every pointer on a seat with a touchpad a touchpad,
    // the mouse included.
    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad

    onWheel: event => {
        // Taken here, so the view doesn't scroll freely with it too.
        event.accepted = true
        if (zoomBy && (event.modifiers & Qt.ControlModifier)) {
            const turned = event.phase === Qt.NoScrollPhase ? event.angleDelta.y
                         : (event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y / 8) * 2
            if (zoomed * turned < 0)
                zoomed = 0
            zoomed += turned
            while (Math.abs(zoomed) >= 120) {
                zoomBy(zoomed > 0 ? -1 : 1)
                zoomed -= zoomed > 0 ? 120 : -120
            }
            return
        }
        // A touchpad's swipe comes in phases; a wheel's notches come without.
        // A swipe's begin and end carry no movement, and a handler isn't told
        // of them, so a new swipe is known by the pause before it.
        const now = Date.now()
        if (now - lastSwiped > 150) {
            gathered = 0
            swiped = 0
        }
        if (event.phase === Qt.NoScrollPhase) {
            if (notched * event.angleDelta.y < 0)
                notched = 0
            notched += event.angleDelta.y
            while (Math.abs(notched) >= 120) {
                move(notched < 0 ? 1 : -1)
                notched -= notched < 0 ? -120 : 120
            }
            return
        }
        lastSwiped = now
        const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y / 8
        if (gathered * dy < 0)
            gathered = 0
        gathered += dy
        // The first row comes soon, so a short swipe always moves; more take
        // a longer way, so one ordinary swipe is one row.
        if (Math.abs(gathered) >= (swiped === 0 ? 30 : 150)) {
            move(gathered < 0 ? 1 : -1)
            gathered = 0
            swiped += 1
        }
    }

    // On by so many rows from the row the view is at or heading to.
    function move(rows) {
        if (!(step > 0))
            return
        const row = Math.round((heading - first) / step) + rows
        if (goTo) {
            goTo(row)
            return
        }
        const to = Math.max(first, Math.min(last, first + row * step))
        if (Math.abs(to - heading) < 0.5)
            return
        glide.stop()
        glide.from = view.contentY
        glide.to = to
        glide.start()
    }

    property NumberAnimation glide: NumberAnimation {
        target: steps.view
        property: "contentY"
        duration: 220
        easing.type: Easing.OutCubic
    }
}
