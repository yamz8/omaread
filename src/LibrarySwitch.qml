import QtQuick
import QtQuick.Controls

// The two libraries side by side, the one on show filled in: a click on
// either shows it, as C does.
Rectangle {
    id: control

    implicitWidth: sides.implicitWidth + 4
    implicitHeight: Math.round(win.uiSize * 2.2)
    radius: Math.min(6, theme.radius)
    color: win.panel
    border.color: win.edge

    Row {
        id: sides
        anchors.centerIn: parent
        height: parent.height - 4
        Repeater {
            model: [{ calibre: false, name: qsTr("Library") }, { calibre: true, name: "Calibre" }]
            delegate: Rectangle {
                id: side
                required property var modelData
                readonly property bool chosen: win.calibreShown === modelData.calibre
                objectName: modelData.calibre ? "showsCalibre" : "showsLibrary"
                width: name.implicitWidth + Math.round(win.uiSize * 1.8)
                height: sides.height
                radius: Math.min(4, theme.radius)
                color: chosen ? theme.accent : "transparent"
                Accessible.role: Accessible.RadioButton
                Accessible.name: modelData.name
                Accessible.checked: chosen
                Accessible.onPressAction: win.showCalibre(modelData.calibre)
                Label {
                    id: name
                    anchors.centerIn: parent
                    text: side.modelData.name
                    color: side.chosen ? theme.accentForeground : area.containsMouse ? theme.foreground : win.panelMuted
                }
                MouseArea {
                    id: area
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: win.showCalibre(side.modelData.calibre)
                    ToolTip.visible: containsMouse && !side.chosen
                    ToolTip.delay: 600
                    ToolTip.text: qsTr("The Calibre library, or yours") + "  (C)"
                }
            }
        }
    }
}
