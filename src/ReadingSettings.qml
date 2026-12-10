import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// How a flowing book's text is set. It sits at the bottom without dimming
// the page, so each change shows on the text behind it. Up and Down choose
// a setting, Left and Right change it, and S or Escape close it.
Popup {
    id: settings
    // The page has the keys again, not whatever had them before.
    onClosed: if (backend.open) win.giveKeysBack()
    objectName: "settings"
    // There and gone at once, as in Plain and Folio.
    enter: Transition {}
    exit: Transition {}
    x: Math.round((win.width - width) / 2)
    // Over the footer, so no half-line peeks out beneath it.
    y: win.height - height - 8
    width: Math.min(620, win.width - 32)
    modal: false
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: 16
    background: Rectangle {
        color: win.panel
        border.color: win.edge
        radius: theme.radius
    }

    property int row: 0
    readonly property var rows: [
        { key: "typeface", label: qsTr("Typeface"),
          options: [{ value: "serif", label: qsTr("Serif") }, { value: "sans", label: qsTr("Sans") }] },
        { key: "size", label: qsTr("Text size"),
          options: [{ value: -1, label: "A−" }, { value: 0, label: win.percent(backend.textScale / 1.5) }, { value: 1, label: "A+" }] },
        { key: "lineSpacing", label: qsTr("Line spacing"),
          options: [{ value: "compact", label: qsTr("Compact") }, { value: "normal", label: qsTr("Normal") },
                    { value: "relaxed", label: qsTr("Relaxed") }] },
        { key: "columnWidth", label: qsTr("Column"),
          options: [{ value: "narrow", label: qsTr("Narrow") }, { value: "medium", label: qsTr("Medium") },
                    { value: "wide", label: qsTr("Wide") }] },
        { key: "justify", label: qsTr("Alignment"),
          options: [{ value: false, label: qsTr("Ragged") }, { value: true, label: qsTr("Justified") }] },
        { key: "transition", label: qsTr("Page turn"),
          options: backend.transitions.map(kind => ({ value: kind, label: win.transitionName(kind) })) }
    ]
    function current(key) { return key === "size" ? 0 : backend[key] }
    function choose(key, value) {
        if (key === "size")
            win.resize(value)
        else
            backend[key] = value
    }
    // Left and Right step through a row's choices; text size grows and shrinks.
    function step(by) {
        const r = rows[row]
        if (r.key === "size")
            return choose("size", by)
        const at = r.options.findIndex(o => o.value === current(r.key))
        const next = Math.max(0, Math.min(r.options.length - 1, at + by))
        choose(r.key, r.options[next].value)
    }
    // As it starts to appear, so the keys go to it during its opening animation.
    onAboutToShow: { row = 0; panel.forceActiveFocus() }

    FocusScope {
        id: panel
        implicitWidth: settingsColumn.implicitWidth
        implicitHeight: settingsColumn.implicitHeight
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        Keys.onUpPressed: settings.row = Math.max(0, settings.row - 1)
        Keys.onDownPressed: settings.row = Math.min(settings.rows.length - 1, settings.row + 1)
        // Mirrored rows run the other way, so the arrow keys follow what's seen.
        Keys.onLeftPressed: settings.step(win.rightToLeft ? 1 : -1)
        Keys.onRightPressed: settings.step(win.rightToLeft ? -1 : 1)
        // The panel has the keyboard, so the window's S shortcut doesn't reach it.
        Keys.onPressed: event => { if (event.key === Qt.Key_S) { settings.close(); event.accepted = true } }

        ColumnLayout {
            id: settingsColumn
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: 4

            Repeater {
                model: settings.rows
                delegate: Rectangle {
                    id: settingRow
                    required property int index
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: Math.round(win.uiSize * 2.7)
                    radius: Math.min(4, theme.radius)
                    color: settings.row === index ? Qt.rgba(theme.colors.selection.r, theme.colors.selection.g,
                                                              theme.colors.selection.b, 0.5) : "transparent"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 8
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: settingRow.modelData.label
                            color: settings.row === settingRow.index ? theme.foreground : win.muted
                            elide: Text.ElideRight
                        }
                        Repeater {
                            model: settingRow.modelData.options
                            delegate: Rectangle {
                                id: choice
                                required property var modelData
                                readonly property bool isSize: settingRow.modelData.key === "size"
                                readonly property bool chosen: !isSize && settings.current(settingRow.modelData.key) === modelData.value
                                readonly property bool readout: isSize && modelData.value === 0
                                Accessible.role: readout ? Accessible.StaticText : Accessible.RadioButton
                                Accessible.name: settingRow.modelData.label + ": " + choice.modelData.label
                                Accessible.checked: chosen
                                Accessible.onPressAction: if (!readout) settings.choose(settingRow.modelData.key, choice.modelData.value)
                                implicitWidth: Math.max(Math.round(win.uiSize * 4.2), choiceLabel.implicitWidth + 24)
                                implicitHeight: Math.round(win.uiSize * 2)
                                radius: Math.min(4, theme.radius)
                                color: chosen ? theme.accent : "transparent"
                                border.color: chosen || readout ? "transparent" : theme.colors.selection
                                Label {
                                    id: choiceLabel
                                    anchors.centerIn: parent
                                    text: choice.modelData.label
                                    color: choice.chosen ? theme.accentForeground : theme.foreground
                                    font.family: settingRow.modelData.key === "typeface" && choice.modelData.value === "serif"
                                                 ? "Noto Serif" : "Noto Sans"
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    enabled: !choice.readout
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        settings.row = settingRow.index
                                        settings.choose(settingRow.modelData.key, choice.modelData.value)
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                Layout.topMargin: 6
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("↑ ↓ to choose  ·  ← → to change  ·  S to close")
                color: win.muted
                font.pixelSize: Math.round(win.uiSize * 6 / 7)
            }
        }
    }
}
