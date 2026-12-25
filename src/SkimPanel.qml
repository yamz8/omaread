import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Skimming the book: where every page and chapter lies, and a page to look
// at without leaving the one being read. Left and Right move a page,
// Shift with them a chapter, a typed number goes to that page, Enter goes
// there and Escape stays. While a book's pages are still being counted,
// it moves by sections.
Popup {
    id: skim
    // The page has the keys again, not whatever had them before.
    onClosed: if (backend.open) win.giveKeysBack()
    objectName: "skim"
    // There and gone at once, as in Plain and Folio.
    enter: Transition {}
    exit: Transition {}
    property int page: 1
    readonly property bool counted: !backend.paged && backend.pageCount > 0
    readonly property int pages: counted ? backend.pageCount : backend.sectionCount
    readonly property int here: {
        void view.contentY
        return hereNow()
    }
    // Worked out on the spot: in a handler of the count's change, the
    // binding above may not have caught up yet.
    function hereNow() {
        return !backend.paged && backend.pageCount > 0 ? backend.pageAt(backend.section, view.contentY) : backend.section + 1
    }
    readonly property var preview: {
        void backend.pageCount
        return visible ? backend.pagePreview(page) : ({})
    }
    // Opened while the pages were being counted, it moved by sections;
    // once they're counted, it looks at the page being read.
    Connections {
        target: backend
        function onPagesChanged() { if (skim.visible) skim.page = skim.hereNow() }
    }
    // The pages chapters start on, for Shift with an arrow and the track's marks.
    readonly property var chapterStarts: {
        const starts = backend.toc.map((e, i) => counted ? backend.pageOfEntry(i) : e.section + 1)
        return [...new Set(starts)].sort((a, b) => a - b)
    }
    x: Math.round((win.width - width) / 2)
    y: win.height - height - 8
    width: Math.min(720, win.width - 32)
    modal: false
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: 20
    background: Rectangle {
        color: win.panel
        border.color: win.edge
        radius: theme.radius
    }
    onAboutToShow: {
        page = hereNow()
        pageNumber.show()
        pageNumber.forceActiveFocus()
    }
    // The field holds the page looked at, however it was got to: selected,
    // so a number typed replaces it.
    onPageChanged: if (visible && pageNumber.text !== "" && parseInt(pageNumber.text) !== page) pageNumber.show()

    function move(to) { page = Math.max(1, Math.min(pages, to)) }
    function chapter(step) {
        const starts = step > 0 ? chapterStarts.filter(p => p > page) : chapterStarts.filter(p => p < page)
        if (starts.length > 0)
            move(step > 0 ? starts[0] : starts[starts.length - 1])
    }
    function go() {
        close()
        if (page === here)
            return
        backend.goToPage(page)
        win.hintBack()
        Qt.callLater(win.restore)
    }

    ColumnLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: 12
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignLeft
                text: skim.preview.chapter || backend.title
                font.bold: true
                elide: Text.ElideRight
            }
            Label {
                objectName: "skimPage"
                color: win.panelMuted
                font.family: win.mono
                font.pixelSize: win.figureSize
                text: skim.counted || backend.paged ? qsTr("Page %1 of %2").arg(win.number(skim.page)).arg(win.number(skim.pages))
                                                    : qsTr("Counting pages…")
            }
        }
        // The page's first words, or, for a PDF or comic, the page itself.
        Label {
            Layout.fillWidth: true
            visible: !backend.paged
            horizontalAlignment: Text.AlignLeft
            text: skim.preview.text || ""
            wrapMode: Text.Wrap
            maximumLineCount: 4
            elide: Text.ElideRight
            font.family: prose.font.family
            font.pixelSize: Math.round(win.readingSize * 0.85)
            lineHeight: 1.3
        }
        Image {
            Layout.alignment: Qt.AlignHCenter
            visible: backend.paged
            Layout.preferredHeight: Math.round(win.height * 0.3)
            Layout.preferredWidth: Math.round(Layout.preferredHeight * win.fullAspect(skim.page - 1))
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            source: backend.paged && skim.visible ? "image://omaread/page/" + backend.bookId + "/" + (skim.page - 1) + win.tint : ""
            sourceSize.height: Math.round(win.height * 0.3)
        }
        // The whole book: chapters marked, the page being read, and the
        // page looked at. Books keep their reading direction.
        Item {
            id: track
            objectName: "skimTrack"
            Layout.fillWidth: true
            implicitHeight: 24
            LayoutMirroring.enabled: false
            function xOf(page) { return skim.pages > 1 ? (page - 1) / (skim.pages - 1) * width : 0 }
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width
                height: 2
                color: theme.colors.selection
            }
            Repeater {
                model: skim.chapterStarts
                delegate: Rectangle {
                    required property int modelData
                    x: Math.round(track.xOf(modelData))
                    anchors.verticalCenter: parent.verticalCenter
                    width: 1
                    height: 10
                    color: win.panelMuted
                }
            }
            Rectangle {
                x: Math.round(track.xOf(skim.here)) - width / 2
                anchors.verticalCenter: parent.verticalCenter
                width: 8
                height: 8
                radius: 4
                color: win.panelMuted
            }
            Rectangle {
                x: Math.round(track.xOf(skim.page)) - width / 2
                anchors.verticalCenter: parent.verticalCenter
                width: 14
                height: 14
                radius: 7
                color: theme.accent
            }
            MouseArea {
                anchors.fill: parent
                preventStealing: true
                function at(x) { skim.move(Math.round(Math.max(0, Math.min(1, x / width)) * (skim.pages - 1)) + 1) }
                onPressed: mouse => at(mouse.x)
                onPositionChanged: mouse => at(mouse.x)
                onReleased: skim.go()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 16
            TextField {
                id: pageNumber
                objectName: "pageField"
                // A small well in the panel, as wide as its hint and the
                // longest page number need: an outlined box with a floating
                // label was the heaviest thing here.
                implicitWidth: Math.max(pageHint.implicitWidth, pageDigits.width) + leftPadding + rightPadding
                implicitHeight: Math.round(win.uiSize * 2.2)
                topPadding: 0
                bottomPadding: 0
                leftPadding: Math.round(win.uiSize * 0.8)
                rightPadding: leftPadding
                verticalAlignment: TextInput.AlignVCenter
                Accessible.name: qsTr("Go to page")
                inputMethodHints: Qt.ImhDigitsOnly
                validator: IntValidator { bottom: 1; top: Math.max(1, skim.pages) }
                background: Rectangle {
                    radius: theme.radius
                    color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.07)
                }
                TextMetrics {
                    id: pageDigits
                    font: pageNumber.font
                    text: win.number(Math.max(1, skim.pages))
                }
                Label {
                    id: pageHint
                    anchors.fill: parent
                    anchors.leftMargin: pageNumber.leftPadding
                    verticalAlignment: Text.AlignVCenter
                    horizontalAlignment: Text.AlignLeft
                    visible: pageNumber.text === "" && pageNumber.preeditText === ""
                    text: qsTr("Go to page")
                    color: win.panelMuted
                }
                function show() {
                    text = String(skim.page)
                    selectAll()
                }
                onTextEdited: if (text !== "") skim.move(parseInt(text))
                Keys.onReturnPressed: skim.go()
                Keys.onEnterPressed: skim.go()
                Keys.onPressed: event => {
                    const chapter = event.modifiers & Qt.ShiftModifier
                    // Mirrored, Left is later in the book, as it is read.
                    const forward = (event.key === Qt.Key_Right) !== win.rightToLeft
                    if (event.key === Qt.Key_Left || event.key === Qt.Key_Right) {
                        chapter ? skim.chapter(forward ? 1 : -1) : skim.move(skim.page + (forward ? 1 : -1))
                        show()
                        event.accepted = true
                    } else if (event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
                        // Down reads on, as it does on the page.
                        const on = event.key === Qt.Key_Down
                        chapter ? skim.chapter(on ? 1 : -1) : skim.move(skim.page + (on ? 1 : -1))
                        show()
                        event.accepted = true
                    } else if (event.key === Qt.Key_PageDown || event.key === Qt.Key_PageUp) {
                        skim.chapter(event.key === Qt.Key_PageDown ? 1 : -1)
                        show()
                        event.accepted = true
                    } else if (event.key === Qt.Key_Home || event.key === Qt.Key_End) {
                        skim.move(event.key === Qt.Key_Home ? 1 : skim.pages)
                        show()
                        event.accepted = true
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignRight
                color: win.panelMuted
                font.pixelSize: Math.round(win.uiSize * 6 / 7)
                wrapMode: Text.Wrap
                text: qsTr("← → a page  ·  Shift+← → a chapter  ·  Enter to go  ·  Esc to stay")
            }
        }
    }
}
