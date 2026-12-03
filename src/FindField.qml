import QtQuick
import QtQuick.Controls

// The field of a find bar, in a book or the library: a magnifier and the
// words, straight on the bar, which is box enough without one of its own.
TextField {
    id: field
    property string placeholder

    implicitHeight: Math.round(win.uiSize * 2.4)
    topPadding: 0
    bottomPadding: 0
    leftPadding: Math.round(win.uiSize * 1.8)
    rightPadding: 0
    verticalAlignment: TextInput.AlignVCenter
    Accessible.name: placeholder
    background: Item {}

    // Drawn, so it takes the theme's colors.
    Canvas {
        x: 0
        anchors.verticalCenter: parent.verticalCenter
        width: Math.round(win.uiSize * 0.95)
        height: width
        readonly property color ink: win.muted
        onInkChanged: requestPaint()
        onPaint: {
            const g = getContext("2d")
            g.reset()
            g.strokeStyle = ink
            g.lineWidth = 1.5
            g.lineCap = "round"
            const r = width * 0.32
            g.beginPath()
            g.arc(r + 1, r + 1, r, 0, 2 * Math.PI)
            g.stroke()
            g.beginPath()
            g.moveTo(r * 1.7 + 1, r * 1.7 + 1)
            g.lineTo(width - 1, height - 1)
            g.stroke()
        }
    }
    // Its own placeholder: Material's would float up to where an outline was.
    Label {
        anchors.fill: parent
        anchors.leftMargin: field.leftPadding
        verticalAlignment: Text.AlignVCenter
        horizontalAlignment: Text.AlignLeft
        visible: field.text === "" && field.preeditText === ""
        text: field.placeholder
        color: win.muted
        elide: Text.ElideRight
    }
}
