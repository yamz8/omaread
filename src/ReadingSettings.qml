import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// How a flowing book's text is set. It sits at the bottom without dimming
// the page, so each change shows on the text behind it. Up and Down choose
// a setting, Left and Right change it, and S or Escape close it.
Popup {
    id: settings
    // A font only tried goes back to the one before, as with Escape. The page
    // has the keys again, not whatever had them before.
    onClosed: {
        if (picking)
            dropFont()
        if (backend.open)
            win.giveKeysBack()
    }
    // Closing the window doesn't keep one either.
    Connections {
        target: win
        function onClosing() { if (settings.picking) settings.dropFont() }
    }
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
    // Among the fonts, Escape goes back to the settings instead.
    closePolicy: picking ? Popup.CloseOnPressOutside : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: 16
    background: Rectangle {
        color: win.panel
        border.color: win.edge
        radius: theme.radius
    }

    property int row: 0
    // In a window too short for them all, the rows close up.
    readonly property int rowHeight: Math.min(Math.round(win.uiSize * 2.7),
        Math.floor((win.height - 16 - 2 * padding - keysHint.implicitHeight - keysHint.Layout.topMargin) / rows.length) - settingsColumn.spacing)
    readonly property var rows: [
        { key: "typeface", label: qsTr("Typeface"),
          options: [{ value: "serif", label: qsTr("Serif") }, { value: "sans", label: qsTr("Sans") },
                    { value: "other", label: otherFont ? backend.typeface : qsTr("Other…") }] },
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
        // A window too narrow for two shows one, and says why here.
        { key: "facingPages", label: backend.facingPages && !win.roomForTwo ? qsTr("Pages: two need a wider window") : qsTr("Pages"),
          options: [{ value: false, label: qsTr("One") }, { value: true, label: qsTr("Two") }] },
        { key: "transition", label: qsTr("Page turn"),
          options: backend.transitions.map(kind => ({ value: kind, label: win.transitionName(kind) })) }
    ].concat(english ? [
        { key: "voice", label: qsTr("Voice"),
          options: backend.speaker.voices.map(voice => ({ value: voice.id, label: voice.name })) }
    ] : [], [
        { key: "voiceSpeed", label: qsTr("Voice speed"),
          options: backend.speaker.speeds.map(speed => ({ value: speed, label: win.speedName(speed) })) }
    ])
    // The voices named are English ones; a book in another language is read by its own.
    readonly property bool english: backend.language === "" || /^en\b/i.test(backend.language)
    // Any font installed can set the book: the typeface is then its name.
    readonly property bool otherFont: backend.typeface !== "serif" && backend.typeface !== "sans"
    property bool picking: false
    property var families: []
    property string typefaceBefore
    readonly property var found: {
        const words = fontSearch.text.toLowerCase().split(" ").filter(w => w !== "")
        return families.filter(f => words.every(w => f.toLowerCase().includes(w)))
    }
    function pickFont() {
        families = backend.fontFamilies()
        typefaceBefore = backend.typeface
        fontSearch.text = ""
        picking = true
        fontSearch.forceActiveFocus()
        fontList.currentIndex = Math.max(0, found.indexOf(backend.typefaceFamily))
        fontList.positionViewAtIndex(fontList.currentIndex, ListView.Center)
    }
    // Each font moved to is tried on the page behind.
    function tryFont(index) {
        if (index < 0 || index >= found.length)
            return
        fontList.currentIndex = index
        fontTrial.restart()
    }
    function keepFont(index) {
        if (index < 0 || index >= found.length)
            return
        backend.typeface = found[index]
        leaveFonts()
    }
    function dropFont() {
        backend.typeface = typefaceBefore
        leaveFonts()
    }
    // The first match is tried as the words change; with none of them, or none
    // like them, the page is back in the font it had.
    function searchFonts() {
        fontList.positionViewAtBeginning()
        if (fontSearch.text.trim() !== "" && found.length > 0)
            return tryFont(0)
        fontTrial.stop()
        backend.typeface = typefaceBefore
        fontList.currentIndex = Math.max(0, found.indexOf(backend.typefaceFamily))
        fontList.positionViewAtIndex(fontList.currentIndex, ListView.Center)
    }
    function leaveFonts() {
        fontTrial.stop()
        picking = false
        fontSearch.focus = false
        panel.forceActiveFocus()
    }
    // Setting a long chapter takes a moment, so a held arrow tries only the last.
    Timer {
        id: fontTrial
        interval: 120
        onTriggered: if (settings.found[fontList.currentIndex]) backend.typeface = settings.found[fontList.currentIndex]
    }

    function current(key) { return key === "size" ? 0 : key === "typeface" && otherFont ? "other" : backend[key] }
    function choose(key, value) {
        if (key === "size")
            win.resize(value)
        else if (value === "other")
            pickFont()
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
    onAboutToShow: { row = 0; picking = false; panel.forceActiveFocus() }

    FocusScope {
        id: panel
        implicitWidth: settingsColumn.implicitWidth
        implicitHeight: settings.picking ? fontColumn.implicitHeight : settingsColumn.implicitHeight
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        Keys.enabled: !settings.picking
        Keys.onUpPressed: settings.row = Math.max(0, settings.row - 1)
        Keys.onDownPressed: settings.row = Math.min(settings.rows.length - 1, settings.row + 1)
        // Mirrored rows run the other way, so the arrow keys follow what's seen.
        Keys.onLeftPressed: settings.step(win.rightToLeft ? 1 : -1)
        Keys.onRightPressed: settings.step(win.rightToLeft ? -1 : 1)
        // The panel has the keyboard, so the window's S shortcut doesn't reach it.
        Keys.onPressed: event => { if (event.key === Qt.Key_S) { settings.close(); event.accepted = true } }

        ColumnLayout {
            id: settingsColumn
            visible: !settings.picking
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
                    implicitHeight: settings.rowHeight
                    radius: Math.min(4, theme.radius)
                    color: settings.row === index ? Qt.rgba(theme.colors.selection.r, theme.colors.selection.g,
                                                              theme.colors.selection.b, 0.5) : "transparent"

                    // A selected option in every row still leaves one row
                    // controlled by the keyboard. Mark that row at the edge.
                    Rectangle {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 3
                        height: Math.round(win.uiSize * 1.6)
                        color: win.panelAccent
                        visible: settings.row === settingRow.index
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 8
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: settingRow.modelData.label
                            color: settings.row === settingRow.index ? theme.foreground : win.panelMuted
                            font.weight: settings.row === settingRow.index ? Font.DemiBold : Font.Normal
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
                                implicitWidth: Math.max(Math.round(win.uiSize * 4.2), Math.min(Math.round(win.uiSize * 14), choiceLabel.implicitWidth + 24))
                                implicitHeight: Math.min(Math.round(win.uiSize * 2), settings.rowHeight - 2)
                                radius: Math.min(4, theme.radius)
                                color: chosen ? theme.accent : "transparent"
                                border.color: chosen || readout ? "transparent" : theme.colors.selection
                                Label {
                                    id: choiceLabel
                                    anchors.centerIn: parent
                                    width: Math.min(implicitWidth, choice.width - 16)
                                    elide: Text.ElideRight
                                    text: choice.modelData.label
                                    color: choice.chosen ? theme.accentForeground : theme.foreground
                                    font.family: settingRow.modelData.key === "typeface" && choice.modelData.value === "serif" ? "Noto Serif"
                                               : choice.modelData.value === "other" && settings.otherFont ? backend.typefaceFamily : "Noto Sans"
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
                id: keysHint
                Layout.fillWidth: true
                Layout.topMargin: 6
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("↑ ↓ to choose  ·  ← → to change  ·  S to close")
                color: win.panelMuted
                font.pixelSize: Math.round(win.uiSize * 6 / 7)
            }
        }

        // The fonts installed, each name in its own letters.
        ColumnLayout {
            id: fontColumn
            visible: settings.picking
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: 6

            FindField {
                id: fontSearch
                objectName: "fontSearch"
                Layout.fillWidth: true
                placeholder: qsTr("Search fonts")
                onTextEdited: settings.searchFonts()
                Keys.onUpPressed: settings.tryFont(fontList.currentIndex - 1)
                Keys.onDownPressed: settings.tryFont(fontList.currentIndex + 1)
                Keys.onReturnPressed: settings.keepFont(fontList.currentIndex)
                Keys.onEnterPressed: settings.keepFont(fontList.currentIndex)
                Keys.onEscapePressed: settings.dropFont()
                Keys.onPressed: event => {
                    if (event.key !== Qt.Key_PageUp && event.key !== Qt.Key_PageDown)
                        return
                    const to = fontList.currentIndex + (event.key === Qt.Key_PageDown ? 6 : -6)
                    settings.tryFont(Math.max(0, Math.min(settings.found.length - 1, to)))
                    event.accepted = true
                }
            }
            ListView {
                id: fontList
                objectName: "fontList"
                readonly property int rowHeight: Math.round(win.uiSize * 2.4)
                Layout.fillWidth: true
                // As tall however few are found, so the panel holds still.
                Layout.preferredHeight: Math.min(rowHeight * 6, Math.round(win.height * 0.4))
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                highlightMoveDuration: 0
                model: settings.found
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    id: fontRow
                    required property int index
                    required property string modelData
                    width: ListView.view.width
                    height: fontList.rowHeight
                    radius: Math.min(4, theme.radius)
                    color: ListView.isCurrentItem ? theme.colors.selection : "transparent"
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData
                    Accessible.onPressAction: settings.keepFont(index)
                    // Some themes' selection is the panel's own color, so the
                    // row is marked at the edge, as in the settings.
                    Rectangle {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 3
                        height: Math.round(win.uiSize * 1.6)
                        color: win.panelAccent
                        visible: fontRow.ListView.isCurrentItem
                    }
                    Label {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 16
                        verticalAlignment: Text.AlignVCenter
                        horizontalAlignment: Text.AlignLeft
                        text: fontRow.modelData
                        textFormat: Text.PlainText
                        font.family: fontRow.modelData
                        font.pixelSize: Math.round(win.uiSize * 1.15)
                        color: theme.foreground
                        elide: Text.ElideRight
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: settings.keepFont(fontRow.index)
                    }
                }
                Label {
                    anchors.centerIn: parent
                    visible: settings.picking && settings.found.length === 0
                    text: qsTr("No fonts match")
                    color: win.panelMuted
                }
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("↑ ↓ to try a font  ·  Enter to keep it  ·  Esc to go back")
                color: win.panelMuted
                font.pixelSize: Math.round(win.uiSize * 6 / 7)
            }
        }
    }
}
