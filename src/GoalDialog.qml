import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The daily reading goal: today against it, the last seven days, and how
// many in a row it was met. Left and Right change it; Escape closes.
Popup {
    id: goalDialog
    objectName: "goalDialog"
    anchors.centerIn: Overlay.overlay
    width: Math.min(Math.round(win.uiSize * 30), win.width - 48)
    modal: true
    focus: true
    padding: 22
    Overlay.modal: win.dimmer
    enter: Transition {}
    exit: Transition {}
    background: DialogBackground {}
    onOpened: goalPanel.forceActiveFocus()

    readonly property var stats: backend.readingStats
    readonly property var choices: [0, 5, 10, 15, 20, 30, 45, 60, 90, 120, 180]
    // To the next choice either way, from a goal that may be none of them.
    function step(by) {
        const goal = backend.dailyGoal
        const next = by > 0 ? choices.find(c => c > goal) : choices.filter(c => c < goal).pop()
        if (next !== undefined)
            backend.dailyGoal = next
    }

    contentItem: FocusScope {
        id: goalPanel
        implicitHeight: goalColumn.implicitHeight
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        Keys.onLeftPressed: goalDialog.step(win.rightToLeft ? 1 : -1)
        Keys.onRightPressed: goalDialog.step(win.rightToLeft ? -1 : 1)
        Keys.onPressed: event => { if (event.key === Qt.Key_G) { goalDialog.close(); event.accepted = true } }

        ColumnLayout {
            id: goalColumn
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: 12

            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignLeft
                text: qsTr("Reading goal")
                color: theme.colors.bright_foreground || theme.foreground
                font.pixelSize: Math.round(win.uiSize * 4 / 3)
                font.weight: Font.DemiBold
            }
            Label {
                objectName: "goalToday"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignLeft
                wrapMode: Text.Wrap
                text: [goalDialog.stats.goal === 0 ? qsTr("Today %1").arg(win.minutes(goalDialog.stats.today))
                       : goalDialog.stats.met ? qsTr("Today's reading goal reached")
                       : qsTr("Today %1 of %2").arg(win.minutes(goalDialog.stats.today)).arg(win.minutes(goalDialog.stats.goal)),
                       goalDialog.stats.streak > 0 ? qsTr("%Ln days in a row", "", goalDialog.stats.streak) : ""]
                      .filter(t => t !== "").join("  ·  ")
            }
            // The last seven days, today at the end: a bar each, in the accent
            // where the goal was met, and a line across at the goal.
            Item {
                id: chart
                Layout.fillWidth: true
                Layout.topMargin: 8
                implicitHeight: Math.round(win.uiSize * 10)
                readonly property real foot: height - Math.round(win.uiSize * 1.8)
                readonly property real head: Math.round(win.uiSize * 1.6)
                readonly property real most: Math.max(10, goalDialog.stats.goal, ...goalDialog.stats.days.map(d => d.minutes))
                function tall(minutes) { return (foot - head) * minutes / most }

                Repeater {
                    model: goalDialog.stats.days
                    delegate: Item {
                        id: day
                        required property int index
                        required property var modelData
                        width: chart.width / 7
                        height: chart.height
                        x: (win.rightToLeft ? 6 - index : index) * width
                        Accessible.role: Accessible.StaticText
                        Accessible.name: dayName.text + ": " + win.minutes(modelData.minutes)
                        Rectangle {
                            id: bar
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: Math.round(parent.width * 0.5)
                            height: Math.max(2, chart.tall(day.modelData.minutes))
                            y: chart.foot - height
                            radius: Math.min(3, theme.radius, height / 2)
                            color: day.modelData.met ? theme.accent
                                 : Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.28)
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.bottom: bar.top
                            anchors.bottomMargin: 3
                            visible: day.modelData.minutes > 0
                            text: win.number(day.modelData.minutes)
                            font.family: win.mono
                            font.pixelSize: win.figureSize
                            color: win.muted
                            // Over the goal's line, where it stands on it.
                            background: Rectangle { color: theme.background }
                        }
                        Label {
                            id: dayName
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.bottom: parent.bottom
                            text: {
                                void translator.language
                                return Qt.locale().standaloneDayName(day.modelData.weekday, Locale.ShortFormat)
                            }
                            font.pixelSize: Math.round(win.uiSize * 6 / 7)
                            font.weight: day.index === 6 ? Font.DemiBold : Font.Normal
                            color: day.index === 6 ? theme.foreground : win.muted
                        }
                    }
                }
                Rectangle {
                    visible: goalDialog.stats.goal > 0
                    width: parent.width
                    height: 1
                    z: -1
                    y: Math.round(chart.foot - chart.tall(goalDialog.stats.goal))
                    color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.4)
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 6
                spacing: 8
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignLeft
                    text: qsTr("Each day")
                }
                DialogButton {
                    implicitWidth: 40
                    text: "−"
                    focusPolicy: Qt.NoFocus
                    enabled: backend.dailyGoal > 0
                    opacity: enabled ? 1 : 0.4
                    Accessible.name: qsTr("A smaller goal")
                    onClicked: goalDialog.step(-1)
                }
                Label {
                    objectName: "goalChosen"
                    Layout.preferredWidth: Math.round(win.uiSize * 6)
                    horizontalAlignment: Text.AlignHCenter
                    text: backend.dailyGoal === 0 ? qsTr("No goal") : win.minutes(backend.dailyGoal)
                    font.weight: Font.DemiBold
                }
                DialogButton {
                    implicitWidth: 40
                    text: "+"
                    focusPolicy: Qt.NoFocus
                    enabled: backend.dailyGoal < 180
                    opacity: enabled ? 1 : 0.4
                    Accessible.name: qsTr("A larger goal")
                    onClicked: goalDialog.step(1)
                }
            }
            Label {
                Layout.fillWidth: true
                Layout.topMargin: 6
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("← → to change  ·  Esc to close")
                color: win.muted
                font.pixelSize: Math.round(win.uiSize * 6 / 7)
            }
        }
    }
}
