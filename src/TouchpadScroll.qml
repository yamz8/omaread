import QtQuick

// A touchpad's two-finger swipe through a view that rests on whole rows. The
// view follows the fingers, and when they lift it goes on to the row it was
// heading for: however short the swipe, never back to the one it left. A
// mouse wheel's notches, which come without a phase, are left to the view.
WheelHandler {
    id: swipe

    required property Flickable view
    // A row's height, and the scroll offsets of the first row and the last.
    property real step: 0
    property real first: 0
    property real last: 0
    // How far this swipe has moved the view, to know which way it went.
    property real travelled: 0

    target: null
    // Qt on Wayland calls every pointer on a seat with a touchpad a touchpad,
    // the mouse included.
    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad

    onWheel: event => {
        if (event.phase === Qt.NoScrollPhase) {
            event.accepted = false
            return
        }
        if (event.phase === Qt.ScrollBegin) {
            glide.stop()
            travelled = 0
        }
        if (event.phase === Qt.ScrollEnd) {
            settle()
            return
        }
        const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y / 8
        if (dy === 0)
            return
        glide.stop()
        const before = view.contentY
        view.contentY = Math.max(first, Math.min(last, view.contentY - dy))
        travelled += view.contentY - before
        // Fingers lifted without an end said: settle all the same.
        rest.restart()
    }

    function settle() {
        rest.stop()
        if (!(step > 0))
            return
        const at = (view.contentY - first) / step
        const row = Math.abs(travelled) < 2 ? Math.round(at)
                  : travelled > 0 ? Math.ceil(at - 0.02) : Math.floor(at + 0.02)
        travelled = 0
        const to = Math.max(first, Math.min(last, first + row * step))
        if (Math.abs(to - view.contentY) < 0.5)
            return
        glide.from = view.contentY
        glide.to = to
        glide.start()
    }

    property Timer rest: Timer {
        interval: 200
        onTriggered: swipe.settle()
    }
    property NumberAnimation glide: NumberAnimation {
        target: swipe.view
        property: "contentY"
        duration: 260
        easing.type: Easing.OutCubic
    }
}
