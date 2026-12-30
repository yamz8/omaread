import QtQuick
import QtQuick.Controls
import QtQuick.Shapes

// The voice's controls, in the middle of the footer while a book is read
// aloud: back and on a sentence, pause, the voice itself as a few bars that
// move as it speaks, and its speed. Before that the footer keeps still, and
// offers to listen only under the pointer.
Item {
    id: bar
    objectName: "listeningBar"
    readonly property var speaker: backend.speaker
    readonly property bool playing: speaker.state === "playing"
    readonly property bool busy: speaker.state === "waking" || (playing && speaker.waiting)
    // The pointer is over the footer, so the offer shows.
    property bool offered: false
    readonly property bool offering: !speaker.active && offered && !speaker.settingUp
    implicitWidth: speaker.active ? controls.width : offer.width
    visible: speaker.active || offering || speaker.settingUp

    component Sign: Item {
        id: sign
        property string path
        property string tip
        property real size: Math.round(win.uiSize * 0.78)
        signal pressed()
        width: Math.round(win.uiSize * 1.9)
        height: bar.height
        Accessible.role: Accessible.Button
        Accessible.name: tip.replace(/\s*\(.*\)$/, "")
        Accessible.onPressAction: pressed()
        Shape {
            anchors.centerIn: parent
            width: 12
            height: 12
            scale: sign.size / 12
            preferredRendererType: Shape.CurveRenderer
            // The way on is to the right, and with a right-to-left language to the left.
            transform: Scale { origin.x: 6; xScale: win.rightToLeft ? -1 : 1 }
            ShapePath {
                strokeWidth: -1
                fillColor: area.containsMouse ? theme.foreground : win.muted
                PathSvg { path: sign.path }
            }
        }
        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: sign.pressed()
            ToolTip.visible: containsMouse
            ToolTip.delay: 600
            ToolTip.text: sign.tip
        }
    }

    Row {
        id: controls
        anchors.centerIn: parent
        height: parent.height
        visible: bar.speaker.active
        Sign {
            objectName: "previousSentence"
            path: "M1 1H3V11H1Z M11 1V11L4 6Z"
            tip: qsTr("Back a sentence  (Shift+←)")
            onPressed: bar.speaker.previousSentence()
        }
        Sign {
            objectName: "playPause"
            path: bar.speaker.state === "paused" ? "M2 0.5V11.5L11.5 6Z" : "M2 1H5V11H2Z M7 1H10V11H7Z"
            tip: bar.speaker.state === "paused" ? qsTr("Go on  (L)") : qsTr("Pause  (L)")
            onPressed: win.toggleListening()
        }
        Sign {
            objectName: "nextSentence"
            path: "M9 1H11V11H9Z M1 1V11L8 6Z"
            tip: qsTr("On a sentence  (Shift+→)")
            onPressed: bar.speaker.nextSentence()
        }
        Item { width: 8; height: 1 }

        // The voice, as it sounds: the middle bars hear it now, the outer
        // ones a moment later, so it spreads. Waiting, they breathe in turn.
        Row {
            id: meter
            anchors.verticalCenter: parent.verticalCenter
            spacing: 3
            readonly property real tall: Math.round(win.uiSize * 1.15)
            property var past: [0, 0, 0, 0, 0, 0, 0, 0, 0]
            property real breath: 0
            Timer {
                interval: 33
                repeat: true
                running: bar.playing && !bar.busy
                onTriggered: meter.past = [bar.speaker.level].concat(meter.past.slice(0, 8))
                onRunningChanged: if (!running) meter.past = [0, 0, 0, 0, 0, 0, 0, 0, 0]
            }
            NumberAnimation on breath {
                running: bar.busy
                from: 0
                to: 1
                duration: 1100
                loops: Animation.Infinite
            }
            Repeater {
                model: 7
                delegate: Rectangle {
                    required property int index
                    readonly property int off: Math.abs(index - 3)
                    readonly property real reach: [1, 0.82, 0.6, 0.38][off]
                    readonly property real strength: bar.busy
                        ? 0.12 + 0.38 * Math.pow(Math.max(0, Math.sin((meter.breath - index / 9) * 2 * Math.PI)), 2)
                        : meter.past[off * 2] * reach
                    anchors.verticalCenter: parent.verticalCenter
                    width: 3
                    height: Math.max(3, meter.tall * strength)
                    radius: Math.min(1.5, theme.radius)
                    color: bar.speaker.state === "paused" ? win.muted : win.accentInk
                    Behavior on height { NumberAnimation { duration: 60 } }
                }
            }
        }
        Item { width: 8; height: 1 }
        Label {
            objectName: "voiceSpeed"
            anchors.verticalCenter: parent.verticalCenter
            readonly property bool waking: bar.speaker.state === "waking"
            text: waking ? qsTr("Waking the voice…") : win.speedName(backend.voiceSpeed)
            color: speedArea.containsMouse && !waking ? theme.foreground : win.muted
            font.family: win.mono
            font.pixelSize: win.figureSize
            leftPadding: 4
            rightPadding: 4
            MouseArea {
                id: speedArea
                anchors.fill: parent
                enabled: !parent.waking
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: win.stepSpeed(1, true)
                ToolTip.visible: containsMouse
                ToolTip.delay: 600
                ToolTip.text: qsTr("Speed  (< >)")
            }
        }
    }

    Label {
        id: offer
        objectName: "listenOffer"
        anchors.centerIn: parent
        visible: !bar.speaker.active
        text: bar.speaker.settingUp ? qsTr("Setting up the voice…") : qsTr("Listen")
        color: offerArea.containsMouse ? theme.foreground : win.muted
        font.family: win.mono
        font.pixelSize: win.figureSize
        Accessible.role: Accessible.Button
        Accessible.onPressAction: win.toggleListening()
        MouseArea {
            id: offerArea
            anchors.fill: parent
            anchors.margins: -6
            enabled: !bar.speaker.settingUp
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: if (!win.busy) win.toggleListening()
            ToolTip.visible: containsMouse
            ToolTip.delay: 600
            ToolTip.text: qsTr("Read aloud from this page  (L)")
        }
    }
}
