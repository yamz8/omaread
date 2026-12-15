import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Window

ApplicationWindow {
    id: win
    width: 1000
    height: 760
    minimumWidth: 560
    minimumHeight: 420
    visible: true
    title: backend.open ? backend.title + " — Omaread" : "Omaread"
    color: theme.background
    // The interface follows the desktop's text size: 14 px at its default 12.
    font.pixelSize: Math.round(theme.textSize * 7 / 6)

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // Quieter text, for labels and the footer: the text color toward the
    // page's, but never so far that it reads below 4.5:1 against it, the
    // contrast WCAG asks of text. Some themes' text needs most of its strength.
    readonly property color muted: {
        const fg = theme.foreground, bg = theme.background
        for (let strength = 0.6; strength < 1; strength += 0.05) {
            const c = Qt.rgba(fg.r * strength + bg.r * (1 - strength), fg.g * strength + bg.g * (1 - strength),
                              fg.b * strength + bg.b * (1 - strength), 1)
            if (contrast(c, bg) >= 4.5)
                return c
        }
        return fg
    }
    function luminance(c) {
        const f = v => v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4)
        return 0.2126 * f(c.r) + 0.7152 * f(c.g) + 0.0722 * f(c.b)
    }
    function contrast(a, b) {
        const x = luminance(a), y = luminance(b)
        return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05)
    }
    readonly property int uiSize: font.pixelSize
    // Keys, page numbers and counts in the system's monospace, as Omarchy's
    // apps set them; the book itself keeps its own typeface.
    readonly property string mono: "monospace"
    readonly property int figureSize: Math.round(uiSize * 0.9)
    // What a dialog dims the window with: darker, never Material's own wash,
    // which a popup outside the window's Material theme paints pale gray.
    readonly property Component dimmer: Component {
        Rectangle {
            color: Qt.rgba(0, 0, 0, theme.light ? 0.3 : 0.55)
        }
    }
    // The reading text, as a multiple of the desktop's text size.
    readonly property int readingSize: Math.round(theme.textSize * backend.textScale)
    // The reading settings, as the text view uses them. The spacing is a
    // multiple of the typeface's own line height, already about 1.35 times
    // the text size, so lines sit about 1.35, 1.55 and 1.8 times apart, as a
    // printed book's and Kindle's do.
    readonly property real lineHeight: backend.lineSpacing === "compact" ? 1.0 : backend.lineSpacing === "relaxed" ? 1.33 : 1.15
    readonly property int columnChars: backend.columnWidth === "narrow" ? 28 : backend.columnWidth === "wide" ? 42 : 34

    // Single-key shortcuts rest while a popup or the search field has the keyboard.
    // The contents and the notebook are dialogs too, keeping the keys their lists use.
    readonly property bool busy: help.opened || skim.visible || passwordDialog.opened || forgetDialog.visible
                                 // From the moment it appears, not once its opening animation ends,
                                 // or a key pressed right after S turns the page behind it.
                                 || settings.visible || (note.visible && !note.peek) || selectionBar.visible || noteEditor.visible
                                 || lookup.visible || contents.visible || notebook.visible || sortMenu.visible
                                 || opening.running
                                 || findField.activeFocus || shelfSearch.activeFocus
    readonly property bool reading: backend.open && !busy && settled
    // A pane's list has the keys: Home, End and the page keys move in it.
    readonly property bool listKeys: chapters.activeFocus || noteList.activeFocus
    // A page of whole lines leaves less than a line over at its foot, and
    // the footer's line sits below that. Half of both goes above the first
    // line, so the text stands as far from the window's top as from the
    // footer, by the ink: the capitals' tops, the descenders' feet and the
    // footer's capitals, not the lines' boxes. The space over is the
    // chapter's usual page's, so the first line stays put as pages turn.
    FontMetrics { id: proseMetrics; font: prose.font }
    FontMetrics { id: footerMetrics; font: chapterLabel.font }
    readonly property real pageBalance: {
        if (backend.paged || pageTops.length < 2)
            return 0
        const room = Math.max(40, view.height - 2 * prose.margin)
        const spans = []
        for (let i = 1; i < pageTops.length; ++i)
            spans.push(pageTops[i] - pageTops[i - 1])
        spans.sort((a, b) => a - b)
        const over = Math.max(0, room - spans[Math.floor(spans.length / 2)])
        // The line's own room above its capitals, and below its descenders.
        const aboveCaps = proseMetrics.ascent - proseMetrics.tightBoundingRect("H").height
        // A line's box, as the text lays it out, before the spacing the
        // reading settings add below it.
        const measured = prose.positionToRectangle(prose.positionAt(1, pageTops[1] + 1)).height
        // A heading or a picture starting the page isn't a line of the text.
        const box = measured >= proseMetrics.height && measured < proseMetrics.height * 1.2 ? measured : proseMetrics.height
        const belowInk = box * lineHeight - proseMetrics.ascent
                         - proseMetrics.tightBoundingRect("gjpqy").bottom
        const footer = Math.max(0, (statusBar.height - chapterLabel.implicitHeight) / 2)
                       + footerMetrics.ascent - footerMetrics.tightBoundingRect("H").height
        return Math.max(0, Math.round((over + belowInk + footer - aboveCaps) / 2))
    }
    // Panels a shade apart from the page, in the theme's own color for them,
    // as Omarchy's other apps use it: lighter_background, or, where a theme
    // has none or gives the page's own, the page moved a little toward the text.
    readonly property color panel: {
        const named = theme.colors.lighter_background
        return named && !Qt.colorEqual(named, theme.background) ? named
            : Qt.tint(theme.background, Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06))
    }
    // The quiet edge that sets a panel or dialog apart, as in Plain and Folio.
    readonly property color problemColor: theme.colors.red || theme.accent
    readonly property color edge: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.16)
    // A dialog closing gives the keys back to the page.
    function giveKeysBack() { view.forceActiveFocus() }
    readonly property bool browsing: !backend.open && !busy && settled
    // The library has the keys whenever it's shown, from the start and back
    // from a book, as Space held on a shelf needs them to come to it, not to
    // the window, nor to a book put away.
    onBrowsingChanged: if (browsing && !searchOpen) library.forceActiveFocus()
    readonly property bool shelfKeys: browsing && !shelfSearch.activeFocus

    // Hyprland sizes a new window once it's on screen, so the first frames
    // are laid out at the size asked for and then again at the real one. The
    // contents stay hidden until that size is in, or until it's clear none is
    // coming, so they first appear where they'll stay.
    property bool settled: false
    property bool drawn: false
    onFrameSwapped: {
        if (!drawn) { drawn = true; settleTimer.start() }
        // A turn waits two frames, so the picture of the page it leaves is
        // taken before the page changes.
        if (pendingTurn && ++pendingTurn.frames >= 2)
            startTurn()
        else if (pendingTurn)
            requestUpdate()
    }
    onWidthChanged: if (drawn) settled = true
    onHeightChanged: if (drawn) settled = true
    Timer { id: settleTimer; interval: 150; onTriggered: win.settled = true }

    // How pages are drawn: fitted whole into the window, or across its width,
    // and then scaled by zoom.
    property bool fitWidth: false
    property real zoom: 1
    // Set while the view is moved to the saved place, so that move isn't
    // taken for the reader scrolling.
    property bool restoring: false
    property bool finding: false
    property string toast: ""
    // What the notice's Undo does, when it has one: a book forgotten put back.
    property var undo: null

    // The shape a paged book's pages mostly have, width over height.
    readonly property real usualAspect: {
        if (!backend.paged)
            return 0
        const shapes = backend.aspects.filter(a => a > 0).sort((a, b) => a - b)
        return shapes.length > 0 ? shapes[Math.floor(shapes.length / 2)] : 0
    }
    // A page much wider than the others, a comic's title strip or a drawing
    // across two pages, stands alone where pages are shown two at a time.
    function standsAlone(page) { return usualAspect > 0 && fullAspect(page) > usualAspect * 1.5 }
    // Whether a page is shown with the one after it.
    function pairsWithNext(page) {
        return backend.paged && backend.spread && !panelView && page >= 0 && page + 1 < backend.sectionCount
            && !standsAlone(page) && !standsAlone(page + 1)
    }
    // How many pages a turn goes on by, and how many back: the pages before
    // these may be two where these are one.
    readonly property int step: pairsWithNext(backend.section) ? 2 : 1
    readonly property int stepBack: pairsWithNext(backend.section - 2) ? 2 : 1
    // A paged book read right to left, as manga are: pages side by side and
    // page turns go the other way.
    readonly property bool bookRightToLeft: backend.paged && backend.rightToLeft
    // Which way a turn moves across the screen: forward is leftward, unless
    // the book reads the other way.
    readonly property int turnSide: turnDirection * (bookRightToLeft ? -1 : 1)
    readonly property var shownPages: !backend.paged ? []
        : step === 2 ? [backend.section, backend.section + 1]
        : [backend.section]
    readonly property string tint: backend.tintPages
        ? "/" + String(theme.background).slice(1, 7) + "/" + String(theme.foreground).slice(1, 7) : ""

    // Reading the language makes every binding that formats a number
    // re-render in the new language's digits on a switch.
    function number(n) {
        void translator.language
        return Number(n).toLocaleString(Qt.locale(), 'f', 0)
    }
    function percent(p) { return qsTr("%1%").arg(number(Math.round(p * 100))) }
    // A page's width over its height: the whole page's, or, with the margins
    // trimmed, its content's. Panel view always works on whole pages.
    function fullAspect(page) { return backend.aspects[page] || 0.7071 }
    function crop(page) {
        return backend.trimMargins && !panelView && backend.paged ? backend.contentBox(page) : Qt.rect(0, 0, 1, 1)
    }
    function aspect(page) {
        const c = crop(page)
        return fullAspect(page) * c.width / c.height
    }
    // Zooms a PDF's or comic's pages around a point of the view, keeping what
    // is under it there: the pointer's place for a wheel, a pinch's middle.
    function zoomAt(factor, px, py) {
        const before = zoom, after = Math.max(0.5, Math.min(6, zoom * factor))
        if (Math.abs(after - before) < 0.001)
            return
        const cx = view.contentX + px, cy = view.contentY + py
        const oldX = spreadRow.x, oldY = spreadRow.y, oldWidth = spreadRow.width, oldHeight = spreadRow.height
        restoring = true
        zoom = after
        // The pages laid out at the new size now, not at the next frame, so
        // the view is placed against where they really are.
        spreadRow.forceLayout()
        const kx = spreadRow.width / oldWidth, ky = spreadRow.height / oldHeight
        view.contentX = Math.max(0, Math.min(spreadRow.x + (cx - oldX) * kx - px, Math.max(0, view.contentWidth - view.width)))
        view.contentY = Math.max(0, Math.min(spreadRow.y + (cy - oldY) * ky - py, Math.max(0, view.contentHeight - view.height)))
        restoring = false
        backend.position = view.contentHeight > view.height ? view.contentY / (view.contentHeight - view.height) : 0
    }

    // One screen on; at the end of a section, the start of the next. A flowing
    // book's next screen starts with the line the last one cut off, so every
    // line is read once and whole.
    // When the screen on view began to be read, to learn the reader's pace.
    // Leaving the window, or moving anywhere but on, starts the count again.
    property double screenStarted: 0
    onActiveChanged: screenStarted = active ? Date.now() : 0
    function noteScreenRead() {
        if (screenStarted > 0 && active) {
            const seconds = (Date.now() - screenStarted) / 1000
            backend.noteTimeRead(seconds)
            if (!backend.paged && view.contentHeight > 0)
                backend.noteReading(seconds, Math.min(1, view.height / view.contentHeight))
        }
        screenStarted = Date.now()
    }
    // Minutes as the library says them: "25 min", "3 h 10 min".
    function minutes(m) {
        return m >= 60 ? qsTr("%1 h %2 min").arg(number(Math.floor(m / 60))).arg(number(m % 60)) : qsTr("%Ln min", "", m)
    }
    // Panel view: a comic read a panel at a time, each zoomed to fill the
    // window, then on to the next page's first panel. A page without panels
    // is shown whole.
    property bool panelView: false
    // The book panel view and zoom belong to: reading direction also signals a
    // changed book, and must not reset them.
    property int trackedBook: -1
    property int panelIndex: 0
    property bool panelFromEnd: false
    readonly property var panels: {
        void backend.panelsFound
        return panelView && backend.paged ? backend.panelsOf(backend.section) : []
    }
    onPanelsChanged: if (panelView && backend.panelsReady(backend.section)) {
        if (panelFromEnd)
            panelIndex = Math.max(0, panels.length - 1)
        panelFromEnd = false
        panelIndex = Math.min(panelIndex, Math.max(0, panels.length - 1))
        framePanel()
    }
    function setPanelView(on) {
        panelView = on && backend.paged
        panelIndex = 0
        if (!panelView) {
            zoom = 1
            Qt.callLater(restore)
        } else {
            framePanel()
        }
        say(panelView ? qsTr("Panel by panel") : qsTr("Whole pages"))
    }
    // Zooms the view onto the panel, as large as fits with a little room around.
    function framePanel() {
        if (!panelView)
            return
        if (panels.length === 0) {
            zoom = 1
            view.contentX = Math.max(0, (view.contentWidth - view.width) / 2)
            view.contentY = 0
            return
        }
        const r = panels[panelIndex], a = aspect(backend.section), pad = 24, m = spreadRow.margin
        const fitted = spreadRow.fitted
        const z = Math.max(1, Math.min(8, Math.min((view.width - 2 * pad) / (r.width * fitted * a),
                                                     (view.height - 2 * pad) / (r.height * fitted))))
        restoring = true
        zoom = z
        const ph = fitted * z, pw = ph * a
        const rowX = Math.max(m, (view.width - pw) / 2), rowY = Math.max(m, (view.height - ph) / 2)
        const cx = rowX + (r.x + r.width / 2) * pw, cy = rowY + (r.y + r.height / 2) * ph
        view.contentX = Math.max(0, Math.min(cx - view.width / 2, Math.max(0, pw + 2 * m - view.width)))
        view.contentY = Math.max(0, Math.min(cy - view.height / 2, Math.max(0, ph + 2 * m - view.height)))
        restoring = false
    }
    function forward() {
        letLinkGo()
        noteScreenRead()
        if (panelView && panels.length > 0 && panelIndex < panels.length - 1) {
            turn(1, () => { ++panelIndex; framePanel() })
            return
        }
        if (panelView) {
            if (backend.section + 1 >= backend.sectionCount)
                return
            const next = backend.section + 1
            turn(1, () => {
                panelIndex = 0
                backend.goTo(next, 0)
                Qt.callLater(restore)
            })
            return
        }
        // A flowing book turns a page at a time, as split into pages.
        if (!backend.paged) {
            const at = pageIndexAt(view.contentY)
            if (at + 1 < pageTops.length) {
                const to = pageTops[at + 1]
                turn(1, () => view.contentY = to)
            } else if (backend.section + 1 < backend.sectionCount) {
                jump(backend.section + 1, 0)
            }
            return
        }
        if (view.contentY + view.height >= view.contentHeight - 2) {
            if (backend.section + step < backend.sectionCount)
                jump(backend.section + step, 0)
        } else {
            turn(1, () => view.contentY = Math.min(view.contentY + screenStep(), view.contentHeight - view.height))
        }
    }
    function backward() {
        letLinkGo()
        noteScreenRead()
        if (panelView && panels.length > 0 && panelIndex > 0) {
            turn(-1, () => { --panelIndex; framePanel() })
            return
        }
        if (panelView) {
            if (backend.section > 0) {
                panelFromEnd = true
                panelIndex = 0
                jump(backend.section - 1, 0)
            }
            return
        }
        if (!backend.paged) {
            const at = pageIndexAt(view.contentY)
            // Between pages, as a jump to a place can leave it: back to the
            // start of this one; at its start, the one before.
            const to = view.contentY > pageTops[at] + 1 ? pageTops[at] : at > 0 ? pageTops[at - 1] : -1
            if (to >= 0)
                turn(-1, () => view.contentY = to)
            else if (backend.section > 0)
                jump(backend.section - 1, 1)
            return
        }
        if (view.contentY <= 1) {
            if (backend.section > 0)
                jump(Math.max(0, backend.section - stepBack), 1)
        } else {
            turn(-1, () => view.contentY = Math.max(0, view.contentY - screenStep()))
        }
    }
    // A PDF's or comic's step, which scrolls through pages fitted to the width.
    function screenStep() { return Math.max(40, view.height - 3 * readingSize) }
    function scroll(dy) {
        // A flowing book has nothing to scroll: its pages turn.
        if (!backend.paged) {
            dy > 0 ? forward() : backward()
            return
        }
        view.contentY = Math.max(0, Math.min(view.contentY + dy, view.contentHeight - view.height))
    }

    // The chapter on screen in pages, as the page count splits it: where each
    // starts, as the view's scroll offset.
    property var pageTops: [0]
    readonly property real lastPageTop: pageTops[pageTops.length - 1]
    function measurePages() {
        const tops = backend.paged ? [0] : backend.pageStarts(prose.textDocument, view.height)
        if (JSON.stringify(tops) !== JSON.stringify(pageTops))
            pageTops = tops
    }
    // The page a scroll offset lies on: the last that starts at or above it.
    function pageIndexAt(y) {
        let at = 0
        while (at + 1 < pageTops.length && pageTops[at + 1] <= y + 1)
            ++at
        return at
    }
    // A book as a screen reader says it: title, author, and how far it's read.
    function bookDescription(book) {
        const parts = [book.title]
        if (book.author)
            parts.push(book.author)
        parts.push(book.finished ? qsTr("Finished") : !book.started ? qsTr("Not started")
                                 : qsTr("%1 read").arg(percent(book.progress)))
        if (!book.exists)
            parts.push(qsTr("Missing"))
        return parts.join(", ")
    }
    function colorName(name) {
        return name === "yellow" ? qsTr("Yellow") : name === "green" ? qsTr("Green")
             : name === "blue" ? qsTr("Blue") : qsTr("Pink")
    }

    // The library's books as shown: the filter chosen, the search typed, and
    // the order chosen.
    function inFilter(book, filter) {
        return filter === "reading" ? book.started && !book.finished
             : filter === "unread" ? !book.started && !book.finished
             : filter === "finished" ? book.finished : true
    }
    // And of which type: an EPUB is a book; a PDF, Markdown or text, a document.
    function typeOf(book) { return book.kind === "epub" ? "books" : book.kind === "comic" ? "comics" : "documents" }
    // The types the library holds: only with more than one is there a choice.
    readonly property var libraryTypes: ["books", "comics", "documents"].filter(t => backend.library.some(b => typeOf(b) === t))
    // Those of them shown, or all when every one it holds is hidden, so the
    // library never empties with no way back.
    readonly property var shownTypes: {
        const shown = libraryTypes.filter(t => !backend.libraryHidden.includes(t))
        return shown.length > 0 ? shown : libraryTypes
    }
    readonly property bool typesHidden: shownTypes.length < libraryTypes.length
    function inType(book) { return shownTypes.includes(typeOf(book)) }
    // Shows these of the library's types; what is hidden of a type it
    // doesn't hold stays as it was.
    function showTypes(types) {
        if (types.length > 0)
            backend.libraryHidden = backend.libraryHidden.filter(t => !libraryTypes.includes(t))
                                           .concat(libraryTypes.filter(t => !types.includes(t)))
    }
    // One type shown or hidden; the last one shown stays.
    function toggleType(type) {
        showTypes(shownTypes.includes(type) ? shownTypes.filter(t => t !== type) : shownTypes.concat([type]))
    }
    // How many books a filter would show, of the types shown.
    function countIn(filter) { return backend.library.filter(b => inFilter(b, filter) && inType(b)).length }
    readonly property var shelf: {
        const words = shelfSearch.text.trim().toLowerCase()
        const collator = (a, b) => a.localeCompare(b, Qt.locale().name, { numeric: true, sensitivity: "base" })
        const books = backend.library.filter(b => inFilter(b, backend.libraryFilter) && inType(b)
            && (words === "" || b.title.toLowerCase().includes(words) || (b.author || "").toLowerCase().includes(words)))
        const sort = backend.librarySort
        // A series stands together, in its order, where its name would.
        const bySeries = (a, b) => collator(a.series || a.title, b.series || b.title)
                                   || (a.seriesIndex || 0) - (b.seriesIndex || 0) || collator(a.title, b.title)
        return books.sort((a, b) => sort === "title" ? bySeries(a, b)
                                  : sort === "author" ? collator(a.author || "￿", b.author || "￿") || bySeries(a, b)
                                  : sort === "progress" ? b.progress - a.progress
                                  : b.recent - a.recent)
    }
    // Titles more than one book in the library has, told apart in the list
    // by their files' names, as nothing else would.
    readonly property var sharedTitles: {
        const seen = {}, shared = {}
        for (const b of backend.library) {
            const key = (b.title || "").toLowerCase() + "\n" + (b.author || "").toLowerCase()
            if (seen[key])
                shared[key] = true
            seen[key] = true
        }
        return shared
    }
    function sharesTitle(book) {
        return sharedTitles[(book.title || "").toLowerCase() + "\n" + (book.author || "").toLowerCase()] === true
    }
    readonly property var shelfView: backend.libraryView === "grid" ? shelfGrid
                                   : backend.libraryView === "shelf" || backend.libraryView === "display" ? bookshelf : shelfList
    function sortName(sort) {
        return sort === "title" ? qsTr("Title") : sort === "author" ? qsTr("Author")
             : sort === "progress" ? qsTr("Progress") : qsTr("Recent")
    }
    function setSort(sort) {
        backend.librarySort = sort
        say(qsTr("In order of: %1").arg(sortName(sort)))
    }
    function nextSort() {
        const sorts = ["recent", "title", "author", "progress"]
        setSort(sorts[(sorts.indexOf(backend.librarySort) + 1) % sorts.length])
    }
    // The library's find bar, called up by / and put away by Escape, with
    // the words in it, or by opening a book.
    property bool searchOpen: false
    function closeShelfFind() {
        shelfSearch.text = ""
        searchOpen = false
        library.forceActiveFocus()
    }
    function filterName(key) {
        return key === "reading" ? qsTr("Reading") : key === "unread" ? qsTr("Not started")
             : key === "finished" ? qsTr("Finished") : qsTr("All")
    }
    function typeName(key) {
        return key === "books" ? qsTr("Books") : key === "comics" ? qsTr("Comics")
             : qsTr("Documents")
    }
    // The types shown, named when some are hidden.
    readonly property string typesName: typesHidden ? shownTypes.map(t => typeName(t)).join(" · ") : ""
    // Which books, when not every one: the types, then how far read.
    readonly property string showingName: [typesName,
                                           backend.libraryFilter !== "all" ? filterName(backend.libraryFilter) : ""]
                                          .filter(t => t !== "").join(" · ")
    // Covers, a list, a bookshelf of spines, or one of covers, in turn.
    function nextView() {
        const views = ["grid", "list", "shelf", "display"]
        backend.libraryView = views[(views.indexOf(backend.libraryView) + 1) % views.length]
    }
    function spineName(style) {
        return style === "wash" ? qsTr("Colors") : style === "cloth" ? qsTr("Cloth")
             : style === "cover" ? qsTr("Cover") : qsTr("Printed")
    }
    function nextSpine() {
        const styles = backend.spineStyles
        backend.spineStyle = styles[(styles.indexOf(backend.spineStyle) + 1) % styles.length]
        say(qsTr("Spines: %1").arg(spineName(backend.spineStyle)))
    }
    function nextFilter(step) {
        const filters = ["all", "reading", "unread", "finished"]
        backend.libraryFilter = filters[(filters.indexOf(backend.libraryFilter) + step + filters.length) % filters.length]
    }
    // Every type, then each the library holds alone, in turn.
    function nextType() {
        const at = !typesHidden ? -1 : shownTypes.length === 1 ? libraryTypes.indexOf(shownTypes[0]) : -1
        showTypes(at + 1 < libraryTypes.length ? [libraryTypes[at + 1]] : libraryTypes)
    }
    // The book chosen, kept within the ones shown as a search or filter narrows them.
    // A book with highlights or bookmarks asks first: forgetting it loses them.
    function forget(book) {
        if (book.marks > 0)
            forgetDialog.ask(book)
        else
            forgetNow(book)
    }
    // Forgotten, it can be put back for a few seconds, in case Delete was
    // pressed on the wrong book: its place in it goes with it.
    function forgetNow(book) {
        // The title is read first: book is a place in backend.library, which
        // holds another book once this one has gone.
        const title = book.title
        backend.forgetPath(book.path)
        say(qsTr("Removed “%1”").arg(title), () => backend.unforget())
    }
    function shelfBook() { return shelf[Math.max(0, Math.min(shelfView.currentIndex, shelf.length - 1))] }
    // On the bookshelf, a book is taken down and opened, unless pages are
    // set to change at once, when the book does too.
    // The library's menu, at the pointer: for the book at index, or, at -1,
    // for the library alone. Beside the pointer, not under it, so nothing in
    // it is chosen until the pointer goes there: to the pointer's left where
    // the window ends before the menu would.
    function askMenu(index, item, x, y) {
        shelfMenu.book = index >= 0 ? win.shelf[index] || null : null
        const beside = 2
        const fits = item.mapToItem(null, x, y).x + beside + shelfMenu.width <= win.width
        shelfMenu.popup(item, fits ? x + beside : x - beside - shelfMenu.width, y)
    }
    // The shelves the bookcase shows at once: - a shelf more, + a shelf
    // fewer, down to one, 0 as many as stand in the window at the books'
    // usual size; or any of them from the menu. Kept as how tall a shelf
    // then is, which is to say as the books' size: a window made larger or
    // smaller shows more shelves or fewer, of books as large.
    function setShelves(shelves) {
        overview = false
        backend.shelfHeight = bookshelf.shelfHeightFor(shelves)
        say(qsTr("%Ln shelves", "", shelves))
    }
    function stepShelves(by) {
        const shelves = bookshelf.shelves + by
        if (shelves < 1)
            return
        if (by > 0 && bookshelf.allInView)
            say(qsTr("Every shelf is in view"))
        else if (shelves <= bookshelf.mostShelves)
            setShelves(shelves)
    }
    // The bookshelf stepped back from, every shelf in sight at once: Z, or
    // the menu, and back to the chosen book's shelf by either, by Escape, or
    // by choosing a book there. Not kept: the library opens as it was set.
    property bool overview: false
    readonly property bool far: shelfView === bookshelf && bookshelf.far
    function toggleOverview() {
        if (far) {
            overview = false
        } else if (bookshelf.fitUnit(bookshelf.width, bookshelf.height) < bookshelf.near) {
            overview = true
        } else {
            overview = false
            say(qsTr("Every shelf is in view"))
        }
    }
    function leaveOverview() { overview = false }
    function openShelf(fromAfar) {
        const book = shelfBook()
        if (!book || opening.running)
            return
        // From further back, a book is first gone up to, unless asked for outright.
        if (far && fromAfar !== true) {
            leaveOverview()
            return
        }
        bookshelf.peeking = -1
        shelfSearch.text = ""
        searchOpen = false
        const shown = shelfView === bookshelf ? bookshelf.currentBook() : shelfView.currentItem
        if (shown && backend.transition !== "none" && book.exists) {
            const from = shown.coverPlace(opening)
            opening.start(book, from.rect, from.angle, from.spine, from.spineRatio)
        } else {
            backend.openFile(book.path)
        }
    }
    // Arrows move through the covers as they're laid out, in any direction.
    // Home, End and the page keys in a pane's list: first, last, or a pane
    // further on, as in any list.
    function moveList(view, event) {
        const rows = Math.max(1, Math.floor(view.height / Math.max(1, view.currentItem ? view.currentItem.height : 1)) - 1)
        let at = -1
        if (event.key === Qt.Key_Home) at = 0
        else if (event.key === Qt.Key_End) at = view.count - 1
        else if (event.key === Qt.Key_PageDown) at = Math.min(view.count - 1, view.currentIndex + rows)
        else if (event.key === Qt.Key_PageUp) at = Math.max(0, view.currentIndex - rows)
        if (at < 0 || view.count === 0) return false
        view.currentIndex = at
        view.positionViewAtIndex(at, ListView.Contain)
        return true
    }
    // A grid or list scrolled by the keys shows whole rows from its top, as
    // a row cut across under the heading looks torn: on to the next row's
    // start, or back to this one's if the book chosen would go out of sight.
    function wholeRows(view) {
        if (view !== shelfGrid && view !== shelfList)
            return
        const step = view === shelfGrid ? view.cellHeight : view.rowStep
        if (!(step > 0))
            return
        const over = (view.contentY - view.originY) % step
        if (over < 1 || over > step - 1)
            return
        const item = view.currentItem
        const on = view.contentY + step - over
        view.contentY = !item || item.y >= on ? on : view.contentY - over
    }

    function moveShelf(key) {
        const view = shelfView
        if (view === bookshelf)
            return bookshelf.move(key, rightToLeft)
        if (view === shelfGrid) {
            const forward = (key === Qt.Key_Right) !== rightToLeft
            if (key === Qt.Key_Left || key === Qt.Key_Right)
                view.currentIndex = Math.max(0, Math.min(view.count - 1, view.currentIndex + (forward ? 1 : -1)))
            else
                view.currentIndex = Math.max(0, Math.min(view.count - 1, view.currentIndex + (key === Qt.Key_Down ? 1 : -1) * view.columns))
        } else if (key === Qt.Key_Down || key === Qt.Key_Up) {
            view.currentIndex = Math.max(0, Math.min(view.count - 1, view.currentIndex + (key === Qt.Key_Down ? 1 : -1)))
        }
        view.positionViewAtIndex(view.currentIndex, GridView.Contain)
        wholeRows(view)
    }

    // What the text is laid out in, so the backend counts the book's pages
    // the way they are shown, again whenever any of it changes.
    readonly property var pageLayout: [prose.width, view.height, prose.font.family, readingSize, lineHeight, backend.justify]
    onPageLayoutChanged: backend.setPageLayout(prose.width, view.height, prose.font.family, readingSize, lineHeight, backend.justify)

    // What the footer's right side shows. A PDF or comic has no words to time,
    // so it shows pages or the percent read.
    readonly property var progressModes: backend.paged ? ["page", "percent"] : ["chapter", "book", "page", "percent"]
    readonly property string progressMode: progressModes.indexOf(backend.progressShows) >= 0 ? backend.progressShows
                                         : backend.paged ? "page" : "chapter"
    // The footer's corner says what it now shows, so there's no word for it besides.
    function nextProgress() {
        backend.progressShows = progressModes[(progressModes.indexOf(progressMode) + 1) % progressModes.length]
    }
    function timeLeft(minutes, inBook) {
        if (minutes <= 1)
            return inBook ? qsTr("Less than a minute left in book") : qsTr("Less than a minute left in chapter")
        if (inBook && minutes >= 60)
            return qsTr("%1 h %2 min left in book").arg(number(Math.floor(minutes / 60))).arg(number(minutes % 60))
        return inBook ? qsTr("%Ln min left in book", "", minutes) : qsTr("%Ln min left in chapter", "", minutes)
    }
    function whereText() {
        switch (progressMode) {
        case "chapter": return backend.minutesLeftInChapter < 0 ? percent(backend.progress) : timeLeft(backend.minutesLeftInChapter, false)
        case "book": return backend.minutesLeftInBook < 0 ? percent(backend.progress) : timeLeft(backend.minutesLeftInBook, true)
        case "percent": return percent(backend.progress)
        case "none": return ""
        }
        if (!backend.paged)
            return backend.pageCount > 0
                ? qsTr("Page %1 of %2").arg(number(backend.pageAt(backend.section, view.contentY))).arg(number(backend.pageCount))
                : qsTr("Counting pages…")
        if (panelView && panels.length > 1)
            return qsTr("Panel %1 of %2").arg(number(panelIndex + 1)).arg(number(panels.length)) + "  ·  "
                   + qsTr("Page %1 of %2").arg(number(backend.section + 1)).arg(number(backend.sectionCount))
        if (shownPages.length > 1)
            return qsTr("Pages %1–%2 of %3").arg(number(backend.section + 1)).arg(number(backend.section + 2)).arg(number(backend.sectionCount))
        return qsTr("Page %1 of %2").arg(number(backend.section + 1)).arg(number(backend.sectionCount))
    }

    // A note opens in place; any other link in the book is followed, and a
    // link out of it opens in the browser.
    function openLink(link, peek) {
        const html = backend.note(link)
        if (html !== "")
            note.show(html, link, peek === true)
        else if (backend.followLink(link))
            hintBack()
        else
            openOutside(link)
    }
    // Only the web and mail leave the book: a book can name any address, and
    // one on this computer or a script is none of its business.
    function openOutside(link) {
        if (/^(https?|mailto):/i.test(String(link)))
            Qt.openUrlExternally(link)
    }
    // Back and forward through the places jumps left. A jump says once or
    // twice that Backspace returns, until the reader knows.
    property int backHints: 0
    function hintBack() {
        if (backHints < 2) {
            ++backHints
            say(qsTr("Backspace to go back"))
        }
    }
    function markJump() {
        backend.markPlace()
        hintBack()
    }
    function goBack() { if (backend.goBack()) Qt.callLater(restore) }
    function goForward() { if (backend.goForward()) Qt.callLater(restore) }
    function jump(section, position) {
        const count = backend.sectionCount
        const next = Math.max(0, Math.min(section, Math.max(0, count - 1)))
        // [ on the first section, and ] on the last, must not rewind to its start.
        if (next === backend.section && section !== backend.section)
            return
        section = next
        if (section === backend.section) {
            backend.goTo(section, position)
            Qt.callLater(restore)
            return
        }
        turn(section > backend.section ? 1 : -1, () => {
            backend.goTo(section, position)
            Qt.callLater(restore)
        })
    }

    // Page turns: a picture of the page being left is taken, the page
    // changes underneath it, and the two move as the chosen transition says.
    // turnKind is set only while a turn plays; turnProgress runs from 0 to 1.
    property string turnKind: ""
    property int turnDirection: 1
    property real turnProgress: 0
    property var pendingTurn: null
    readonly property bool turning: turnKind !== "" || pendingTurn !== null

    function transitionName(kind) {
        return kind === "slide" ? qsTr("Slide") : kind === "flip" ? qsTr("Flip") : kind === "cover" ? qsTr("Cover")
             : kind === "fade" ? qsTr("Fade") : qsTr("Off")
    }
    function nextTransition() {
        const kinds = backend.transitions
        backend.transition = kinds[(kinds.indexOf(backend.transition) + 1) % kinds.length]
        say(qsTr("Page turn: %1").arg(transitionName(backend.transition)))
    }
    function turn(direction, action) {
        // A turn asked for while one plays ends that one at once.
        if (turnAnimation.running)
            turnAnimation.complete()
        endTurn()
        if (pendingTurn) {
            const waiting = pendingTurn
            pendingTurn = null
            waiting.action()
            action()
            return
        }
        if (backend.transition === "none" || !settled) {
            action()
            return
        }
        pendingTurn = { direction: direction, action: action, frames: 0 }
        snapshot.scheduleUpdate()
        turnTimeout.restart()
    }
    function startTurn() {
        const waiting = pendingTurn
        pendingTurn = null
        turnTimeout.stop()
        turnDirection = waiting.direction
        turnProgress = 0
        turnKind = backend.transition
        waiting.action()
        turnAnimation.restart()
    }
    // A flipping page turns about the left of the text, not the window's
    // edge, so it swings from beside the words like a book's page.
    readonly property real turnSpine: Math.max(0, backend.paged ? spreadRow.x - view.contentX : prose.x - 24)
    readonly property real turnLeaf: Math.max(1, turnArea.width - turnSpine)
    // How far a flipping page has gone over: 0 lying on the right, 1 laid
    // over onto the left. Turning back, the page comes the other way.
    readonly property real turnOver: turnDirection > 0 ? turnProgress : 1 - turnProgress
    // Where the page's free edge falls, from the spine, as it lifts toward
    // the reader and goes over, so its shadow can start there.
    function flipReach(over) {
        const a = over * Math.PI
        return turnLeaf * Math.cos(a) * 5 / (5 - Math.sin(a))
    }
    function endTurn() {
        turnKind = ""
        turnProgress = 0
    }

    NumberAnimation {
        id: turnAnimation
        target: win
        property: "turnProgress"
        from: 0
        to: 1
        // The book's one motion, and quick: Omarchy's apps keep the interface
        // still, so a turn reads as the page moving and is over soon. A page
        // that moves across starts softly, gathers pace and takes its time
        // landing, on the curve most interfaces move by; a page turned over
        // or faded keeps an even swing. The times are the usual ones for
        // something that size moving that far.
        duration: win.turnKind === "flip" ? 450 : win.turnKind === "fade" ? 220 : win.turnKind === "cover" ? 280 : 250
        easing.type: win.turnKind === "flip" || win.turnKind === "fade" ? Easing.InOutSine : Easing.BezierSpline
        easing.bezierCurve: [0.4, 0, 0.2, 1, 1, 1]
        onFinished: win.endTurn()
    }
    // If no frame comes, as when the window is hidden, the page still turns.
    Timer {
        id: turnTimeout
        interval: 150
        onTriggered: if (win.pendingTurn) { const waiting = win.pendingTurn; win.pendingTurn = null; waiting.action() }
    }
    function restore() {
        // In panel view, the place is the panel.
        if (panelView) {
            framePanel()
            return
        }
        restoring = true
        // The pages at their size now, so the view is placed on them, not on
        // the size they were at before a zoom.
        if (backend.paged)
            spreadRow.forceLayout()
        if (!backend.paged)
            measurePages()
        view.contentY = backend.position * Math.max(0, view.contentHeight - view.height)
        // A flowing book shows a whole page, the one the place is on.
        if (!backend.paged) {
            view.contentY = pageTops[pageIndexAt(view.contentY)]
            // A last chapter that fits on one screen is read to its end, so
            // the book can be marked finished.
            if (backend.section === backend.sectionCount - 1 && view.contentHeight <= view.height)
                backend.position = 1
        }
        // Zoomed in on a page, the reader's place across it stays.
        view.contentX = backend.paged && zoom > 1 ? Math.max(0, Math.min(view.contentX, view.contentWidth - view.width))
                                                  : Math.max(0, (view.contentWidth - view.width) / 2)
        restoring = false
        tellCharacter()
    }
    // Tells the backend what the page begins with, which says the chapter
    // being read in a file that holds several.
    function tellCharacter() {
        if (!backend.open || backend.paged || prose.length === 0)
            return
        backend.characterEnd = prose.positionAt(prose.width, view.contentY - prose.y + view.height - lineCover.bottom - 2)
        backend.character = prose.positionAt(0, view.contentY - prose.y + lineCover.top + 2)
    }
    // Brings a place in the text into view, a little below the top.
    function reveal(y) {
        // In a flowing book, the page it's on.
        if (!backend.paged) {
            view.contentY = pageTops[pageIndexAt(y - prose.y)]
            return
        }
        view.contentY = Math.max(0, Math.min(y - 24, view.contentHeight - view.height))
    }
    function showTarget() {
        if (backend.target >= 0 && !backend.paged)
            reveal(prose.y + prose.positionToRectangle(backend.target).y)
    }
    // The current search match: selected in the text, or scrolled to on a page.
    function showHit() {
        if (backend.hitIndex < 0)
            return
        if (backend.paged) {
            const hit = backend.pageHits.find(h => h.current)
            const at = hit ? shownPages.indexOf(hit.page) : -1
            const sheet = at >= 0 ? sheets.itemAt(at) : null
            if (sheet) {
                const c = crop(hit.page)
                const y = spreadRow.y + (hit.y - c.y) / c.height * sheet.height
                if (y < view.contentY || y > view.contentY + view.height - 40)
                    reveal(y - view.height / 3)
            }
            return
        }
        const at = backend.hitOffset
        if (at < 0)
            return
        prose.select(at, at + backend.query.length)
        if (finding)
            hitShownInBar = true
        turnToHit()
    }
    // Whether a match was turned to while the find bar was last open.
    property bool hitShownInBar: false
    // The page of a flowing book that the current match is on.
    function turnToHit() {
        if (backend.paged || backend.hitOffset < 0 || backend.hitSection !== backend.section)
            return
        reveal(prose.y + prose.positionToRectangle(backend.hitOffset).y)
    }
    function resize(by) {
        if (backend.paged)
            zoom = by === 0 ? 1 : Math.max(0.5, Math.min(6, zoom * (by > 0 ? 1.2 : 1 / 1.2)))
        else
            backend.textScale = by === 0 ? 1.5 : Math.round((backend.textScale + 0.1 * by) * 10) / 10
    }
    function copy() {
        if (prose.selectedText !== "") {
            backend.copyText(prose.selectedText)
            say(qsTr("Copied"))
            return
        }
        for (let i = 0; i < sheets.count; ++i) {
            const sheet = sheets.itemAt(i)
            if (sheet && sheet.hasSelection) {
                const area = sheet.selected
                say(backend.copyPageText(sheet.page, area.x, area.y, area.width, area.height)
                    ? qsTr("Copied") : qsTr("There are no words there to copy"))
                return
            }
        }
    }
    // The page on view, as positions in its section, for a bookmark: a
    // bookmark is on the page when it lies between them.
    function bookmarkRange() {
        if (backend.paged)
            return { from: 0, to: 1.0001 }
        const max = view.contentHeight - view.height
        if (max <= 0)
            return { from: 0, to: 1.0001 }
        // To where the next page begins, not most of a window further: a
        // page is shorter than the window, and would take the next one's bookmark for its own.
        const at = pageIndexAt(view.contentY)
        const next = at + 1 < pageTops.length ? pageTops[at + 1] / max : 1.0001
        return { from: view.contentY / max, to: Math.min(1.0001, next) }
    }
    readonly property bool bookmarkHere: {
        void view.contentY
        const range = bookmarkRange()
        return backend.bookmarks.some(b => b.section === backend.section && b.position >= range.from - 0.0001
                                           && b.position < range.to)
    }
    function toggleBookmark() {
        const range = bookmarkRange()
        let text = qsTr("Page %1").arg(number(backend.section + 1))
        if (!backend.paged) {
            const start = prose.positionAt(0, view.contentY - prose.y + lineCover.top + 2)
            text = prose.getText(start, Math.min(prose.length, start + 200))
        }
        say(backend.toggleBookmark(range.from, range.to, text) ? qsTr("Bookmarked") : qsTr("Bookmark removed"))
    }

    // Highlights, in the theme's own colors: full for marks beside them, and
    // laid over the page's color for the words themselves, so text reads on them.
    function highlightInk(name) {
        const key = name === "pink" ? "magenta" : name
        return theme.colors[key] || theme.accent
    }
    // On a dark theme a highlight is laid on as a marker pen would: the color
    // itself, with the words over it in the theme's dark ink, lightened only
    // where a theme's color is too dark for that ink to read at 4.5:1. On a
    // light theme, a pale wash of the color under the usual text.
    readonly property var highlightPaint: {
        const paint = {}
        for (const name of ["yellow", "green", "blue", "pink"]) {
            const c = highlightInk(name)
            if (theme.light) {
                paint[name] = Qt.tint(theme.background, Qt.rgba(c.r, c.g, c.b, 0.32))
                continue
            }
            let fill = Qt.rgba(c.r, c.g, c.b, 1)
            for (let i = 0; i < 12 && contrast(theme.background, fill) < 4.5; ++i)
                fill = Qt.tint(fill, Qt.rgba(1, 1, 1, 0.15))
            paint[name] = fill
        }
        return paint
    }
    // The words' color over a highlight: none on a light theme, where the
    // theme's text stays.
    readonly property var highlightText: theme.light ? ({}) : ({ yellow: theme.background, green: theme.background,
                                                                 blue: theme.background, pink: theme.background })
    // On a PDF's or comic's page, which is paper whatever the theme: the colors
    // themselves, laid over the page.
    readonly property var highlightInks: ({ yellow: highlightInk("yellow"), green: highlightInk("green"),
                                            blue: highlightInk("blue"), pink: highlightInk("pink") })
    property string lastHighlightColor: "yellow"
    function paintHighlights() { backend.paintHighlights(prose.textDocument, highlightPaint, highlightText, theme.accent) }
    // A selection made with the mouse, or a highlight clicked: the bar offers
    // what can be done with it.
    function showSelectionBar(existing) {
        selectionBar.page = -1
        selectionBar.highlight = existing
        if (existing >= 0) {
            const h = backend.highlights[existing]
            selectionBar.start = h.start
            selectionBar.end = h.end
        } else {
            selectionBar.start = prose.selectionStart
            selectionBar.end = prose.selectionEnd
        }
        const r = prose.positionToRectangle(selectionBar.start)
        const at = prose.mapToItem(Overlay.overlay, r.x, r.y)
        selectionBar.anchorY = at.y
        selectionBar.anchorBelow = at.y + win.readingSize * 2
        selectionBar.anchorX = prose.mapToItem(Overlay.overlay, prose.width / 2, 0).x
        selectionBar.open()
    }
    // On a PDF's page: an area dragged across, or a highlight clicked.
    function showPageSelectionBar(sheet, area, existing) {
        selectionBar.page = sheet.page
        selectionBar.area = area
        selectionBar.highlight = existing
        const c = sheet.crop
        const left = (area.x - c.x) / c.width * sheet.width, top = (area.y - c.y) / c.height * sheet.height
        const at = sheet.mapToItem(Overlay.overlay, left + area.width / c.width * sheet.width / 2, top)
        selectionBar.anchorX = at.x
        selectionBar.anchorY = at.y
        selectionBar.anchorBelow = at.y + area.height / c.height * sheet.height + 10
        selectionBar.open()
    }
    function selectedText() {
        if (selectionBar.highlight >= 0)
            return backend.highlights[selectionBar.highlight].text
        if (selectionBar.page >= 0) {
            const a = selectionBar.area
            return backend.pageText(selectionBar.page, a.x, a.y, a.width, a.height)
        }
        return prose.selectedText
    }
    // Where a highlight ends in the text: just after its last letter, on
    // that letter's line, where its note's card points.
    function highlightEnd(h) {
        const last = prose.positionToRectangle(Math.max(h.start, h.end - 1))
        const end = prose.positionToRectangle(h.end)
        return end.y === last.y ? Qt.rect(end.x, last.y, 1, last.height)
                                : Qt.rect(last.x + last.height * 0.45, last.y, 1, last.height)
    }
    // The highlight with a note under the pointer, which the note's card
    // shows while the pointer rests there; -1 for none.
    property int hoveredNote: -1
    function hoverHighlight(point) {
        let found = -1
        if (point && !backend.paged) {
            const at = prose.positionAt(point.x, point.y)
            const r = prose.positionToRectangle(at)
            const i = backend.highlightAt(at)
            if (i >= 0 && point.y >= r.y && point.y <= r.y + r.height && backend.highlights[i].note !== "")
                found = i
        }
        if (found === hoveredNote)
            return
        hoveredNote = found
        if (found >= 0 && !(note.visible && !note.peek)) {
            highlightPeek.restart()
        } else {
            highlightPeek.stop()
            if (note.visible && note.peek && note.highlight >= 0)
                noteUnpeek.restart()
        }
    }
    function highlightSelection(color) {
        lastHighlightColor = color
        if (selectionBar.highlight >= 0) {
            backend.setHighlightColor(selectionBar.highlight, color)
        } else if (selectionBar.page >= 0) {
            const a = selectionBar.area
            selectionBar.highlight = backend.addPageHighlight(selectionBar.page, a.x, a.y, a.width, a.height, color)
            clearSelections()
        } else if (prose.selectionEnd > prose.selectionStart) {
            selectionBar.highlight = backend.addHighlight(prose.selectionStart, prose.selectionEnd, prose.selectedText, color)
            prose.deselect()
        }
        return selectionBar.highlight
    }
    function lookUpSelection() {
        const word = selectedText()
        selectionBar.close()
        lookup.ask(word.trim().split(/\s+/).slice(0, 4).join(" "))
    }

    // The keyboard's way to a link: Tab and Shift+Tab step through the links
    // on screen, Enter opens the one chosen, and Escape lets it go.
    property var chosenLink: null
    function linksOnScreen() {
        const top = view.contentY - prose.y + lineCover.top, bottom = view.contentY - prose.y + view.height - lineCover.bottom
        return backend.linksIn(prose.textDocument).filter(link => {
            const y = prose.positionToRectangle(link.start).y
            return y >= top && y < bottom
        })
    }
    function chooseLink(step) {
        const links = linksOnScreen()
        if (links.length === 0) {
            chosenLink = null
            say(qsTr("No links on this page"))
            return
        }
        const at = chosenLink ? links.findIndex(link => link.start === chosenLink.start) : -1
        chosenLink = links[at < 0 ? (step > 0 ? 0 : links.length - 1) : (at + step + links.length) % links.length]
        prose.select(chosenLink.start, chosenLink.end)
    }
    function letLinkGo() {
        if (chosenLink)
            prose.deselect()
        chosenLink = null
    }
    function openChosenLink() {
        const href = chosenLink.href
        letLinkGo()
        openLink(href)
    }
    function clearSelections() {
        chosenLink = null
        prose.deselect()
        for (let i = 0; i < sheets.count; ++i)
            if (sheets.itemAt(i))
                sheets.itemAt(i).clearSelection()
    }
    function say(text, undo) {
        toast = text
        win.undo = undo || null
        toastTimer.interval = undo ? 8000 : 4000
        toastTimer.restart()
    }
    function undoLast() {
        const undo = win.undo
        if (!undo)
            return
        win.undo = null
        toast = ""
        toastTimer.stop()
        undo()
    }
    function startFinding() {
        hitShownInBar = false
        finding = true
        findField.text = backend.query
        findField.selectAll()
        findField.forceActiveFocus()
    }
    // Escape puts the bar away and gives the keys back to the page; the
    // matches stay, for N and Shift+N to go through, until Escape again.
    function stopFinding() {
        finding = false
        prose.deselect()
        view.forceActiveFocus()
        // Without the bar the pages are taller and split anew: a match just
        // turned to stays in view. One read on from keeps the reader's place.
        if (hitShownInBar)
            Qt.callLater(turnToHit)
        hitShownInBar = false
    }
    function forgetMatches() {
        backend.clearSearch()
        prose.deselect()
    }
    function leave() {
        if (opening.running && !opening.closing)
            opening.wantsBack = true
        else if (note.visible && note.peek)
            note.close()
        else if (chosenLink)
            letLinkGo()
        else if (panelView)
            setPanelView(false)
        else if (backend.error !== "")
            backend.dismissError()
        else if (finding)
            stopFinding()
        else if (backend.open && backend.query !== "")
            forgetMatches()
        else if (!backend.open && (searchOpen || shelfSearch.text !== ""))
            closeShelfFind()
        else if (!backend.open && far)
            leaveOverview()
        else if (win.visibility === Window.FullScreen)
            win.showNormal()
        else if (backend.open)
            closeBook()
    }
    // A book goes back to the library as it came, to its place on the
    // shelf or among the covers or in the list, unless pages are set to
    // change at once.
    function closeBook() {
        const path = backend.path
        const book = backend.library.find(b => b.path === path)
        if (!book || backend.transition === "none"
                || !opening.close(book, () => {
                       // The book's place once the library has it again:
                       // chosen, and in sight.
                       const at = win.shelf.findIndex(b => b.path === path)
                       if (at < 0)
                           return null
                       if (shelfView === bookshelf) {
                           bookshelf.currentIndex = at
                           bookshelf.showNow(at)
                           const shown = bookshelf.currentBook()
                           return shown ? shown.coverPlace(opening) : null
                       }
                       shelfView.currentIndex = at
                       shelfView.positionViewAtIndex(at, shelfView === shelfGrid ? GridView.Contain : ListView.Contain)
                       shelfView.forceLayout()
                       const shown = shelfView.currentItem
                       return shown ? shown.coverPlace(opening) : null
                   }))
            backend.close()
    }

    // Long enough to read, as Omacut's and Signed's status lines give it.
    Timer { id: toastTimer; interval: 4000; onTriggered: { win.toast = ""; win.undo = null } }

    Connections {
        target: backend
        // Until the new text is laid out and the view moved to its place, the
        // view still scrolled for the old one isn't the reader moving: taken
        // for it, a jump to a chapter's start landed as far down as the place left.
        function onBookChanged() {
            // Reading direction also emits this. Only a different book resets
            // panel view and zoom.
            if (backend.bookId !== win.trackedBook) {
                win.trackedBook = backend.bookId
                win.panelView = false
                win.zoom = 1
                win.finding = false
            }
            win.restoring = true; win.screenStarted = Date.now(); Qt.callLater(win.restore)
            // A book opened some other way goes back to its shelf up close.
            if (backend.open)
                win.overview = false
            // A note's card and the bar over words chosen belong to the book
            // that was open: another, opened from a terminal, isn't theirs.
            note.close()
            selectionBar.close()
            if (!backend.open) {
                contents.close()
                notebook.close()
            }
        }
        function onSectionChanged() {
            if (win.panelView && !win.panelFromEnd)
                win.panelIndex = 0
            win.restoring = true
            win.clearSelections()
            Qt.callLater(win.restore)
        }
        // New text, for a new section or a new text size: its layout moves the
        // view, which mustn't move the reader's place.
        // The end of the book: said once, as the library marks it finished.
        function onBookFinished() { win.say(qsTr("Finished: %1").arg(backend.title)) }
        function onTextAboutToChange() { win.restoring = true; Qt.callLater(win.restore) }
        function onTargetChanged() { Qt.callLater(win.showTarget) }
        function onHitChanged() { Qt.callLater(win.showHit) }
        function onPasswordChanged() { if (backend.passwordFor !== "") passwordDialog.open() }
    }

    Shortcut { sequence: "?"; enabled: !win.busy; onActivated: help.open() }
    Shortcut { sequence: "Q"; enabled: !win.busy; onActivated: Qt.quit() }
    Shortcut { sequence: "O"; enabled: !win.busy; onActivated: backend.pickFile() }
    Shortcut { sequence: "F"; enabled: !win.busy; onActivated: win.visibility === Window.FullScreen ? win.showNormal() : win.showFullScreen() }
    Shortcut {
        sequence: "Escape"
        // And while a book opens, to take it back once it has.
        enabled: !win.busy || (opening.running && !opening.closing)
        onActivated: win.leave()
    }
    Shortcut { sequences: [StandardKey.Copy]; enabled: backend.open; onActivated: win.copy() }

    Shortcut { sequences: ["Space"]; enabled: win.reading; onActivated: win.forward() }
    Shortcut { sequences: ["Shift+Space"]; enabled: win.reading; onActivated: win.backward() }
    Shortcut { sequences: ["PgDown"]; enabled: win.reading && !win.listKeys; onActivated: win.forward() }
    Shortcut { sequences: ["PgUp"]; enabled: win.reading && !win.listKeys; onActivated: win.backward() }
    // The arrows turn the way the book reads: a manga's next page is to the left.
    Shortcut { sequence: "Right"; enabled: win.reading; onActivated: win.bookRightToLeft ? win.backward() : win.forward() }
    Shortcut { sequence: "Left"; enabled: win.reading; onActivated: win.bookRightToLeft ? win.forward() : win.backward() }
    Shortcut { sequence: "V"; enabled: win.reading && backend.paged; onActivated: win.setPanelView(!win.panelView) }
    Shortcut {
        sequence: "C"
        enabled: win.reading && backend.paged && !noteList.activeFocus
        onActivated: {
            backend.trimMargins = !backend.trimMargins
            win.say(backend.trimMargins ? qsTr("Margins trimmed") : qsTr("Whole pages"))
            Qt.callLater(win.restore)
        }
    }
    Shortcut {
        sequence: "R"
        enabled: win.reading && backend.paged
        onActivated: {
            backend.rightToLeft = !backend.rightToLeft
            win.say(backend.rightToLeft ? qsTr("Read right to left") : qsTr("Read left to right"))
        }
    }
    Shortcut { sequences: ["J"]; enabled: win.reading; onActivated: win.scroll(60) }
    Shortcut { sequences: ["K"]; enabled: win.reading; onActivated: win.scroll(-60) }
    Shortcut { sequences: ["Down"]; enabled: win.reading && !win.listKeys; onActivated: win.scroll(60) }
    Shortcut { sequences: ["Up"]; enabled: win.reading && !win.listKeys; onActivated: win.scroll(-60) }
    Shortcut { sequence: "]"; enabled: win.reading && backend.section + win.step < backend.sectionCount; onActivated: win.jump(backend.section + win.step, 0) }
    Shortcut { sequence: "["; enabled: win.reading; onActivated: win.jump(Math.max(0, backend.section - win.stepBack), 0) }
    Shortcut { sequence: "Home"; enabled: win.reading && !win.listKeys; onActivated: { win.markJump(); win.jump(0, 0) } }
    Shortcut { sequence: "End"; enabled: win.reading && !win.listKeys; onActivated: { win.markJump(); win.jump(backend.sectionCount - 1, 0) } }
    Shortcut { sequence: "B"; enabled: win.reading; onActivated: win.toggleBookmark() }
    // Highlights the words chosen with the mouse, in the color used last.
    Shortcut {
        sequence: "H"
        enabled: win.reading
        onActivated: {
            if (backend.paged) {
                // The page with an area dragged across it, if any.
                for (let i = 0; i < sheets.count; ++i) {
                    const sheet = sheets.itemAt(i)
                    if (sheet && sheet.hasSelection) {
                        selectionBar.page = sheet.page
                        selectionBar.area = sheet.selected
                        selectionBar.highlight = -1
                        win.highlightSelection(win.lastHighlightColor)
                        win.say(qsTr("Highlighted"))
                        return
                    }
                }
            } else if (prose.selectedText.trim() !== "") {
                selectionBar.page = -1
                selectionBar.highlight = -1
                win.highlightSelection(win.lastHighlightColor)
                win.say(qsTr("Highlighted"))
            }
        }
    }
    Shortcut { sequence: "Tab"; enabled: win.reading && !backend.paged && !win.listKeys; onActivated: win.chooseLink(1) }
    Shortcut { sequences: ["Backtab", "Shift+Backtab", "Shift+Tab"]; enabled: win.reading && !backend.paged && !win.listKeys; onActivated: win.chooseLink(-1) }
    Shortcut { sequences: ["Return", "Enter"]; enabled: win.reading && win.chosenLink !== null && !win.listKeys; onActivated: win.openChosenLink() }
    Shortcut { sequences: ["Backspace", "Alt+Left"]; enabled: win.reading && backend.canGoBack; onActivated: win.goBack() }
    Shortcut { sequences: ["Shift+Backspace", "Alt+Right"]; enabled: win.reading && backend.canGoForward; onActivated: win.goForward() }
    Shortcut { sequence: "T"; enabled: backend.open && !win.busy; onActivated: contents.open() }
    Shortcut { sequence: "Ctrl+N"; enabled: backend.open && !win.busy; onActivated: notebook.open() }
    Shortcut { sequence: "G"; enabled: win.reading; onActivated: skim.open() }
    Shortcut { sequences: ["/", StandardKey.Find]; enabled: win.shelfKeys && backend.library.length > 0; onActivated: { win.searchOpen = true; shelfSearch.forceActiveFocus() } }
    Shortcut { sequences: ["/", StandardKey.Find]; enabled: backend.open && settled && !help.opened && !contents.visible && !notebook.visible && !skim.visible; onActivated: win.startFinding() }
    Shortcut { sequences: ["N", StandardKey.FindNext]; enabled: win.reading && backend.hitCount > 0; onActivated: backend.nextHit() }
    Shortcut { sequences: ["Shift+N", StandardKey.FindPrevious]; enabled: win.reading && backend.hitCount > 0; onActivated: backend.previousHit() }
    Shortcut { sequences: ["+", "="]; enabled: win.reading; onActivated: win.resize(1) }
    Shortcut { sequence: "-"; enabled: win.reading; onActivated: win.resize(-1) }
    Shortcut { sequence: "0"; enabled: win.reading; onActivated: win.resize(0) }
    Shortcut { sequence: "W"; enabled: win.reading && backend.paged; onActivated: { win.fitWidth = !win.fitWidth; win.zoom = 1; Qt.callLater(win.restore) } }
    Shortcut { sequence: "D"; enabled: win.reading && backend.paged; onActivated: backend.spread = !backend.spread }
    Shortcut { sequence: "I"; enabled: win.reading && backend.paged; onActivated: backend.tintPages = !backend.tintPages }
    Shortcut {
        sequence: "S"
        enabled: backend.open && !backend.paged && (!win.busy || settings.visible)
        onActivated: settings.visible ? settings.close() : settings.open()
    }
    Shortcut { sequence: "P"; enabled: win.reading; onActivated: win.nextProgress() }
    Shortcut { sequence: "A"; enabled: win.reading; onActivated: win.nextTransition() }

    // The library: arrows through the books, Enter to open, Delete to
    // forget, M to mark read, S for the order, V for covers or a list, Tab
    // for which books, T for books, comics or documents, / to search.
    Shortcut { sequence: "Down"; enabled: win.shelfKeys; onActivated: win.moveShelf(Qt.Key_Down) }
    Shortcut { sequence: "Up"; enabled: win.shelfKeys; onActivated: win.moveShelf(Qt.Key_Up) }
    Shortcut { sequence: "Left"; enabled: win.shelfKeys; onActivated: win.moveShelf(Qt.Key_Left) }
    Shortcut { sequence: "Right"; enabled: win.shelfKeys; onActivated: win.moveShelf(Qt.Key_Right) }
    Shortcut { sequences: ["Return", "Enter"]; enabled: win.shelfKeys && win.shelf.length > 0; onActivated: win.openShelf() }
    Shortcut { sequence: "Delete"; enabled: win.shelfKeys && win.shelf.length > 0; onActivated: win.forget(win.shelfBook()) }
    Shortcut {
        sequence: "M"
        enabled: win.shelfKeys && win.shelf.length > 0
        onActivated: {
            // Read before the change: the book is the library's own entry,
            // and reads as changed once it is.
            const book = win.shelfBook()
            const finished = !book.finished
            backend.setFinished(book.path, finished)
            win.say(finished ? qsTr("Finished") : qsTr("Not finished"))
        }
    }
    Shortcut { sequences: [StandardKey.Undo]; enabled: win.shelfKeys && win.undo !== null; onActivated: win.undoLast() }
    Shortcut { sequence: "S"; enabled: win.shelfKeys; onActivated: win.nextSort() }
    Shortcut { sequence: "V"; enabled: win.shelfKeys; onActivated: win.nextView() }
    Shortcut { sequence: "L"; enabled: win.shelfKeys && win.shelfView === bookshelf; onActivated: win.nextSpine() }
    Shortcut { sequence: "Z"; enabled: win.shelfKeys && win.shelfView === bookshelf; onActivated: win.toggleOverview() }
    Shortcut { sequence: "-"; enabled: win.shelfKeys && win.shelfView === bookshelf; onActivated: win.stepShelves(1) }
    Shortcut { sequences: ["+", "="]; enabled: win.shelfKeys && win.shelfView === bookshelf; onActivated: win.stepShelves(-1) }
    Shortcut {
        sequence: "0"
        enabled: win.shelfKeys && win.shelfView === bookshelf
        onActivated: win.setShelves(bookshelf.usualShelves)
    }
    Shortcut { sequence: "Tab"; enabled: win.shelfKeys; onActivated: win.nextFilter(1) }
    Shortcut { sequences: ["Backtab", "Shift+Backtab", "Shift+Tab"]; enabled: win.shelfKeys; onActivated: win.nextFilter(-1) }
    Shortcut { sequence: "T"; enabled: win.shelfKeys && win.libraryTypes.length > 1; onActivated: win.nextType() }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        enabled: win.settled
        // On a shelf, Space held takes the chosen book out to look at, and
        // letting go puts it back. Here, as every key comes up through this,
        // wherever the focus was left.
        Keys.onPressed: event => {
            if (event.key === Qt.Key_Space && win.shelfView === bookshelf && win.shelfKeys) {
                if (!event.isAutoRepeat)
                    bookshelf.peeking = bookshelf.currentIndex
                event.accepted = true
            }
        }
        Keys.onReleased: event => {
            if (event.key === Qt.Key_Space && !event.isAutoRepeat && bookshelf.peeking >= 0) {
                bookshelf.peeking = -1
                event.accepted = true
            }
        }
        opacity: win.settled ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 100 } }

        StackLayout {
            anchors.fill: parent
            currentIndex: backend.open ? 1 : 0

            // The library: every book read, and the ones waiting in ~/Books, as
            // a grid of covers or a list, in the order and with the books chosen.
            Item {
                objectName: "library"
                // On the shelf the window is the bookcase: wall to wall, its
                // title on the case's top board, the bar over the lowest shelf.
                readonly property bool cased: win.shelfView === bookshelf

                ColumnLayout {
                    id: libraryColumn
                    anchors.fill: parent
                    anchors.topMargin: parent.cased ? 0 : 40
                    anchors.bottomMargin: parent.cased ? 0 : 16 + (shelfFindBar.visible ? shelfFindBar.height : 0)
                    anchors.leftMargin: parent.cased ? 0 : Math.max(24, (parent.width - 1080) / 2)
                    anchors.rightMargin: anchors.leftMargin
                    spacing: parent.cased ? 0 : 14
                    visible: backend.library.length > 0

                    // The title, and on the shelf the case's top board it's on.
                    Rectangle {
                        objectName: "caseTop"
                        readonly property bool cased: libraryColumn.parent.cased
                        Layout.fillWidth: true
                        // On the shelf, nothing but the books: the case is the title.
                        visible: !cased
                        implicitHeight: titleRow.implicitHeight
                        color: "transparent"
                    RowLayout {
                        id: titleRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 16
                        Label {
                            horizontalAlignment: Text.AlignLeft
                            text: qsTr("Library")
                            font.pixelSize: win.uiSize * 2
                            font.bold: true
                        }
                        // Not every book, with the bar that says so put away: which
                        // ones, a click away from the bar to choose others.
                        Label {
                            objectName: "shelfShowing"
                            Layout.alignment: Qt.AlignBaseline
                            visible: win.showingName !== "" && !shelfFindBar.visible && backend.library.length > 0
                            text: win.showingName
                            color: showingArea.containsMouse ? theme.foreground : theme.accent
                            font.pixelSize: Math.round(win.uiSize * 1.3)
                            MouseArea {
                                id: showingArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: { win.searchOpen = true; shelfSearch.forceActiveFocus() }
                            }
                        }
                        // Time spent reading, and books finished, once there's any.
                        Label {
                            objectName: "readingStats"
                            Layout.fillWidth: true
                            Layout.leftMargin: 8
                            horizontalAlignment: Text.AlignLeft
                            color: win.muted
                            elide: Text.ElideRight
                            readonly property var stats: backend.readingStats
                            visible: stats.week > 0 || stats.finishedThisYear > 0
                            text: [stats.today > 0 ? qsTr("Today %1").arg(win.minutes(stats.today)) : "",
                                   stats.week > 0 ? qsTr("This week %1").arg(win.minutes(stats.week)) : "",
                                   stats.finishedThisYear > 0 ? qsTr("%Ln finished this year", "", stats.finishedThisYear) : ""]
                                  .filter(t => t !== "").join("  ·  ")
                        }
                    }
                    }
                    // The books shown: a grid of covers, or a list.
                    FocusScope {
                        id: library
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        GridView {
                            id: shelfGrid
                            // A right click past the books asks for the menu without one.
                            TapHandler {
                                acceptedButtons: Qt.RightButton
                                onTapped: (point, button) => {
                                    const at = point.position
                                    if (shelfGrid.indexAt(at.x + shelfGrid.contentX, at.y + shelfGrid.contentY) < 0)
                                        win.askMenu(-1, shelfGrid, at.x, at.y)
                                }
                            }
                            objectName: "shelf"
                            anchors.fill: parent
                            visible: backend.libraryView === "grid"
                            clip: true
                            readonly property int columns: Math.max(2, Math.floor(width / 190))
                            cellWidth: Math.floor(width / columns)
                            cellHeight: Math.round(cellWidth * 1.5) + Math.round(win.uiSize * 4.4)
                            // Room after the last row for it to come to the top
                            // whole, and a flick settles on a row's start.
                            bottomMargin: cellHeight > 0 ? height % cellHeight : 0
                            snapMode: GridView.SnapToRow
                            // By count, each reading its own entry: the list is new whenever a cover
                            // or a place is saved, and rebuilding every item would lose a click.
                            model: win.shelf.length
                            currentIndex: 0
                            highlightMoveDuration: 0
                            keyNavigationEnabled: false
                            ScrollBar.vertical: ScrollBar {}
                            ScrollSteps {
                                view: shelfGrid
                                step: shelfGrid.cellHeight
                                first: shelfGrid.originY
                                last: Math.max(first, shelfGrid.originY + shelfGrid.contentHeight + shelfGrid.bottomMargin - shelfGrid.height)
                            }

                            delegate: Item {
                                id: card
                                required property int index
                                readonly property var modelData: win.shelf[index] || ({})
                                width: GridView.view.cellWidth
                                height: GridView.view.cellHeight
                                readonly property bool current: GridView.isCurrentItem
                                // Where its cover is, for the opening to take it up from.
                                function coverPlace(target) {
                                    return { rect: cardCover.place(target), angle: 0, spine: null, spineRatio: 0 }
                                }
                                // Read out as a screen reader meets it: the book, and how far it's read.
                                Accessible.role: Accessible.ListItem
                                Accessible.name: win.bookDescription(card.modelData)
                                Accessible.selected: current
                                Accessible.onPressAction: backend.openFile(card.modelData.path)

                                Rectangle {
                                    anchors.fill: parent
                                    anchors.margins: 4
                                    radius: Math.min(6, theme.radius)
                                    color: card.current ? theme.colors.selection : "transparent"
                                }
                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 12
                                    spacing: 6
                                    BookCover {
                                        id: cardCover
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: Math.round(width * 1.5)
                                        book: card.modelData
                                        // Carried off to be read, its place is empty.
                                        opacity: card.current && opening.away ? 0 : 1
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignLeft
                                        text: card.modelData.title
                                        font.bold: true
                                        elide: Text.ElideRight
                                        opacity: card.modelData.exists ? 1 : 0.5
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignLeft
                                        text: card.modelData.exists ? (card.modelData.author || " ") : qsTr("Missing")
                                        color: win.muted
                                        font.pixelSize: Math.round(win.uiSize * 6 / 7)
                                        elide: Text.ElideRight
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                                    onClicked: mouse => {
                                        shelfGrid.currentIndex = card.index
                                        if (mouse.button === Qt.RightButton) {
                                            const at = mapToItem(shelfGrid, mouse.x, mouse.y)
                                            win.askMenu(card.index, shelfGrid, at.x, at.y)
                                        }
                                    }
                                    onDoubleClicked: mouse => { if (mouse.button === Qt.LeftButton) { shelfGrid.currentIndex = card.index; win.openShelf() } }
                                }
                            }
                        }

                        ListView {
                            id: shelfList
                            // A right click past the books asks for the menu without one.
                            TapHandler {
                                acceptedButtons: Qt.RightButton
                                onTapped: (point, button) => {
                                    const at = point.position
                                    if (shelfList.indexAt(at.x + shelfList.contentX, at.y + shelfList.contentY) < 0)
                                        win.askMenu(-1, shelfList, at.x, at.y)
                                }
                            }
                            objectName: "shelfList"
                            anchors.fill: parent
                            visible: backend.libraryView === "list"
                            clip: true
                            spacing: 2
                            readonly property int rowStep: Math.round(win.uiSize * 5) + spacing
                            bottomMargin: rowStep > 0 ? (height + spacing) % rowStep : 0
                            snapMode: ListView.SnapToItem
                            // By count, each reading its own entry: the list is new whenever a cover
                            // or a place is saved, and rebuilding every item would lose a click.
                            model: win.shelf.length
                            currentIndex: 0
                            highlightMoveDuration: 0
                            keyNavigationEnabled: false
                            ScrollBar.vertical: ScrollBar {}
                            ScrollSteps {
                                view: shelfList
                                step: shelfList.rowStep
                                first: shelfList.originY
                                last: Math.max(first, shelfList.originY + shelfList.contentHeight + shelfList.bottomMargin - shelfList.height)
                            }

                            delegate: Rectangle {
                                id: row
                                required property int index
                                readonly property var modelData: win.shelf[index] || ({})
                                width: ListView.view.width
                                height: Math.round(win.uiSize * 5)
                                radius: Math.min(4, theme.radius)
                                color: ListView.isCurrentItem ? theme.colors.selection : "transparent"
                                Accessible.role: Accessible.ListItem
                                Accessible.name: win.bookDescription(row.modelData)
                                Accessible.selected: ListView.isCurrentItem
                                Accessible.onPressAction: backend.openFile(row.modelData.path)
                                function coverPlace(target) {
                                    return { rect: rowCover.place(target), angle: 0, spine: null, spineRatio: 0 }
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 16
                                    spacing: 14
                                    BookCover {
                                        id: rowCover
                                        Layout.preferredHeight: row.height - 12
                                        Layout.preferredWidth: Math.round((row.height - 12) / 1.5)
                                        book: row.modelData
                                        small: true
                                        opacity: row.ListView.isCurrentItem && opening.away ? 0 : 1
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2
                                        // Explicit alignments, so mirroring moves them in a
                                        // right-to-left language whatever the title's script.
                                        Label {
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignLeft
                                            text: row.modelData.title
                                            font.pixelSize: Math.round(win.uiSize * 8 / 7)
                                            font.bold: true
                                            elide: Text.ElideRight
                                            opacity: row.modelData.exists ? 1 : 0.5
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignLeft
                                            text: !row.modelData.exists ? qsTr("Missing: %1").arg(row.modelData.fileName)
                                                  : [row.modelData.author || "",
                                                     win.sharesTitle(row.modelData) ? row.modelData.fileName : ""]
                                                    .filter(t => t !== "").join(" · ") || " "
                                            color: win.muted
                                            elide: Text.ElideRight
                                        }
                                    }
                                    Label {
                                        // Opened but not yet read into, it says so, not "0%".
                                        text: row.modelData.finished ? qsTr("Finished") : !row.modelData.started ? qsTr("New")
                                              : (row.modelData.progress || 0) < 0.01 ? qsTr("Started")
                                              : win.percent(row.modelData.progress)
                                        color: win.muted
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                                    onClicked: mouse => {
                                        shelfList.currentIndex = row.index
                                        if (mouse.button === Qt.RightButton) {
                                            const at = mapToItem(shelfList, mouse.x, mouse.y)
                                            win.askMenu(row.index, shelfList, at.x, at.y)
                                        }
                                    }
                                    onDoubleClicked: mouse => { if (mouse.button === Qt.LeftButton) { shelfList.currentIndex = row.index; win.openShelf() } }
                                }
                            }
                        }

                        Bookshelf {
                            id: bookshelf
                            objectName: "bookshelf"
                            onZoomAsked: by => win.stepShelves(by)
                            anchors.fill: parent
                            shelfHeight: backend.shelfHeight
                            overview: win.overview
                            moves: backend.transition !== "none"
                            visible: backend.libraryView === "shelf" || backend.libraryView === "display"
                            faceOut: backend.libraryView === "display"
                            fullBleed: true
                            spineStyle: backend.spineStyle
                            arrangement: backend.libraryFilter + "|" + win.shownTypes.join(",") + "|" + backend.librarySort + "|" + shelfSearch.text.trim()
                            footCovered: shelfFindBar.visible
                            model: win.shelf
                            onActivated: win.openShelf()
                            onMenuAsked: (index, x, y) => win.askMenu(index, bookshelf, x, y)
                        }

                        // The shelf has no heading, so what the keys do there is
                        // also in a right click: on a book, what's done to it,
                        // then, anywhere, how the shelf is shown.
                        Menu {
                            id: shelfMenu
                            objectName: "shelfMenu"
                            property var book: null
                            readonly property bool forBook: book !== null
                            // How the spines look is asked only where there are
                            // spines: a submenu can't be hidden itself, so its item is.
                            onAboutToShow: {
                                const spines = backend.libraryView === "shelf" || backend.libraryView === "display"
                                for (let i = 0; i < count; ++i) {
                                    const item = itemAt(i)
                                    if (item && (item.subMenu === spinesMenu || item.subMenu === shelvesMenu)) {
                                        item.visible = spines
                                        item.height = spines ? item.implicitHeight : 0
                                    }
                                }
                            }
                            background: Rectangle {
                                implicitWidth: 200
                                color: win.panel
                                border.color: win.edge
                                radius: theme.radius
                            }
                            MenuItem {
                                text: qsTr("Open")
                                visible: shelfMenu.forBook
                                height: visible ? implicitHeight : 0
                                // From further back, gone up to and then opened.
                                onTriggered: {
                                    win.openShelf(true)
                                }
                            }
                            MenuItem {
                                text: shelfMenu.book && shelfMenu.book.finished ? qsTr("Mark as not finished") : qsTr("Mark as finished")
                                visible: shelfMenu.forBook
                                height: visible ? implicitHeight : 0
                                onTriggered: {
                                    const book = shelfMenu.book
                                    const finished = !book.finished
                                    backend.setFinished(book.path, finished)
                                    win.say(finished ? qsTr("Finished") : qsTr("Not finished"))
                                }
                            }
                            MenuItem {
                                text: qsTr("Forget")
                                visible: shelfMenu.forBook
                                height: visible ? implicitHeight : 0
                                onTriggered: win.forget(shelfMenu.book)
                            }
                            MenuSeparator {
                                visible: shelfMenu.forBook
                                height: visible ? implicitHeight : 0
                            }
                            MenuItem {
                                text: qsTr("Find…")
                                onTriggered: { win.searchOpen = true; shelfSearch.forceActiveFocus() }
                            }
                            Menu {
                                title: qsTr("Show")
                                background: Rectangle {
                                    implicitWidth: 200
                                    color: win.panel
                                    border.color: win.edge
                                    radius: theme.radius
                                }
                                Repeater {
                                    model: ["all", "reading", "unread", "finished"]
                                    delegate: MenuItem {
                                        required property string modelData
                                        text: win.filterName(modelData)
                                        checkable: true
                                        checked: backend.libraryFilter === modelData
                                        onTriggered: backend.libraryFilter = modelData
                                    }
                                }
                                // Which of its types the library shows, when it holds more than one.
                                MenuSeparator {
                                    visible: win.libraryTypes.length > 1
                                    height: visible ? implicitHeight : 0
                                }
                                Repeater {
                                    model: win.libraryTypes.length > 1 ? win.libraryTypes : []
                                    delegate: MenuItem {
                                        required property string modelData
                                        text: win.typeName(modelData)
                                        checkable: true
                                        checked: win.shownTypes.includes(modelData)
                                        // The check is the library's to say: the last type shown stays checked.
                                        onTriggered: { win.toggleType(modelData); checked = Qt.binding(() => win.shownTypes.includes(modelData)) }
                                    }
                                }
                            }
                            Menu {
                                title: qsTr("Sort by")
                                background: Rectangle {
                                    implicitWidth: 200
                                    color: win.panel
                                    border.color: win.edge
                                    radius: theme.radius
                                }
                                Repeater {
                                    model: ["recent", "title", "author", "progress"]
                                    delegate: MenuItem {
                                        required property string modelData
                                        text: win.sortName(modelData)
                                        checkable: true
                                        checked: backend.librarySort === modelData
                                        onTriggered: win.setSort(modelData)
                                    }
                                }
                            }
                            Menu {
                                title: qsTr("View")
                                background: Rectangle {
                                    implicitWidth: 200
                                    color: win.panel
                                    border.color: win.edge
                                    radius: theme.radius
                                }
                                Repeater {
                                    model: [{ key: "grid", name: qsTr("Covers") }, { key: "list", name: qsTr("List") },
                                            { key: "shelf", name: qsTr("Shelf") }, { key: "display", name: qsTr("Covers on a shelf") }]
                                    delegate: MenuItem {
                                        required property var modelData
                                        text: modelData.name
                                        checkable: true
                                        checked: backend.libraryView === modelData.key
                                        onTriggered: backend.libraryView = modelData.key
                                    }
                                }
                            }
                            Menu {
                                id: spinesMenu
                                title: qsTr("Spines")
                                background: Rectangle {
                                    implicitWidth: 200
                                    color: win.panel
                                    border.color: win.edge
                                    radius: theme.radius
                                }
                                Repeater {
                                    model: backend.spineStyles
                                    delegate: MenuItem {
                                        required property string modelData
                                        text: win.spineName(modelData)
                                        checkable: true
                                        checked: backend.spineStyle === modelData
                                        onTriggered: {
                                            backend.spineStyle = modelData
                                            win.say(qsTr("Spines: %1").arg(win.spineName(modelData)))
                                        }
                                    }
                                }
                            }
                            // How many shelves show at once, or all of them.
                            Menu {
                                id: shelvesMenu
                                objectName: "shelvesMenu"
                                title: qsTr("Shelves")
                                background: Rectangle {
                                    implicitWidth: 200
                                    color: win.panel
                                    border.color: win.edge
                                    radius: theme.radius
                                }
                                Repeater {
                                    model: bookshelf.mostShelves
                                    delegate: MenuItem {
                                        required property int index
                                        text: qsTr("%Ln shelves", "", index + 1)
                                        checkable: true
                                        checked: !win.far && bookshelf.perView === index + 1
                                        onTriggered: { win.setShelves(index + 1); checked = Qt.binding(() => !win.far && bookshelf.perView === index + 1) }
                                    }
                                }
                                MenuSeparator {}
                                MenuItem {
                                    text: qsTr("Every shelf")
                                    checkable: true
                                    checked: win.far
                                    // The check is the shelf's to say: one all in view stays as it is.
                                    onTriggered: { win.toggleOverview(); checked = Qt.binding(() => win.far) }
                                }
                            }
                            MenuSeparator {}
                            MenuItem {
                                text: qsTr("Open a book…")
                                onTriggered: backend.pickFile()
                            }
                            MenuItem {
                                text: qsTr("Keyboard shortcuts")
                                onTriggered: help.open()
                            }
                            onClosed: if (!win.searchOpen) library.forceActiveFocus()
                        }

                        // A search or a filter with nothing in it: on the shelf, on
                        // the wall where its books would stand, clear of the boards.
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: bookshelf.visible ? Math.round(bookshelf.floorOf(0) - bookshelf.bookHeight / 2 - height / 2)
                                                 : Math.round((parent.height - height) / 2)
                            width: Math.min(parent.width - 48, 420)
                            visible: win.shelf.length === 0
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: win.muted
                            // With types hidden, saying so, as it may be why.
                            text: (shelfSearch.text.trim() !== "" ? qsTr("No books match “%1”.").arg(shelfSearch.text.trim())
                                 : backend.libraryFilter === "reading" ? qsTr("Nothing you're reading just now.")
                                 : backend.libraryFilter === "unread" ? qsTr("Every book here has been started.")
                                 : backend.libraryFilter === "finished" ? qsTr("No books finished yet.")
                                 : qsTr("No books here yet."))
                                 + (win.typesHidden ? " " + qsTr("Showing only: %1.").arg(win.typesName) : "")
                        }
                    }
                }

                // Searching the library, as a book is searched, and which books
                // and in what order: / brings the bar up along the foot, the shelf
                // narrows as words are typed or a filter is chosen, Enter opens
                // the book chosen, Escape puts the bar away.
                Rectangle {
                    id: shelfFindBar
                    objectName: "shelfFindBar"
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: shelfFindRow.implicitHeight + 16
                    visible: backend.library.length > 0 && (win.searchOpen || shelfSearch.text !== "" || sortMenu.visible)
                    color: win.panel
                    // Over the lowest shelf, it casts a little shadow up the books.
                    Rectangle {
                        anchors.bottom: parent.top
                        width: parent.width
                        height: 10
                        visible: win.shelfView === bookshelf
                        gradient: Gradient {
                            GradientStop { position: 0; color: "transparent" }
                            GradientStop { position: 1; color: Qt.rgba(0, 0, 0, 0.3) }
                        }
                    }

                    RowLayout {
                        id: shelfFindRow
                        anchors.fill: parent
                        anchors.leftMargin: 16
                        anchors.rightMargin: 16
                        spacing: 16

                        FindField {
                            id: shelfSearch
                            objectName: "shelfSearch"
                            // Less of it on a narrow window, so the filters and order still fit.
                            Layout.preferredWidth: win.width < 760 ? 140 : 300
                            Layout.minimumWidth: 140
                            placeholder: qsTr("Search titles and authors")
                            Keys.onEscapePressed: win.closeShelfFind()
                            // Tab and Shift+Tab step through the filters here as on the shelf.
                            // Some keyboards send Shift+Tab as Tab with Shift held.
                            Keys.onTabPressed: event => win.nextFilter(event.modifiers & Qt.ShiftModifier ? -1 : 1)
                            Keys.onBacktabPressed: win.nextFilter(-1)
                            Keys.onDownPressed: library.forceActiveFocus()
                            Keys.onReturnPressed: { library.forceActiveFocus(); win.openShelf() }
                            Keys.onEnterPressed: { library.forceActiveFocus(); win.openShelf() }
                        }
                        Label {
                            id: shelfFindStatus
                            objectName: "shelfFindStatus"
                            Layout.maximumWidth: implicitWidth
                            Layout.fillWidth: true
                            color: win.muted
                            font.family: win.mono
                            font.pixelSize: win.figureSize
                            elide: Text.ElideRight
                            text: shelfSearch.text.trim() === "" ? ""
                                : win.shelf.length === 0 ? qsTr("No matches")
                                : qsTr("%Ln books", "", win.shelf.length)
                        }
                        // The filters, as words: the one chosen in full ink, underlined,
                        // with how many books it holds; the others quiet.
                        Label {
                            visible: shelfFindStatus.text !== ""
                            text: "·"
                            color: win.muted
                        }
                        Row {
                            spacing: Math.round(win.uiSize * 1.4)
                            Repeater {
                                model: ["all", "reading", "unread", "finished"].map(key => ({ key: key, label: win.filterName(key) }))
                                delegate: Item {
                                    id: chip
                                    required property var modelData
                                    readonly property bool chosen: backend.libraryFilter === modelData.key
                                    Accessible.role: Accessible.RadioButton
                                    Accessible.name: chip.modelData.label
                                    Accessible.checked: chosen
                                    Accessible.onPressAction: backend.libraryFilter = modelData.key
                                    implicitWidth: chipLabel.implicitWidth
                                    implicitHeight: Math.round(win.uiSize * 2.1)
                                    Label {
                                        id: chipLabel
                                        anchors.centerIn: parent
                                        text: chip.chosen && chip.modelData.key !== "all"
                                              ? chip.modelData.label + "  " + win.number(win.countIn(chip.modelData.key))
                                              : chip.modelData.label
                                        color: chip.chosen || chipArea.containsMouse ? theme.foreground : win.muted
                                    }
                                    Rectangle {
                                        anchors.left: chipLabel.left
                                        anchors.right: chipLabel.right
                                        anchors.top: chipLabel.bottom
                                        anchors.topMargin: 3
                                        height: 2
                                        radius: 1
                                        color: theme.accent
                                        visible: chip.chosen
                                    }
                                    MouseArea {
                                        id: chipArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: backend.libraryFilter = chip.modelData.key
                                    }
                                }
                            }
                        }
                        Item { Layout.fillWidth: true }
                        // The order, as a menu that shows every choice, and the types
                        // shown; S and T still step through them, as ? says.
                        Rectangle {
                            id: sortButton
                            objectName: "shelfOrder"
                            implicitWidth: sortRow.implicitWidth + 20
                            implicitHeight: Math.round(win.uiSize * 2.1)
                            radius: Math.min(4, theme.radius)
                            color: "transparent"
                            Accessible.role: Accessible.ButtonMenu
                            Accessible.name: qsTr("Sort by: %1").arg(win.sortName(backend.librarySort))
                            Accessible.onPressAction: sortMenu.open()
                            Row {
                                id: sortRow
                                anchors.centerIn: parent
                                spacing: 8
                                Label {
                                    id: sortLabel
                                    anchors.verticalCenter: parent.verticalCenter
                                    // And the types shown, when some are hidden: the menu holds both.
                                    text: win.sortName(backend.librarySort) + (win.typesHidden ? "  ·  " + win.typesName : "")
                                    color: sortArea.containsMouse || sortMenu.visible ? theme.foreground : win.muted
                                }
                                // A chevron, pointing at the menu above.
                                Canvas {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 9
                                    height: 5
                                    readonly property color ink: win.muted
                                    onInkChanged: requestPaint()
                                    onPaint: {
                                        const g = getContext("2d")
                                        g.reset()
                                        g.strokeStyle = ink
                                        g.lineWidth = 1.5
                                        g.lineCap = "round"
                                        g.lineJoin = "round"
                                        g.beginPath()
                                        g.moveTo(1, height - 1)
                                        g.lineTo(width / 2, 1)
                                        g.lineTo(width - 1, height - 1)
                                        g.stroke()
                                    }
                                }
                            }
                            MouseArea {
                                id: sortArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: sortMenu.visible ? sortMenu.close() : sortMenu.open()
                            }
                            Menu {
                                id: sortMenu
                                objectName: "sortMenu"
                                // At the window's foot, it opens upward.
                                y: -height - 4
                                x: parent.width - width
                                background: Rectangle {
                                    implicitWidth: 180
                                    color: win.panel
                                    border.color: win.edge
                                    radius: theme.radius
                                }
                                Repeater {
                                    model: ["recent", "title", "author", "progress"]
                                    delegate: MenuItem {
                                        required property string modelData
                                        text: win.sortName(modelData)
                                        checkable: true
                                        checked: backend.librarySort === modelData
                                        onTriggered: win.setSort(modelData)
                                    }
                                }
                                // Which of its types the library shows, when it holds more than one.
                                MenuSeparator {
                                    visible: win.libraryTypes.length > 1
                                    height: visible ? implicitHeight : 0
                                }
                                Repeater {
                                    model: win.libraryTypes.length > 1 ? win.libraryTypes : []
                                    delegate: MenuItem {
                                        required property string modelData
                                        text: win.typeName(modelData)
                                        checkable: true
                                        checked: win.shownTypes.includes(modelData)
                                        // The check is the library's to say: the last type shown stays checked.
                                        onTriggered: { win.toggleType(modelData); checked = Qt.binding(() => win.shownTypes.includes(modelData)) }
                                    }
                                }
                                onClosed: shelfSearch.forceActiveFocus()
                            }
                        }
                    }
                }

                // Nothing read yet: say how to start, never a blank page.
                ColumnLayout {
                    objectName: "empty"
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 48, 480)
                    spacing: 16
                    visible: backend.library.length === 0

                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Nothing to read yet")
                        font.pixelSize: win.uiSize * 2
                        font.bold: true
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Open a PDF, EPUB, comic, Markdown or text file, or drop one on the window. Books put in ~/Books appear here by themselves.")
                        color: win.muted
                        wrapMode: Text.Wrap
                    }
                    // The family's own button, drawn in the theme's accent.
                    DialogButton {
                        id: openButton
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Open…")
                        primary: true
                        focusPolicy: Qt.NoFocus
                        onClicked: backend.pickFile()
                    }
                }
            }

            // The reader: one section at a time, pages drawn or text laid out.
            Item {
                id: readerPane
                objectName: "reader"

                // The page in view, on the window's color, so a turn can move
                // it as a whole.
                // Turning pages stay inside the reading area.
                Item {
                    id: turnArea
                    anchors.fill: parent
                    // A page drawn edge to edge keeps clear of the way back to
                    // the library above it; a flowing book's own margin has room.
                    anchors.topMargin: backend.paged ? backTo.height : 0
                    anchors.bottomMargin: statusBar.height + (findBar.visible ? findBar.height : 0)
                    // A page turning over comes toward the reader, and may
                    // stand a little past the reading area as it does.
                    clip: win.turnKind !== "" && win.turnKind !== "flip"

                    Item {
                        id: stage
                        objectName: "stage"
                        readonly property bool front: win.turnKind === "cover" && win.turnDirection > 0
                        anchors.fill: parent
                        z: front ? 1 : 0
                        // A fade takes the page out and the next one in, with only
                        // a moment where both are faint, so two pages of words
                        // barely show through each other and the page never
                        // stands empty.
                        opacity: win.turnKind === "fade" ? Math.max(0, Math.min(1, (win.turnProgress - 0.4) / 0.6)) : 1
                        transform: [
                            Translate {
                                x: win.turnKind === "slide" ? win.turnSide * stage.width * (1 - win.turnProgress)
                                 : win.turnKind === "cover" && win.turnDirection > 0 ? win.turnSide * stage.width * (1 - win.turnProgress) : 0
                            }
                        ]

                        Rectangle {
                            anchors.fill: parent
                            color: theme.background
                        }

                        // A flowing book shows a page at a time: its margin at the top
                        // hides the end of the page before, and below its last line,
                        // the page after is hidden behind the page's color.
                        QtObject {
                            id: lineCover
                            readonly property real top: backend.paged ? 0 : prose.y
                            readonly property real bottom: {
                                if (backend.paged)
                                    return 0
                                const at = win.pageIndexAt(view.contentY)
                                if (at + 1 >= win.pageTops.length)
                                    return prose.margin
                                return Math.max(0, view.height - (prose.y + win.pageTops[at + 1] - view.contentY))
                            }
                        }

                        Flickable {
                            id: view
                            objectName: "view"
                            anchors.fill: parent
                            clip: true
                            // The mouse selects words; the wheel, the touchpad and the
                            // keys move through the book.
                            acceptedButtons: Qt.NoButton
                            boundsBehavior: Flickable.StopAtBounds
                            contentWidth: backend.paged ? Math.max(width, spreadRow.width + 2 * spreadRow.margin) : width
                            // A flowing book's last page is shown whole, the view's height below its start.
                            contentHeight: backend.paged ? spreadRow.height + 2 * spreadRow.margin
                                                         : Math.max(prose.height + 2 * prose.margin, win.lastPageTop + height)
                            // A flowing book's pages turn rather than scroll.
                            interactive: backend.paged
                            ScrollBar.vertical: ScrollBar { policy: backend.paged ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }
                            ScrollBar.horizontal: ScrollBar {}

                            // Ctrl with the wheel zooms a page around the pointer, or sets a
                            // flowing book's text larger or smaller; a pinch zooms too.
                            WheelHandler {
                                acceptedModifiers: Qt.ControlModifier
                                // Qt on Wayland calls every pointer on a seat with a
                                // touchpad a touchpad, the mouse included.
                                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                target: null
                                // A step of text size for each notch's worth: a touchpad
                                // and a finer wheel send a notch in many small parts.
                                property real turned: 0
                                onWheel: event => {
                                    if (backend.paged) {
                                        win.zoomAt(Math.pow(1.0015, event.angleDelta.y), point.position.x, point.position.y)
                                        return
                                    }
                                    turned += event.angleDelta.y
                                    while (Math.abs(turned) >= 120) {
                                        win.resize(turned > 0 ? 1 : -1)
                                        turned -= turned > 0 ? 120 : -120
                                    }
                                }
                            }
                            // The wheel and the touchpad turn a flowing book's pages: a
                            // notch, or a swipe's worth, a page, and one turn per swipe. So do
                            // a PDF's or comic's pages fitted whole in the window, which have
                            // nothing to scroll; and none turn under a footnote or settings.
                            WheelHandler {
                                acceptedModifiers: Qt.NoModifier
                                enabled: win.reading && (!backend.paged || view.contentHeight <= view.height + 2)
                                target: null
                                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                property real gathered: 0
                                property real notched: 0
                                property bool swipeTurned: false
                                onWheel: event => {
                                    // A touchpad's swipe comes in phases, and turns one
                                    // page once it has gone far enough, however long it goes on.
                                    if (event.phase !== Qt.NoScrollPhase) {
                                        if (event.phase === Qt.ScrollBegin) {
                                            gathered = 0
                                            swipeTurned = false
                                        }
                                        if (swipeTurned)
                                            return
                                        gathered += event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y / 8
                                        if (Math.abs(gathered) >= 40) {
                                            gathered < 0 ? win.forward() : win.backward()
                                            swipeTurned = true
                                        }
                                        return
                                    }
                                    // A mouse wheel's notch turns a page, whole or
                                    // sent in parts as a finer wheel sends it.
                                    if (notched * event.angleDelta.y < 0)
                                        notched = 0
                                    notched += event.angleDelta.y
                                    if (Math.abs(notched) >= 120) {
                                        notched < 0 ? win.forward() : win.backward()
                                        notched = 0
                                    }
                                }
                            }
                            PinchHandler {
                                target: null
                                enabled: backend.paged
                                property real last: 1
                                onActiveChanged: last = 1
                                onActiveScaleChanged: {
                                    win.zoomAt(activeScale / last, centroid.position.x, centroid.position.y)
                                    last = activeScale
                                }
                            }
                            // Where the view stood when the place was last taken from
                            // it. As its size changes the view rounds itself to whole
                            // pixels, which is not the reader moving: under the find
                            // bar, where the pages split anew, that would make the
                            // page shown there the place, and Escape return to the
                            // page before the one being read.
                            property real placedY: 0
                            onContentYChanged: {
                                if (win.restoring) {
                                    placedY = contentY
                                } else if (contentHeight > height && Math.abs(contentY - placedY) >= 1) {
                                    placedY = contentY
                                    backend.position = contentY / (contentHeight - height)
                                    win.tellCharacter()
                                } else if (contentHeight <= height && !backend.paged && backend.section === backend.sectionCount - 1) {
                                    // A last chapter on one screen has nowhere to scroll: it's read.
                                    backend.position = 1
                                }
                            }
                            onContentHeightChanged: Qt.callLater(win.restore)
                            onHeightChanged: Qt.callLater(win.restore)
                            onWidthChanged: Qt.callLater(win.restore)

                            // A paged book's page, or two side by side, fitted to the
                            // window and then zoomed. Books keep their own reading
                            // direction, whatever the interface's.
                            Row {
                                id: spreadRow
                                objectName: "spread"
                                readonly property int margin: 16
                                readonly property real aspects: win.shownPages.reduce((sum, page) => sum + win.aspect(page), 0) || 1
                                readonly property real available: view.width - 2 * margin - spacing * Math.max(0, win.shownPages.length - 1)
                                readonly property real fitted: win.fitWidth ? available / aspects
                                                                            : Math.min(view.height - 2 * margin, available / aspects)
                                readonly property real pageHeight: Math.max(48, fitted * win.zoom)
                                LayoutMirroring.enabled: false
                                // A manga's spread starts on the right.
                                layoutDirection: win.bookRightToLeft ? Qt.RightToLeft : Qt.LeftToRight
                                visible: backend.paged
                                x: Math.max(margin, (view.width - width) / 2)
                                // A page shorter than the window, as a wide one is, sits in its middle.
                                y: Math.max(margin, (view.height - height) / 2)
                                spacing: 8

                                Repeater {
                                    id: sheets
                                    model: win.shownPages
                                    delegate: BookPage {
                                        id: pageSheet
                                        required property int modelData
                                        page: modelData
                                        tint: win.tint
                                        crop: win.crop(modelData)
                                        highlight: theme.accent
                                        spotlight: win.panelView && win.panelIndex >= 0 && win.panelIndex < win.panels.length
                                                   && modelData === backend.section
                                                   ? Qt.rect(win.panels[win.panelIndex].x, win.panels[win.panelIndex].y,
                                                             win.panels[win.panelIndex].width, win.panels[win.panelIndex].height)
                                                   : Qt.rect(0, 0, 0, 0)
                                        width: Math.round(spreadRow.pageHeight * win.aspect(modelData))
                                        height: Math.round(spreadRow.pageHeight)
                                        highlightColors: win.highlightInks
                                        onSelectionMade: area => win.showPageSelectionBar(pageSheet, area, -1)
                                        onHighlightClicked: index => {
                                            const h = backend.highlights[index]
                                            win.showPageSelectionBar(pageSheet, Qt.rect(h.x, h.y, h.width, h.height), index)
                                        }
                                        onFollow: (target, url) => { if (target >= 0) { win.markJump(); win.jump(target, 0) } else win.openOutside(url) }
                                        onSelectionStarted: {
                                            prose.deselect()
                                            for (let i = 0; i < sheets.count; ++i)
                                                if (sheets.itemAt(i) && sheets.itemAt(i) !== pageSheet)
                                                    sheets.itemAt(i).clearSelection()
                                        }
                                    }
                                }
                            }

                            // A flowing book's chapter, in the theme's colors and the
                            // reading text size. Read-only, but its words can be selected.
                            TextEdit {
                                id: prose
                                objectName: "prose"
                                Accessible.name: backend.chapterLabel || backend.title
                                readonly property int margin: 40
                                visible: !backend.paged
                                x: (view.width - width) / 2
                                y: margin + win.pageBalance
                                width: Math.max(200, Math.min(view.width - 2 * 32, win.readingSize * win.columnChars))
                                text: backend.text
                                textFormat: backend.textFormat
                                baseUrl: backend.baseUrl
                                readOnly: true
                                selectByMouse: true
                                persistentSelection: true
                                // Never the keyboard's: the keys turn pages.
                                activeFocusOnPress: false
                                wrapMode: TextEdit.Wrap
                                font.pixelSize: win.readingSize
                                // Noto Serif comes with Omarchy; elsewhere fontconfig finds the
                                // nearest. The sans is the desktop's own.
                                font.family: backend.typeface === "serif" ? "Noto Serif" : "Noto Sans"
                                color: theme.foreground
                                selectionColor: theme.accent
                                selectedTextColor: theme.accentForeground
                                readonly property real paragraphGap: Math.round(win.readingSize * 0.75)
                                function typeset() { backend.typeset(textDocument, win.lineHeight, paragraphGap, backend.justify) }
                                onTextChanged: {
                                    backend.loadImages(textDocument)
                                    typeset()
                                    win.paintHighlights()
                                }
                                // The end of a selection made with the mouse, or a click on a highlight.
                                PointHandler {
                                    acceptedButtons: Qt.LeftButton
                                    onActiveChanged: {
                                        if (active)
                                            return
                                        if (prose.selectedText.trim() !== "" && !win.chosenLink && !win.finding) {
                                            win.showSelectionBar(-1)
                                        } else if (prose.selectedText === "" && prose.hoveredLink === "") {
                                            const at = backend.highlightAt(prose.positionAt(point.position.x, point.position.y))
                                            if (at >= 0)
                                                win.showSelectionBar(at)
                                        }
                                    }
                                }
                                onParagraphGapChanged: typeset()
                                Connections {
                                    target: backend
                                    function onSettingsChanged() { prose.typeset() }
                                    function onHighlightsChanged() { win.paintHighlights() }
                                }
                                Connections {
                                    target: theme
                                    function onChanged() { win.paintHighlights() }
                                }
                                onLinkActivated: link => win.openLink(link)
                                // Resting on a note's number shows the note there,
                                // for as long as the pointer stays on it or the note.
                                onLinkHovered: link => {
                                    if (link !== "" && backend.note(link) !== "" && !note.visible) {
                                        notePeek.link = link
                                        notePeek.restart()
                                    } else if (link === "") {
                                        notePeek.stop()
                                        if (note.visible && note.peek)
                                            noteUnpeek.restart()
                                    }
                                }
                                Timer {
                                    id: notePeek
                                    property string link: ""
                                    interval: 120
                                    onTriggered: if (prose.hoveredLink === link && !win.busy) win.openLink(link, true)
                                }
                                Timer {
                                    id: noteUnpeek
                                    // Time to cross from the words to the card.
                                    interval: 400
                                    onTriggered: if (note.peek && !note.hovered && prose.hoveredLink === ""
                                                     && (note.highlight < 0 || win.hoveredNote !== note.highlight)) note.close()
                                }

                                HoverHandler {
                                    cursorShape: prose.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor
                                    onPointChanged: win.hoverHighlight(point.position)
                                    onHoveredChanged: if (!hovered) win.hoverHighlight(null)
                                }
                                Timer {
                                    id: highlightPeek
                                    interval: 120
                                    onTriggered: if (win.hoveredNote >= 0 && !win.busy) note.showHighlight(win.hoveredNote, true)
                                }
                            }
                        }

                        // The lines the view's edges cut through, hidden. The
                        // scroll bar stays above them.
                        Rectangle {
                            objectName: "topCover"
                            anchors { left: parent.left; right: parent.right; top: parent.top; rightMargin: 16 }
                            height: lineCover.top
                            visible: height > 0
                            color: theme.background
                        }
                        Rectangle {
                            objectName: "bottomCover"
                            anchors { left: parent.left; right: parent.right; bottom: parent.bottom; rightMargin: 16 }
                            height: lineCover.bottom
                            visible: height > 0
                            color: theme.background
                        }

                        // A ribbon on a bookmarked page, as on a book's corner.
                        Canvas {
                            id: ribbon
                            objectName: "bookmarkRibbon"
                            anchors.top: parent.top
                            anchors.right: parent.right
                            // At the page's corner.
                            anchors.rightMargin: 28
                            width: 14
                            height: 26
                            visible: win.bookmarkHere
                            onPaint: {
                                const g = getContext("2d")
                                g.reset()
                                g.fillStyle = theme.accent
                                g.beginPath()
                                g.moveTo(0, 0)
                                g.lineTo(width, 0)
                                g.lineTo(width, height)
                                g.lineTo(width / 2, height - 6)
                                g.lineTo(0, height)
                                g.closePath()
                                g.fill()
                            }
                            Connections {
                                target: theme
                                function onChanged() { ribbon.requestPaint() }
                            }
                        }

                        // A page sliding over another casts a narrow shadow just
                        // past its edge, rather than darkening the page beneath.
                        Rectangle {
                            id: coverEdgeIn
                            readonly property bool onLeft: win.turnSide > 0
                            visible: win.turnKind === "cover" && win.turnDirection > 0
                            width: 28
                            height: parent.height
                            x: onLeft ? -width : parent.width
                            opacity: 0.35
                            gradient: Gradient {
                                orientation: Gradient.Horizontal
                                GradientStop { position: 0; color: coverEdgeIn.onLeft ? "transparent" : "black" }
                                GradientStop { position: 1; color: coverEdgeIn.onLeft ? "black" : "transparent" }
                            }
                        }
                    }

                    // The picture of the page being left. Between turns it waits
                    // out of sight, where it can still be drawn into.
                    ShaderEffectSource {
                        id: snapshot
                        objectName: "snapshot"
                        sourceItem: stage
                        live: false
                        width: stage.width
                        height: stage.height
                        x: win.turnKind === "" ? -width - 64
                         : win.turnKind === "slide" ? -win.turnSide * width * win.turnProgress
                         : win.turnKind === "cover" && win.turnDirection < 0 ? -win.turnSide * width * win.turnProgress : 0
                        z: stage.front ? 0 : 1
                        textureSize: Qt.size(Math.ceil(width * Screen.devicePixelRatio), Math.ceil(height * Screen.devicePixelRatio))
                        opacity: win.turnKind === "fade" ? Math.max(0, 1 - win.turnProgress / 0.6) : 1

                        // A page sliding over another casts a narrow shadow just
                        // past its edge, rather than darkening the page beneath.
                        Rectangle {
                            id: coverEdgeOut
                            readonly property bool onLeft: win.turnSide < 0
                            visible: win.turnKind === "cover" && win.turnDirection < 0
                            width: 28
                            height: parent.height
                            x: onLeft ? -width : parent.width
                            opacity: 0.35
                            gradient: Gradient {
                                orientation: Gradient.Horizontal
                                GradientStop { position: 0; color: coverEdgeOut.onLeft ? "transparent" : "black" }
                                GradientStop { position: 1; color: coverEdgeOut.onLeft ? "black" : "transparent" }
                            }
                        }
                    }

                    // The page turning over casts a soft shadow on the page
                    // beneath, beside its edge, longer the higher it stands.
                    Rectangle {
                        visible: win.turnKind === "flip"
                        z: 1.5
                        x: win.turnSpine + Math.max(0, win.flipReach(win.turnOver))
                        width: win.turnLeaf * 0.3 * Math.sin(win.turnOver * Math.PI)
                        height: parent.height
                        opacity: 0.45 * Math.sin(win.turnOver * Math.PI)
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0; color: "black" }
                            GradientStop { position: 1; color: "transparent" }
                        }
                    }

                    // The page turning over, from the spine to its edge. Going
                    // forward it's the page being left; going back, the page
                    // before, coming over from the left. It lifts toward the
                    // reader, shows its back as it passes the spine, and is
                    // gone as it lies down on the other side.
                    ShaderEffectSource {
                        id: leaf
                        objectName: "leaf"
                        readonly property bool turning: win.turnKind === "flip"
                        readonly property bool back: win.turnOver > 0.5
                        visible: turning
                        sourceItem: turning ? (win.turnDirection > 0 ? snapshot : stage) : null
                        hideSource: turning
                        sourceRect: Qt.rect(win.turnSpine, 0, win.turnLeaf, turnArea.height)
                        x: win.turnSpine
                        z: 2
                        width: win.turnLeaf
                        height: turnArea.height
                        textureSize: Qt.size(Math.ceil(width * Screen.devicePixelRatio), Math.ceil(height * Screen.devicePixelRatio))
                        // One page is shown at a time, so there's no page on the
                        // left for it to land on: it goes as it passes the spine.
                        opacity: Math.max(0, Math.min(1, 1 - (win.turnOver - 0.5) / 0.22))
                        transform: Rotation {
                            origin.x: 0
                            origin.y: leaf.height / 2
                            distanceToPlane: 5 * win.turnLeaf
                            axis { x: 0; y: 1; z: 0 }
                            angle: -180 * win.turnOver
                        }

                        // The back of the page: the words through the paper.
                        Rectangle {
                            anchors.fill: parent
                            visible: leaf.back
                            color: theme.background
                            opacity: 0.9
                        }
                        // Standing up off the book, it catches less light
                        // toward its free edge.
                        Rectangle {
                            anchors.fill: parent
                            opacity: 0.45 * Math.sin(win.turnOver * Math.PI)
                            gradient: Gradient {
                                orientation: Gradient.Horizontal
                                GradientStop { position: 0; color: "transparent" }
                                GradientStop { position: 1; color: "black" }
                            }
                        }
                    }
                }

                // The pages after these, drawn ahead so turning to them is instant.
                Repeater {
                    model: backend.paged ? win.shownPages.map(page => page + win.shownPages.length)
                                                       .filter(page => page < backend.sectionCount) : []
                    delegate: Image {
                        required property int modelData
                        visible: false
                        asynchronous: true
                        source: "image://omaread/page/" + backend.bookId + "/" + modelData + win.tint
                        // The whole page, at the size the page shows it, as the page asks for it.
                        sourceSize: Qt.size(Math.round(spreadRow.pageHeight / win.crop(modelData).height * win.fullAspect(modelData)
                                                       * Screen.devicePixelRatio),
                                            Math.round(spreadRow.pageHeight / win.crop(modelData).height * Screen.devicePixelRatio))
                    }
                }

                Binding {
                    target: backend
                    property: "readingWidth"
                    value: prose.width
                }
                Binding {
                    target: backend
                    property: "readingSize"
                    value: win.readingSize
                }

                // The matches, each in the words around it, to choose from. The
                // current one is the one the text shows.
                // A card over the page, as wide as a comfortable line, the
                // words around each match set in the book's own typeface.
                Rectangle {
                    id: findResults
                    objectName: "findResults"
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: findBar.top
                    anchors.bottomMargin: 12
                    width: Math.min(parent.width - 32, Math.round(win.uiSize * 48))
                    height: Math.min(hitRows.contentHeight, hitRows.rowHeight * 4) + 12
                    visible: win.finding && backend.hitCount > 0 && !backend.searching
                    color: win.panel
                    border.color: win.edge
                    radius: theme.radius

                    ListView {
                        id: hitRows
                        objectName: "hitRows"
                        readonly property int rowHeight: Math.round(win.uiSize * 1.4 + win.uiSize * 1.1 * 1.35 * 2 + 18)
                        anchors.fill: parent
                        anchors.margins: 6
                        clip: true
                        model: backend.hitList
                        currentIndex: backend.hitIndex < count ? backend.hitIndex : -1
                        highlightMoveDuration: 0
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)

                        delegate: Rectangle {
                            id: hitRow
                            required property int index
                            required property var modelData
                            width: ListView.view.width
                            height: hitRows.rowHeight
                            radius: Math.min(4, theme.radius)
                            color: ListView.isCurrentItem ? theme.colors.selection : "transparent"
                            Accessible.role: Accessible.ListItem
                            Accessible.name: hitRow.modelData.context
                            Accessible.onPressAction: backend.chooseHit(hitRow.index)
                            function escaped(text) { return text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;") }

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 8
                                anchors.bottomMargin: 8
                                spacing: 2
                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    text: backend.paged ? qsTr("Page %1").arg(win.number(hitRow.modelData.section + 1)) : hitRow.modelData.chapter
                                    color: win.muted
                                    font.pixelSize: Math.round(win.uiSize * 6 / 7)
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    Layout.fillHeight: true
                                    visible: hitRow.modelData.context !== ""
                                    textFormat: Text.StyledText
                                    font.family: prose.font.family
                                    font.pixelSize: Math.round(win.uiSize * 1.1)
                                    lineHeight: 1.1
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 2
                                    verticalAlignment: Text.AlignTop
                                    text: {
                                        const c = hitRow.modelData.context, at = hitRow.modelData.at, n = hitRow.modelData.length
                                        return hitRow.escaped(c.slice(0, at)) + "<b><font color=\"" + theme.accent + "\">"
                                               + hitRow.escaped(c.slice(at, at + n)) + "</font></b>" + hitRow.escaped(c.slice(at + n))
                                    }
                                    elide: Text.ElideRight
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: backend.chooseHit(hitRow.index)
                            }
                        }
                    }
                }

                // Searching the book: Enter for the next match, Shift+Enter for
                // the one before, Escape to stop.
                Rectangle {
                    id: findBar
                    objectName: "findBar"
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: statusBar.top
                    height: findRow.implicitHeight + 16
                    visible: win.finding
                    color: win.panel

                    RowLayout {
                        id: findRow
                        anchors.fill: parent
                        anchors.leftMargin: 16
                        anchors.rightMargin: 16
                        spacing: 16

                        FindField {
                            id: findField
                            objectName: "findField"
                            // Put away, it can't be handed the keyboard by a
                            // dialog closing, to swallow the keys unseen.
                            enabled: win.finding
                            Layout.fillWidth: true
                            Layout.maximumWidth: 480
                            placeholder: qsTr("Find in the book")
                            // The words as the search takes them.
                            readonly property string words: text.trim().replace(/\s+/g, " ")
                            function submit(backwards) {
                                if (text.trim() === "")
                                    return
                                if (backend.query === words && !backend.searching)
                                    backwards ? backend.previousHit() : backend.nextHit()
                                else
                                    backend.find(text)
                            }
                            Keys.onReturnPressed: event => submit(event.modifiers & Qt.ShiftModifier)
                            Keys.onEnterPressed: event => submit(event.modifiers & Qt.ShiftModifier)
                            Keys.onEscapePressed: win.stopFinding()
                            // Up and Down move through the matches, as the list shows them.
                            Keys.onUpPressed: if (backend.hitCount > 0) backend.previousHit()
                            Keys.onDownPressed: if (backend.hitCount > 0) backend.nextHit()
                        }
                        Label {
                            objectName: "findStatus"
                            Layout.fillWidth: true
                            color: win.muted
                            font.family: win.mono
                            font.pixelSize: win.figureSize
                            elide: Text.ElideRight
                            text: backend.searching ? qsTr("Searching…")
                                // Words changed since the search: the count is the old words'.
                                : backend.query === "" || (findField.words !== "" && findField.words !== backend.query)
                                  ? qsTr("Enter to search")
                                : backend.hitCount === 0 ? qsTr("No matches")
                                : qsTr("%1 of %2").arg(win.number(backend.hitIndex + 1)).arg(win.number(backend.hitCount))
                        }
                    }
                }

                // The way back to the library, where a reader looks for it,
                // at the top of the page's start: in the running foot's type,
                // over the chapter's name, as far from the top as that is from
                // the bottom. Its arrow turns with a right-to-left language.
                Item {
                    id: backTo
                    visible: backend.open
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.leftMargin: statusBar.edge
                    anchors.rightMargin: statusBar.edge
                    height: statusBar.height
                    Label {
                        objectName: "backToLibrary"
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        horizontalAlignment: Text.AlignLeft
                        text: "‹ " + qsTr("Library")
                        color: backArea.containsMouse ? theme.foreground : win.muted
                        font: chapterLabel.font
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Back to the library")
                        Accessible.onPressAction: if (!win.busy) win.closeBook()
                        MouseArea {
                            id: backArea
                            // A little past the words, so it's easy to hit.
                            anchors.fill: parent
                            anchors.margins: -6
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: if (!win.busy) win.closeBook()
                            ToolTip.visible: containsMouse
                            ToolTip.delay: 600
                            ToolTip.text: qsTr("Back to the library  (Esc)")
                        }
                    }
                }
                // A mouse's back button goes back to the library, as it goes
                // back a page in a browser. It takes no other button, so the
                // page under it keeps every click and the pointer.
                MouseArea {
                    anchors.fill: parent
                    z: 10
                    enabled: backend.open
                    acceptedButtons: Qt.BackButton
                    onClicked: if (!win.busy) win.closeBook()
                }

                Item {
                    id: statusBar
                    // Out of the way of a panel over the bottom of the page.
                    visible: !settings.visible && !skim.visible
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    // Its corners sit about as far from the sides as its text is from the bottom.
                    readonly property int edge: Math.round((height - 12) / 2)
                    anchors.leftMargin: edge
                    anchors.rightMargin: edge
                    height: Math.round(win.uiSize * 2.3)

                    // As a printed book's running head: the chapter at the start
                    // of the line, where the reader is in it at the end, and
                    // nothing between. The title is the window's own.
                    Label {
                        id: chapterLabel
                        objectName: "chapter"
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.min(implicitWidth, Math.max(0, parent.width - whereLabel.implicitWidth - 32))
                        // Explicit, so mirroring moves it to the right in a
                        // right-to-left language.
                        horizontalAlignment: Text.AlignLeft
                        text: backend.chapterLabel
                        color: chapterArea.containsMouse ? theme.foreground : win.muted
                        font.family: win.mono
                        font.pixelSize: win.figureSize
                        elide: Text.ElideRight
                        // A click opens or closes the contents, as T does.
                        MouseArea {
                            id: chapterArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: contents.toggle()
                            ToolTip.visible: containsMouse
                            ToolTip.delay: 600
                            ToolTip.text: qsTr("Contents  (T)")
                        }
                    }
                    Label {
                        id: whereLabel
                        objectName: "where"
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.min(implicitWidth, parent.width * 0.6)
                        horizontalAlignment: Text.AlignRight
                        // A word that something happened takes its place for a
                        // moment, in the accent, as Omarchy's apps say it: in
                        // the window's own line, never over the text.
                        readonly property string place: win.whereText()
                        text: win.toast !== "" ? win.toast : place
                        color: win.toast !== "" ? theme.accent : whereArea.containsMouse ? theme.foreground : win.muted
                        font.family: win.mono
                        font.pixelSize: win.figureSize
                        elide: Text.ElideRight
                        // A click steps through what it shows, as P does.
                        MouseArea {
                            id: whereArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: win.nextProgress()
                        }
                    }
                }
            }
        }

        // Drop a file anywhere to read it.
        DropArea {
            anchors.fill: parent
            onDropped: drop => { if (drop.hasUrls) backend.openUrl(drop.urls[0]) }
        }

        BusyIndicator {
            anchors.centerIn: parent
            // Not over a book being opened: it loads as it flies.
            running: backend.loading && !opening.running
            visible: running
        }

        // What went wrong, in the window, until dismissed or something opens.
        Rectangle {
            objectName: "error"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 56
            width: Math.min(parent.width - 48, errorText.implicitWidth + 48)
            height: errorText.implicitHeight + 24
            visible: backend.error !== ""
            // A problem stays until dismissed, in a band tinted with the
            // theme's red, as Plain's and Folio's banners are.
            radius: Math.min(4, theme.radius)
            color: Qt.tint(theme.background, Qt.rgba(win.problemColor.r, win.problemColor.g, win.problemColor.b, 0.14))
            border.color: win.problemColor

            Label {
                id: errorText
                anchors.fill: parent
                anchors.margins: 12
                anchors.leftMargin: 24
                anchors.rightMargin: 24
                text: backend.error
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            MouseArea {
                anchors.fill: parent
                onClicked: backend.dismissError()
            }
        }

        BookOpening {
            id: opening
            objectName: "opening"
            onBackAsked: win.closeBook()
            anchors.fill: parent
            reader: readerPane
            column: backend.paged ? 0 : prose.width + 64
            footer: statusBar.visible ? statusBar.height : 0
            header: backTo.visible ? backTo.height : 0
        }

        // In the library, which has no footer, the same word sits where the
        // footer's would, at the end of the bottom line.
        // On the page's own color, as the shelves run down under it; with
        // Undo after it when what it says can be undone.
        Rectangle {
            objectName: "toast"
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.rightMargin: 24
            anchors.bottomMargin: Math.round(win.uiSize * 0.8) + (shelfFindBar.visible ? shelfFindBar.height : 0)
            visible: win.toast !== "" && !backend.open && backend.error === ""
            width: toastRow.implicitWidth
            height: toastRow.implicitHeight
            color: theme.background
            radius: Math.min(6, theme.radius)
            border.color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.12)
            Row {
                id: toastRow
                Label {
                    text: win.toast
                    color: win.undo ? theme.foreground : theme.accent
                    leftPadding: 12
                    rightPadding: 12
                    topPadding: 6
                    bottomPadding: 6
                }
                Label {
                    objectName: "toastUndo"
                    visible: win.undo !== null
                    text: qsTr("Undo")
                    color: theme.accent
                    font.weight: Font.DemiBold
                    rightPadding: 12
                    topPadding: 6
                    bottomPadding: 6
                    Accessible.role: Accessible.Button
                    Accessible.name: text
                    Accessible.onPressAction: win.undoLast()
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -4
                        cursorShape: Qt.PointingHandCursor
                        onClicked: win.undoLast()
                    }
                }
            }
        }
    }

    // What can be done with words chosen with the mouse, or a highlight
    // clicked: four colors, a note, copying, looking up, and taking a
    // highlight away. It sits just above the words.
    Popup {
        id: selectionBar
        objectName: "selectionBar"
        // There and gone at once, as in Plain and Folio.
        enter: Transition {}
        exit: Transition {}
        property int highlight: -1
        // Whether it opened on a highlight already kept, rather than on words
        // just chosen: fixed as it opens, so choosing a color or Note, which
        // keeps the highlight, doesn't reshape the bar as it fades.
        property bool editing: false
        onAboutToShow: {
            editing = highlight >= 0
            // A note shown for the pointer resting on its highlight gives way
            // to the bar, which opens over the same words.
            if (note.visible && note.peek)
                note.close()
        }
        property int start: 0
        property int end: 0
        // On a PDF's page, which page and the area marked; -1 in a book's text.
        property int page: -1
        property rect area: Qt.rect(0, 0, 0, 0)
        property real anchorX: 0
        property real anchorY: 0
        x: Math.round(Math.max(8, Math.min(win.width - width - 8, anchorX - width / 2)))
        // Where it goes when there is no room above: under the first line
        // chosen, or under the area marked on a PDF's page.
        property real anchorBelow: 0
        y: Math.round(anchorY - height - 10 < 8 ? Math.min(win.height - height - 8, anchorBelow) : anchorY - height - 10)
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 8
        background: Rectangle {
            color: win.panel
            border.color: win.edge
            radius: theme.radius
        }
        onClosed: if (!noteEditor.visible && page < 0) prose.deselect()

        contentItem: RowLayout {
            spacing: 6
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            // The window's keys stop at an open popup, and the words chosen
            // go with it when it closes: H is here too, for the words the
            // mouse just chose, in the color used last.
            Shortcut {
                sequence: "H"
                enabled: selectionBar.opened && !selectionBar.editing
                onActivated: {
                    win.highlightSelection(win.lastHighlightColor)
                    selectionBar.close()
                    win.say(qsTr("Highlighted"))
                }
            }
            Repeater {
                model: ["yellow", "green", "blue", "pink"]
                delegate: Rectangle {
                    id: swatch
                    required property string modelData
                    readonly property bool chosen: selectionBar.editing && selectionBar.highlight >= 0 && selectionBar.highlight < backend.highlights.length
                                                   && backend.highlights[selectionBar.highlight].color === modelData
                    implicitWidth: 26
                    implicitHeight: 26
                    radius: 13
                    color: win.highlightPaint[modelData]
                    Accessible.role: Accessible.Button
                    Accessible.name: win.colorName(modelData)
                    Accessible.checked: chosen
                    Accessible.onPressAction: { win.highlightSelection(swatch.modelData); selectionBar.close() }
                    border.width: chosen ? 3 : 1
                    border.color: chosen ? win.highlightInk(modelData) : Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.3)
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: { win.highlightSelection(swatch.modelData); selectionBar.close() }
                    }
                }
            }
            Rectangle { implicitWidth: 1; implicitHeight: 24; color: win.edge }
            Button {
                objectName: "noteButton"
                text: qsTr("Note")
                flat: true
                Material.roundedScale: theme.radius
                onClicked: {
                    const index = selectionBar.highlight >= 0 ? selectionBar.highlight : win.highlightSelection(win.lastHighlightColor)
                    selectionBar.close()
                    noteEditor.edit(index)
                }
            }
            Button {
                text: qsTr("Copy")
                flat: true
                Material.roundedScale: theme.radius
                onClicked: {
                    backend.copyText(win.selectedText())
                    win.say(qsTr("Copied"))
                    selectionBar.close()
                }
            }
            Button {
                text: qsTr("Look up")
                flat: true
                Material.roundedScale: theme.radius
                onClicked: win.lookUpSelection()
            }
            Button {
                visible: selectionBar.editing
                text: qsTr("Remove")
                flat: true
                Material.roundedScale: theme.radius
                onClicked: { backend.removeHighlight(selectionBar.highlight); selectionBar.close() }
            }
        }
    }

    NoteEditor { id: noteEditor }

    LookUp { id: lookup }

    ReadingSettings { id: settings }

    // A footnote or endnote, shown in a card at its number, so reading never
    // leaves the line: above the number, or below it near the top of the
    // page, pointing to it, a shade apart from the page. Resting the pointer
    // on the number peeks at it; a click, or Enter on a number chosen with
    // Tab, keeps it until Escape or a click elsewhere. Enter goes to the note
    // itself.
    Popup {
        id: note
        objectName: "note"
        // There and gone at once, as in Plain and Folio.
        enter: Transition {}
        exit: Transition {}
        property string html: ""
        property string link: ""
        // A highlight's own note, by its index, rather than the book's note.
        property int highlight: -1
        // Shown while the pointer rests on the number, rather than chosen.
        property bool peek: false
        // Anywhere on the card: its edges, or the note and link inside them,
        // which take the pointer from the edges' handler.
        readonly property bool hovered: noteHover.hovered || notePanelHover.hovered
        // Where the number is, in the window: its middle, top and bottom.
        property real anchorX: -1
        property real anchorTop: 0
        property real anchorBottom: 0
        readonly property bool anchored: anchorX >= 0
        readonly property bool below: anchored && anchorTop - height - 12 < 8
        function show(text, at, peeking) {
            html = text
            link = at
            highlight = -1
            peek = peeking === true
            anchorX = -1
            const found = win.linksOnScreen().filter(l => l.href === at)
            if (found.length > 0) {
                const first = prose.positionToRectangle(found[0].start)
                const last = prose.positionToRectangle(Math.max(found[0].start, found[0].end - 1))
                const top = prose.mapToItem(Overlay.overlay, first.x, first.y)
                const end = prose.mapToItem(Overlay.overlay, last.x + last.width, last.y + last.height)
                anchorX = (top.x + Math.max(end.x, top.x + 6)) / 2
                anchorTop = top.y
                anchorBottom = end.y
            }
            if (!visible)
                open()
            else if (!peek)
                keep()
        }
        // The note written on a highlight, at the mark where the highlight ends.
        function showHighlight(index, peeking) {
            const h = backend.highlights[index]
            if (!h || h.note === "")
                return
            html = h.note.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/\n/g, "<br>")
            link = ""
            highlight = index
            peek = peeking === true
            const r = win.highlightEnd(h)
            const top = prose.mapToItem(Overlay.overlay, r.x, r.y)
            anchorX = top.x + 3
            anchorTop = top.y
            anchorBottom = top.y + r.height
            if (!visible)
                open()
            else if (!peek)
                keep()
        }
        function go() {
            close()
            if (highlight >= 0)
                noteEditor.edit(highlight)
            else if (backend.followLink(link))
                win.hintBack()
        }
        // A click on a peeked number keeps it.
        function keep() { peek = false; notePanel.forceActiveFocus() }
        // As wide as the note's text, up to a comfortable line.
        width: Math.min(prose.width, Math.round(win.uiSize * 30), win.width - 32,
                        Math.max(Math.round(win.uiSize * 8), Math.ceil(noteMeasure.advanceWidth) + leftPadding + rightPadding + 4))
        TextMetrics {
            id: noteMeasure
            font: noteText.font
            text: note.html.replace(/<br\s*\/?>/g, " ").replace(/<[^>]*>/g, "").replace(/&nbsp;/g, " ")
                       .replace(/&lt;/g, "<").replace(/&gt;/g, ">").replace(/&amp;/g, "&").replace(/\s+/g, " ").trim()
        }
        x: anchored ? Math.round(Math.max(16, Math.min(win.width - width - 16, anchorX - width / 2)))
                    : Math.round((win.width - width) / 2)
        y: !anchored ? win.height - height - 8
           : below ? Math.round(anchorBottom + 12) : Math.round(anchorTop - height - 12)
        modal: false
        dim: false
        focus: !peek
        // Peeked at, it closes when the pointer leaves, and by Escape through
        // the window: a popup that closes itself on Escape keeps every key
        // from the window's shortcuts, and Space would not turn the page.
        closePolicy: peek ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 12
        background: Item {
            // On the theme's panel color, as every panel is.
            Rectangle {
                id: noteCard
                anchors.fill: parent
                color: win.panel
                border.color: win.edge
                radius: theme.radius
            }
            // The point toward the number, on the edge that faces it.
            Rectangle {
                visible: note.anchored
                width: 12
                height: 12
                rotation: 45
                color: noteCard.color
                border.color: noteCard.border.color
                x: Math.round(Math.max(12, Math.min(note.width - 24, note.anchorX - note.x - 6)))
                y: note.below ? -6 : note.height - 6
                z: -1
            }
            // Over the point's inner half, so only its outer edges show.
            Rectangle {
                visible: note.anchored
                width: 20
                height: 7
                color: noteCard.color
                x: Math.round(Math.max(12, Math.min(note.width - 24, note.anchorX - note.x - 6))) - 4
                y: note.below ? 0 : note.height - 7
            }
            HoverHandler { id: noteHover; onHoveredChanged: if (!note.hovered && note.peek) noteUnpeek.restart() }
        }
        onAboutToShow: { noteView.contentY = 0; if (!peek) notePanel.forceActiveFocus() }

        FocusScope {
            id: notePanel
            HoverHandler { id: notePanelHover; onHoveredChanged: if (!note.hovered && note.peek) noteUnpeek.restart() }
            implicitWidth: noteColumn.implicitWidth
            implicitHeight: noteColumn.implicitHeight
            anchors.fill: parent
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            Keys.onReturnPressed: note.go()
            Keys.onEnterPressed: note.go()
            Keys.onUpPressed: noteView.contentY = Math.max(0, noteView.contentY - 40)
            Keys.onDownPressed: noteView.contentY = Math.max(0, Math.min(noteView.contentHeight - noteView.height, noteView.contentY + 40))

            ColumnLayout {
                id: noteColumn
                anchors.left: parent.left
                anchors.right: parent.right
                spacing: 4

                Flickable {
                    id: noteView
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(noteText.height, Math.round(win.height * 0.4))
                    contentHeight: noteText.height
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}

                    TextEdit {
                        id: noteText
                        objectName: "noteText"
                        width: noteView.width
                        text: note.html
                        textFormat: TextEdit.RichText
                        readOnly: true
                        selectByMouse: true
                        activeFocusOnPress: false
                        wrapMode: TextEdit.Wrap
                        font.pixelSize: Math.round(win.readingSize * 0.82)
                        font.family: prose.font.family
                        color: theme.foreground
                        selectionColor: theme.accent
                        selectedTextColor: theme.accentForeground
                        onTextChanged: {
                            backend.loadImages(textDocument)
                            // Set closer than the page, as a note is.
                            backend.typeset(textDocument, 1.0, 0, false)
                        }
                        onLinkActivated: link => { note.close(); win.openLink(link) }
                        HoverHandler {
                            cursorShape: noteText.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor
                        }
                    }
                }
                // A quiet link to the note itself, in the corner.
                Label {
                    objectName: "goToNote"
                    Layout.alignment: Qt.AlignRight
                    text: note.highlight >= 0 ? qsTr("Edit") : qsTr("Go to note")
                    color: goToNoteArea.containsMouse ? theme.foreground : theme.accent
                    font.pixelSize: Math.round(win.uiSize * 6 / 7)
                    font.underline: goToNoteArea.containsMouse
                    MouseArea {
                        id: goToNoteArea
                        anchors.fill: parent
                        anchors.margins: -4
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: note.go()
                    }
                }
            }
        }
    }

    // The contents, in a dialog over the page like the rest of the family's,
    // set as the book's own contents page: in its type, with leaders to the
    // page numbers. T, or the chapter's name in the footer, opens it on the
    // chapter being read. Up and Down choose, Enter goes there, and Escape, T
    // or a click outside puts it away. A part the reader isn't in is folded
    // to one line with its count of chapters, so a long book opens on a page
    // of it, not hundreds of lines: Enter, a click or Right opens it out, and
    // Left folds the part the chosen line is in.
    Popup {
        id: contents
        objectName: "contents"
        function toggle() { visible ? close() : open() }
        anchors.centerIn: Overlay.overlay
        width: Math.min(Math.round(win.uiSize * 33), win.width - 48)
        height: Math.min(implicitHeight, Math.round(win.height * 0.8))
        modal: true
        focus: true
        // No title: the list is plainly the contents, and says so to a screen reader.
        topPadding: 18
        bottomPadding: 12
        leftPadding: 14
        rightPadding: 18
        Overlay.modal: win.dimmer
        background: DialogBackground {}
        enter: Transition {}
        exit: Transition {}

        readonly property var toc: backend.toc
        // The part each entry is in. Kept apart from the entries, which are
        // told again once the chapters' opening words are found: that
        // changes what the lines say, not which there are, and the list
        // keeps its place.
        property var parents: []
        function takeParents() {
            const parents = toc.map(entry => entry.parent)
            if (JSON.stringify(parents) !== JSON.stringify(contents.parents))
                contents.parents = parents
        }
        onTocChanged: takeParents()
        Component.onCompleted: takeParents()
        // The entries opened out, by their place in the contents.
        property var unfolded: ({})
        // The entries shown, in order: each heading whose part is open, and
        // what is under it if it is open too.
        readonly property var rows: {
            const rows = []
            const shown = []
            for (let i = 0; i < parents.length; i++) {
                const parent = parents[i]
                shown[i] = parent < 0 || (shown[parent] && unfolded[parent] === true)
                if (shown[i])
                    rows.push(i)
            }
            return rows
        }
        readonly property string typeface: prose.font.family
        readonly property int size: Math.round(win.uiSize * 1.05)
        // The chapters' numbers stand in a column as wide as the widest of
        // them, and a little room after: XXXVIII wants more than I.
        FontMetrics {
            id: numerals
            font.family: contents.typeface
            font.pixelSize: Math.round(contents.size * 0.95)
        }
        readonly property real numberWidth: {
            let widest = numerals.advanceWidth("XX")
            for (const entry of toc)
                if (entry.opening)
                    widest = Math.max(widest, numerals.advanceWidth(entry.number))
            return Math.ceil(widest + size * 0.8)
        }

        // Opened out are the parts the chapter being read is in, and only
        // they: each time, as a book's contents page would show it. A part
        // holding most of the book is the book itself, under its title, and
        // is always open.
        function unfoldAround(entry) {
            const open = {}
            for (let i = 0; i < toc.length; i++)
                if (toc[i].chapters * 2 > toc.length)
                    open[i] = true
            for (let at = entry; at >= 0; at = toc[at].parent)
                open[at] = true
            unfolded = open
        }
        function rowOf(entry) {
            for (let at = entry; at >= 0; at = toc[at].parent) {
                const row = rows.indexOf(at)
                if (row >= 0)
                    return row
            }
            return 0
        }
        // The list is made anew, and would go back to its top: it keeps its
        // place, since what is above the part is as it was, and the part
        // stays in sight.
        function setFolded(entry, folded) {
            const open = Object.assign({}, unfolded)
            if (folded)
                delete open[entry]
            else
                open[entry] = true
            const kept = chapters.contentY
            unfolded = open
            chapters.currentIndex = rowOf(entry)
            chapters.contentY = kept
            chapters.positionViewAtIndex(chapters.currentIndex, ListView.Contain)
        }
        // The chapter being read and the parts it is in: a part folded over
        // it is marked as the chapter would be.
        readonly property var readingIn: {
            const path = []
            for (let at = backend.tocIndex; at >= 0 && at < parents.length; at = parents[at])
                path.push(at)
            return path
        }
        function foldable(entry) { return entry >= 0 && toc[entry].chapters > 0 }
        function isFolded(entry) { return foldable(entry) && unfolded[entry] !== true }

        onAboutToShow: {
            unfoldAround(backend.tocIndex)
            chapters.currentIndex = rowOf(Math.max(0, backend.tocIndex))
            chapters.positionViewAtIndex(chapters.currentIndex, ListView.Center)
            chapters.forceActiveFocus()
        }
        onClosed: win.giveKeysBack()

        // A folded part opens; anything else is gone to.
        function choose(row) {
            const entry = rows[row]
            if (entry === undefined)
                return
            if (isFolded(entry)) {
                setFolded(entry, false)
                return
            }
            close()
            backend.goToEntry(entry)
            win.hintBack()
            Qt.callLater(win.restore)
        }
        // Right opens the chosen part; Left folds the part it is, or is in.
        function fold(row, folded) {
            const entry = rows[row]
            if (entry === undefined)
                return
            if (!folded) {
                if (isFolded(entry))
                    setFolded(entry, false)
                return
            }
            const part = foldable(entry) && !isFolded(entry) ? entry : toc[entry].parent
            if (part >= 0)
                setFolded(part, true)
        }
        // The page an entry begins on: its own, where a file holds several
        // chapters, not the file's first.
        function pageOf(index) {
            if (backend.paged)
                return win.number(backend.pageOfEntry(index))
            return backend.pageCount > 0 ? win.number(backend.pageOfEntry(index)) : ""
        }
        readonly property string here: !backend.open ? ""
            : backend.paged ? qsTr("Page %1 of %2").arg(win.number(backend.section + 1)).arg(win.number(backend.sectionCount))
            : backend.pageCount > 0 ? qsTr("Page %1 of %2").arg(win.number(backend.pageAt(backend.section, view.contentY))).arg(win.number(backend.pageCount))
            : ""

        ColumnLayout {
            anchors.fill: parent
            spacing: 10
            Keys.onEscapePressed: contents.close()
            // A modal dialog keeps the window's shortcuts from the keys, so
            // the one that opened it is here again to put it away.
            Shortcut { sequence: "T"; enabled: contents.opened; onActivated: contents.close() }
            // A popup doesn't inherit the window's mirroring.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                Layout.leftMargin: 4
                visible: chapters.count === 0
                text: qsTr("This book has no table of contents. Use [ and ] to move between sections.")
                color: win.muted
                wrapMode: Text.Wrap
            }
            ListView {
                id: chapters
                objectName: "chapters"
                Accessible.name: qsTr("Contents")
                Layout.fillWidth: true
                Layout.fillHeight: true
                implicitHeight: contentHeight
                visible: count > 0
                clip: true
                model: contents.rows
                highlightMoveDuration: 0
                boundsBehavior: Flickable.StopAtBounds
                // Its height comes only after the dialog shows, at first all
                // of its lines' and then the dialog's: placed before, the
                // chapter would end up out of sight.
                onHeightChanged: if (contents.visible) positionViewAtIndex(currentIndex, ListView.Center)
                Keys.onReturnPressed: contents.choose(currentIndex)
                Keys.onEnterPressed: contents.choose(currentIndex)
                Keys.onRightPressed: contents.fold(currentIndex, win.rightToLeft)
                Keys.onLeftPressed: contents.fold(currentIndex, !win.rightToLeft)
                Keys.onPressed: event => event.accepted = win.moveList(chapters, event)

                // A part open is a quiet heading over its chapters, centred,
                // in spaced small capitals, or in italics under another; a
                // part folded, a chapter, or a page before the book proper, a
                // line with leaders to its page. A chapter named only by its
                // number shows what it begins with. What has been read is
                // quieter, and the chapter being read is in the accent's color.
                delegate: Item {
                    id: line
                    required property int index
                    required property int modelData
                    readonly property var entry: contents.toc[modelData] || ({})
                    readonly property bool folded: contents.isFolded(modelData)
                    readonly property bool heading: contents.foldable(modelData) && !folded
                    readonly property bool inner: heading && entry.parent >= 0 && contents.toc[entry.parent].chapters > 0
                                                  && contents.rows.indexOf(entry.parent) >= 0
                    readonly property bool reading: modelData === backend.tocIndex
                                                    || (folded && contents.readingIn.indexOf(modelData) >= 0)
                    readonly property bool read: modelData < backend.tocIndex && !heading && !reading
                    readonly property string page: heading ? "" : contents.pageOf(modelData)
                    readonly property color ink: reading ? theme.accent
                                                 : read || entry.front ? win.muted : theme.foreground
                    width: ListView.view.width
                    height: Math.round(contents.size * (heading ? (inner || index === 0 ? 2.1 : 2.9) : 1.95))
                    Accessible.role: Accessible.ListItem
                    Accessible.name: (entry.title || "")
                                     + (entry.opening ? ": " + entry.opening : "")
                                     + (folded ? ", " + qsTr("%Ln chapters", "", entry.chapters) : "")
                                     + (page ? ", " + qsTr("page %1").arg(page) : "")
                    Accessible.onPressAction: contents.choose(line.index)

                    Rectangle {
                        anchors.fill: parent
                        anchors.topMargin: line.heading && !line.inner && line.index > 0 ? Math.round(contents.size * 0.8) : 0
                        anchors.leftMargin: -6
                        anchors.rightMargin: -6
                        radius: Math.min(4, theme.radius)
                        color: (line.ListView.isCurrentItem && chapters.activeFocus) || pointer.hovered
                               ? Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.07) : "transparent"
                    }
                    // An open part's heading.
                    Label {
                        visible: line.heading
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: Math.round(contents.size * 0.35)
                        horizontalAlignment: Text.AlignHCenter
                        text: line.entry.title || ""
                        font.family: contents.typeface
                        font.pixelSize: line.inner ? contents.size : Math.round(contents.size * 0.95)
                        font.capitalization: line.inner ? Font.MixedCase : Font.SmallCaps
                        font.letterSpacing: line.inner ? 0 : 1.2
                        font.italic: line.inner
                        color: line.reading ? theme.accent : win.muted
                        elide: Text.ElideRight
                    }
                    RowLayout {
                        visible: !line.heading
                        anchors.fill: parent
                        spacing: 6
                        // A chapter's number, in a column of its own, before
                        // what it begins with.
                        Label {
                            visible: line.entry.opening !== undefined && line.entry.opening !== ""
                            Layout.preferredWidth: contents.numberWidth
                            Layout.alignment: Qt.AlignBaseline
                            horizontalAlignment: Text.AlignLeft
                            text: line.entry.number || ""
                            font.family: contents.typeface
                            font.pixelSize: Math.round(contents.size * 0.95)
                            font.capitalization: Font.SmallCaps
                            color: line.ink
                        }
                        Label {
                            id: name
                            // Its own width, rounded up, or a name that fits is cut.
                            Layout.maximumWidth: Math.ceil(implicitWidth) + 2
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignBaseline
                            horizontalAlignment: Text.AlignLeft
                            readonly property bool opening: line.entry.opening !== undefined && line.entry.opening !== ""
                            text: opening ? line.entry.opening : (line.entry.title || "")
                            font.family: contents.typeface
                            font.pixelSize: contents.size
                            font.italic: opening || line.entry.front === true
                            font.weight: line.reading ? Font.DemiBold : Font.Normal
                            color: line.ink
                            // Read, it steps back further than the page numbers.
                            opacity: line.read && !line.reading ? 0.7 : 1
                            elide: Text.ElideRight
                        }
                        Label {
                            visible: line.folded
                            Layout.alignment: Qt.AlignBaseline
                            text: "· " + qsTr("%Ln chapters", "", line.entry.chapters || 0)
                            font.family: contents.typeface
                            font.pixelSize: Math.round(contents.size * 0.85)
                            color: win.muted
                        }
                        // Leaders, dotted, to the page.
                        Item {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 12
                            Layout.preferredHeight: 1
                            Layout.alignment: Qt.AlignBaseline
                            Layout.topMargin: Math.round(contents.size * 0.15)
                            Row {
                                visible: line.page !== ""
                                anchors.right: parent.right
                                layoutDirection: Qt.RightToLeft
                                spacing: 3
                                clip: true
                                width: parent.width
                                Repeater {
                                    model: Math.floor(parent.width / 4)
                                    Rectangle {
                                        width: 1
                                        height: 1
                                        color: win.muted
                                        opacity: 0.6
                                    }
                                }
                            }
                        }
                        Label {
                            visible: line.page !== ""
                            Layout.alignment: Qt.AlignBaseline
                            text: line.page
                            font.family: contents.typeface
                            font.pixelSize: Math.round(contents.size * 0.92)
                            font.features: { "onum": 1 }
                            color: line.reading ? theme.accent : win.muted
                        }
                        Label {
                            visible: line.folded
                            Layout.alignment: Qt.AlignBaseline
                            text: win.rightToLeft ? "‹" : "›"
                            font.family: contents.typeface
                            font.pixelSize: Math.round(contents.size * 0.95)
                            color: win.muted
                        }
                    }
                    HoverHandler {
                        id: pointer
                        cursorShape: Qt.PointingHandCursor
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            chapters.currentIndex = line.index
                            contents.choose(line.index)
                        }
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                visible: chapters.count > 0 && contents.here !== ""
                horizontalAlignment: Text.AlignHCenter
                text: contents.here
                font.family: contents.typeface
                font.pixelSize: Math.round(contents.size * 0.85)
                font.features: { "onum": 1 }
                color: win.muted
            }
            Item {
                Layout.fillHeight: true
                visible: !chapters.visible
            }
        }
    }

    Popup {
        id: notebook
        // As narrow as it may go: its filters on one line.
        readonly property real filtersWidth: {
            let w = leftPadding + rightPadding + 6 * (markChips.count - 1)
            for (let i = 0; i < markChips.count; i++) {
                const chip = markChips.itemAt(i)
                if (chip)
                    w += chip.implicitWidth
            }
            return Math.ceil(w)
        }
        objectName: "notebook"
        // Which marks it lists: "all", "highlights", "notes" or "bookmarks".
        property string filter: "all"
        readonly property var filters: ["all", "highlights", "notes", "bookmarks"]
        function nextFilter() { filter = filters[(filters.indexOf(filter) + 1) % filters.length] }
        readonly property var marks: backend.notebook.filter(m =>
            filter === "all" || (filter === "bookmarks" ? m.kind === "bookmark"
                                : filter === "notes" ? m.kind === "highlight" && m.note !== ""
                                : m.kind === "highlight"))
        function toggle() { visible ? close() : open() }
        anchors.centerIn: Overlay.overlay
        // Wider than the contents, for the words of a highlight and its
        // note; as tall as what it lists, up to most of the window. It grows
        // while open but never shrinks, so a filter listing less doesn't move it.
        width: Math.max(filtersWidth, Math.min(Math.round(win.uiSize * 30), win.width - 48))
        property real tallest: 0
        height: Math.min(Math.max(tallest, implicitHeight), Math.round(win.uiSize * 34), Math.round(win.height * 0.75))
        onImplicitHeightChanged: if (visible) tallest = Math.max(tallest, implicitHeight)
        modal: true
        focus: true
        padding: 12
        Overlay.modal: win.dimmer
        background: DialogBackground {}
        enter: Transition {}
        exit: Transition {}
        onAboutToShow: {
            tallest = implicitHeight
            noteList.currentIndex = 0
            noteList.forceActiveFocus()
        }
        onFilterChanged: noteList.currentIndex = 0
        onClosed: win.giveKeysBack()

        // A row: a bookmark or a highlight, gone to as the dialog closes.
        function choose(row) {
            const mark = marks[row]
            if (!mark)
                return
            close()
            if (mark.kind === "bookmark") {
                backend.goToBookmark(mark.index)
                Qt.callLater(win.restore)
            } else {
                backend.goToHighlight(mark.index)
            }
            win.hintBack()
        }
        function remove(row) {
            const mark = marks[row]
            if (!mark)
                return
            if (mark.kind === "bookmark")
                backend.removeBookmark(mark.index)
            else
                backend.removeHighlight(mark.index)
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 12
            Keys.onEscapePressed: notebook.close()
            Shortcut { sequence: "Ctrl+N"; enabled: notebook.opened; onActivated: notebook.close() }
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            // Which marks to list, as the library's filters are chosen.
            Flow {
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    id: markChips
                    model: [{ key: "all", label: qsTr("All") }, { key: "highlights", label: qsTr("Highlights") },
                            { key: "notes", label: qsTr("Notes") }, { key: "bookmarks", label: qsTr("Bookmarks") }]
                    delegate: Rectangle {
                        id: markChip
                        required property var modelData
                        readonly property bool chosen: notebook.filter === modelData.key
                        implicitWidth: markChipLabel.implicitWidth + 14
                        implicitHeight: Math.round(win.uiSize * 1.9)
                        // Plain words, the chosen one in the accent: on the
                        // bare page a filled button would be the loudest thing.
                        color: "transparent"
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: modelData.label
                        Accessible.checked: chosen
                        Accessible.onPressAction: notebook.filter = modelData.key
                        Label {
                            id: markChipLabel
                            anchors.centerIn: parent
                            text: markChip.modelData.label
                            font.pixelSize: Math.round(win.uiSize * 6 / 7)
                            font.weight: markChip.chosen ? Font.DemiBold : Font.Normal
                            color: markChip.chosen ? theme.accent : chipPointer.hovered ? theme.foreground : win.muted
                        }
                        HoverHandler { id: chipPointer }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: notebook.filter = markChip.modelData.key
                        }
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                visible: noteList.count === 0
                text: backend.notebook.length === 0
                      ? qsTr("No bookmarks or highlights yet. B marks the page; select words with the mouse to highlight them or write a note.")
                      : qsTr("Nothing of this kind yet.")
                color: win.muted
                wrapMode: Text.Wrap
            }
            ListView {
                id: noteList
                objectName: "notebookList"
                Accessible.name: qsTr("Notebook")
                Layout.fillWidth: true
                Layout.fillHeight: true
                implicitHeight: contentHeight
                visible: count > 0
                clip: true
                spacing: 4
                model: notebook.marks
                highlightMoveDuration: 0
                ScrollBar.vertical: ScrollBar {}
                Keys.onReturnPressed: if (currentIndex >= 0) notebook.choose(currentIndex)
                Keys.onEnterPressed: if (currentIndex >= 0) notebook.choose(currentIndex)
                Keys.onDeletePressed: if (currentIndex >= 0) notebook.remove(currentIndex)
                Keys.onTabPressed: notebook.nextFilter()
                Keys.onPressed: event => {
                    if (win.moveList(noteList, event)) {
                        event.accepted = true
                    } else if (event.key === Qt.Key_C && !(event.modifiers & Qt.ControlModifier)) {
                        backend.copyNotes()
                        win.say(qsTr("Copied as Markdown"))
                        event.accepted = true
                    }
                }

                delegate: Rectangle {
                    id: noteRow
                    required property int index
                    required property var modelData
                    readonly property bool bookmark: modelData.kind === "bookmark"
                    width: ListView.view.width
                    height: highlightColumn.implicitHeight + 16
                    radius: Math.min(4, theme.radius)
                    color: (ListView.isCurrentItem && noteList.activeFocus) || notePointer.hovered
                           ? Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.07) : "transparent"
                    Accessible.role: Accessible.ListItem
                    Accessible.name: (noteRow.bookmark ? qsTr("Bookmark: %1").arg(noteRow.modelData.text) : noteRow.modelData.text)
                                     + (noteRow.modelData.note ? ". " + qsTr("Note: %1").arg(noteRow.modelData.note) : "")
                    Accessible.onPressAction: notebook.choose(noteRow.index)

                    // A highlight's color down its side; a bookmark's ribbon.
                    Rectangle {
                        visible: !noteRow.bookmark
                        anchors.left: parent.left
                        anchors.leftMargin: 8
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.margins: 8
                        width: 3
                        color: win.highlightInk(noteRow.modelData.color)
                    }
                    Canvas {
                        visible: noteRow.bookmark
                        anchors.left: parent.left
                        anchors.leftMargin: 6
                        anchors.top: parent.top
                        anchors.topMargin: 9
                        width: 8
                        height: 13
                        onPaint: {
                            const g = getContext("2d")
                            g.reset()
                            g.fillStyle = theme.accent
                            g.beginPath()
                            g.moveTo(0, 0)
                            g.lineTo(width, 0)
                            g.lineTo(width, height)
                            g.lineTo(width / 2, height - 3)
                            g.lineTo(0, height)
                            g.closePath()
                            g.fill()
                        }
                    }
                    ColumnLayout {
                        id: highlightColumn
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: 22
                        anchors.rightMargin: 12
                        spacing: 3
                        Label {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignLeft
                            text: noteRow.modelData.chapter
                            color: win.muted
                            font.pixelSize: Math.round(win.uiSize * 6 / 7)
                            elide: Text.ElideRight
                            // A PDF's bookmark is its page's name already.
                            visible: text !== "" && text !== noteRow.modelData.text
                        }
                        Label {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignLeft
                            text: noteRow.modelData.text
                            visible: text !== ""
                            font.family: prose.font.family
                            // A bookmark's page begins with these words; a highlight is them.
                            color: noteRow.bookmark ? win.muted : theme.foreground
                            wrapMode: Text.Wrap
                            maximumLineCount: noteRow.bookmark ? 2 : 3
                            elide: Text.ElideRight
                        }
                        Label {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignLeft
                            visible: noteRow.modelData.note !== ""
                            text: noteRow.modelData.note
                            color: win.muted
                            font.italic: true
                            wrapMode: Text.Wrap
                            maximumLineCount: 4
                            elide: Text.ElideRight
                        }
                    }
                    HoverHandler {
                        id: notePointer
                        cursorShape: Qt.PointingHandCursor
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: notebook.choose(noteRow.index)
                    }
                }
            }
            Item {
                Layout.fillHeight: true
                visible: !noteList.visible
            }
        }
    }

    SkimPanel { id: skim }

    ForgetDialog { id: forgetDialog }

    PasswordDialog { id: passwordDialog }


    ShortcutsOverlay { id: help }

    // A theme switch fades from the old colors: a picture of the window just
    // before the switch, laid over everything and faded out (see ThemeFade).
    property string themeSnapshot: ""
    onThemeSnapshotChanged: {
        themeFade.source = themeSnapshot
        themeFade.opacity = 1
        themeFadeOut.restart()
    }
    Image {
        id: themeFade
        objectName: "themeFade"
        // Over the window's content, not in the overlay with the popups,
        // which Qt hides while no popup is open.
        parent: win.contentItem.parent
        anchors.fill: parent
        z: 2000000
        visible: opacity > 0 && source != ""
        opacity: 0
        cache: false
        smooth: true
    }
    NumberAnimation {
        id: themeFadeOut
        target: themeFade
        property: "opacity"
        from: 1
        to: 0
        duration: 400
        easing.type: Easing.InOutQuad
        onFinished: themeFade.source = ""
    }
}
