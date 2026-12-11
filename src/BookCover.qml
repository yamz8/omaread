import QtQuick
import QtQuick.Controls

// A book on the library's shelf: its cover, or one set from its title in the
// theme's colors when it has none, with how far it has been read along the
// bottom, or a mark once it's finished.
Item {
    id: cover

    // A library entry: {title, author, cover, progress, started, finished, exists}.
    property var book: ({})
    // In the list, where only the cover's colors and a letter fit.
    property bool small: false
    // Whether it shows how far it's read: not on a book standing on a shelf.
    property bool showsProgress: true
    // Whether its picture is loaded; a cover never seen needn't be.
    property bool active: true
    // How much larger or smaller than usual it's drawn, on a shelf: its
    // mark and the room about its title go by it.
    property real unit: 1

    readonly property var hues: ["blue", "green", "magenta", "cyan", "red", "yellow"]
    // The same book gets the same color every time.
    readonly property color hue: {
        const title = book.title || ""
        let hash = 0
        for (let i = 0; i < title.length; ++i)
            hash = (hash * 31 + title.charCodeAt(i)) % 1000003
        const name = hues[hash % hues.length]
        return theme.colors[name] || theme.accent
    }

    // The cover's own shape, as wide as it is for its height: known from
    // the library once the cover's saved, from the picture once it's
    // loaded, or a book's usual two by three. Within reason, so a cover
    // cut far wider or narrower than a book's is still a book's shape.
    readonly property real known: book.aspect > 0 ? book.aspect : loaded > 0 ? loaded : 2 / 3
    // The picture's shape, noted as it loads: not bound to it, as how the
    // picture is fitted depends on this in turn.
    property real loaded: 0
    readonly property real shape: Math.max(0.5, Math.min(1, known))
    // A picture far from a book's shape, a comic's title banner as its first
    // page: shown whole on a board of its own paper's color, as a title page.
    readonly property bool banner: Math.abs(known - shape) > 0.01
    // The cover shown whole, as large as the room allows, standing on its
    // foot in the middle, as books of other shapes stand on a shelf.
    readonly property bool wider: width > 0 && height > 0 && shape > width / height
    // Where the cover itself is drawn, in target's terms: the board, not the
    // room it stands in.
    function place(target) {
        const at = board.mapToItem(target, 0, 0, board.width, board.height)
        return Qt.rect(at.x, at.y, at.width, at.height)
    }

    Rectangle {
        id: board
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        width: cover.wider ? parent.width : Math.round(parent.height * cover.shape)
        height: cover.wider ? Math.round(parent.width / cover.shape) : parent.height
        radius: Math.min(4, theme.radius)
        color: cover.banner && cover.book.tone ? cover.book.tone
             : Qt.tint(theme.background, Qt.rgba(cover.hue.r, cover.hue.g, cover.hue.b, 0.28))
        clip: true
        opacity: cover.book.exists === false ? 0.5 : 1

        Image {
            id: art
            anchors.fill: parent
            source: cover.active ? cover.book.cover || "" : ""
            anchors.margins: cover.banner ? Math.round(parent.width * 0.06) : 0
            fillMode: cover.banner ? Image.PreserveAspectFit : Image.PreserveAspectCrop
            asynchronous: true
            cache: true
            sourceSize.height: cover.small ? 160 : 480
            visible: status === Image.Ready
            onStatusChanged: cover.loaded = status === Image.Ready && implicitHeight > 0 ? implicitWidth / implicitHeight : 0
        }
        // No cover of its own: the title, set like a book's.
        Column {
            id: lettering
            anchors.centerIn: parent
            width: parent.width - (cover.small ? 6 : 24)
            spacing: 10 * cover.unit
            visible: art.status !== Image.Ready
            Label {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: cover.small ? (cover.book.title || "?").charAt(0) : (cover.book.title || "")
                font.family: "Noto Serif"
                // Set for the cover's size only where it's read: setting it
                // again at every size, behind a picture or on a cover not
                // in sight, is slow when a shelf of them changes size.
                font.pixelSize: !lettering.visible || !cover.visible ? 12
                              : cover.small ? Math.round(board.height * 0.45) : Math.round(board.width / 9)
                font.bold: true
                wrapMode: Text.Wrap
                maximumLineCount: 5
                elide: Text.ElideRight
                color: theme.foreground
            }
            Rectangle {
                visible: !cover.small && (cover.book.author || "") !== ""
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width * 0.3
                height: 1
                color: cover.hue
            }
            Label {
                visible: !cover.small
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: cover.book.author || ""
                font.family: "Noto Serif"
                font.pixelSize: !lettering.visible || !cover.visible ? 12 : Math.round(board.width / 14)
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                color: theme.foreground
                opacity: 0.8
            }
        }

        // How far it's read, along the foot of the cover, once some of it
        // has been: a book only opened has nothing yet to show. A cover
        // standing on a shelf is a book, and shows none.
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: cover.small ? 3 : 5
            visible: cover.showsProgress && cover.book.started === true && cover.book.finished !== true
                     && (cover.book.progress || 0) >= 0.01
            color: Qt.rgba(theme.background.r, theme.background.g, theme.background.b, 0.75)
            Rectangle {
                width: parent.width * Math.max(0.02, cover.book.progress || 0)
                height: parent.height
                color: theme.accent
            }
        }
        // Its edge, drawn over the picture, so a white cover on a pale page
        // still has one.
        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            color: "transparent"
            border.color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.18)
        }
    }
    // Finished: a mark in the corner.
    Rectangle {
        visible: cover.book.finished === true
        anchors.top: board.top
        anchors.right: board.right
        anchors.margins: cover.small ? 2 : Math.round(8 * cover.unit)
        width: cover.small ? 14 : Math.max(8, Math.round(26 * cover.unit))
        height: width
        radius: width / 2
        color: theme.accent
        Label {
            anchors.centerIn: parent
            text: "✓"
            color: theme.accentForeground
            font.pixelSize: Math.round(parent.width * 0.6)
            font.bold: true
        }
    }
}
