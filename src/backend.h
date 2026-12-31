#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QObject>

#include <optional>
#include <QRectF>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QVariantList>

#include <atomic>
#include <memory>
#include <variant>

#include "book.h"
#include "calibre.h"
#include "layout.h"
#include "pageprovider.h"

class FilePicker;
class QQuickTextDocument;

// The reader's state: the library of books read before and where each was
// left, the open book, the place in it, and a search through it. The window
// only lays it out.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList library READ library NOTIFY libraryChanged)
    // The books of the calibre library, as the library lists its own, with
    // how far any opened from it has been read; and the library's folder,
    // empty when none is known.
    Q_PROPERTY(QVariantList calibreBooks READ calibreBooks NOTIFY calibreChanged)
    Q_PROPERTY(QString calibreFolder READ calibreFolder NOTIFY calibreChanged)
    Q_PROPERTY(bool calibreLoading READ calibreLoading NOTIFY calibreChanged)
    Q_PROPERTY(bool calibreFailed READ calibreFailed NOTIFY calibreChanged)
    // How they are shown: as a "grid" of covers or a "list". A bookcase draws
    // every spine it holds, too many for a library of thousands.
    // Whether one was chosen by hand, and whether calibre's books have ever
    // been shown.
    Q_PROPERTY(bool calibreChosen READ calibreChosen NOTIFY calibreChanged)
    Q_PROPERTY(bool calibreUsed READ calibreUsed NOTIFY settingsChanged)
    Q_PROPERTY(QString calibreView READ calibreView WRITE setCalibreView NOTIFY settingsChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    // Decided once at startup, independent of the dismissible warning.
    Q_PROPERTY(bool canSave READ canSave CONSTANT)
    // The file name of a PDF that needs a password, while the window asks for one.
    Q_PROPERTY(QString passwordFor READ passwordFor NOTIFY passwordChanged)
    Q_PROPERTY(bool passwordWrong READ passwordWrong NOTIFY passwordChanged)

    Q_PROPERTY(bool open READ isOpen NOTIFY bookChanged)
    Q_PROPERTY(int bookId READ bookId NOTIFY bookChanged)
    Q_PROPERTY(QString title READ title NOTIFY bookChanged)
    // The open book's file, as the library knows it.
    Q_PROPERTY(QString path READ path NOTIFY bookChanged)
    Q_PROPERTY(QString author READ author NOTIFY bookChanged)
    Q_PROPERTY(QString kind READ kind NOTIFY bookChanged)
    Q_PROPERTY(bool paged READ paged NOTIFY bookChanged)
    Q_PROPERTY(int sectionCount READ sectionCount NOTIFY bookChanged)
    Q_PROPERTY(QVariantList toc READ toc NOTIFY tocChanged)
    Q_PROPERTY(QVariantList aspects READ aspects NOTIFY bookChanged)
    Q_PROPERTY(int textFormat READ textFormat NOTIFY bookChanged)
    Q_PROPERTY(QUrl baseUrl READ baseUrl NOTIFY bookChanged)

    Q_PROPERTY(int section READ section NOTIFY sectionChanged)
    Q_PROPERTY(bool inLastReadingSection READ inLastReadingSection NOTIFY sectionChanged)
    Q_PROPERTY(int tocIndex READ tocIndex NOTIFY chapterChanged)
    Q_PROPERTY(QString text READ text NOTIFY textChanged)
    // The links on the pages shown, each {page, x, y, width, height, target, url}
    // with the area as fractions of its page.
    Q_PROPERTY(QVariantList links READ links NOTIFY sectionChanged)
    // How far down the section the reader is, from 0 to 1.
    Q_PROPERTY(double position READ position WRITE setPosition NOTIFY positionChanged)
    Q_PROPERTY(double progress READ progress NOTIFY positionChanged)
    // Where in a flowing section's text to bring into view, as a count of
    // characters, after following a link to a place inside it; -1 for none.
    Q_PROPERTY(int target READ target NOTIFY targetChanged)

    Q_PROPERTY(QString query READ query NOTIFY searchChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY searchChanged)
    Q_PROPERTY(int hitCount READ hitCount NOTIFY searchChanged)
    Q_PROPERTY(int hitIndex READ hitIndex NOTIFY hitChanged)
    Q_PROPERTY(int hitSection READ hitSection NOTIFY hitChanged)
    Q_PROPERTY(int hitOccurrence READ hitOccurrence NOTIFY hitChanged)
    // Where the current match starts in its section's text, or -1.
    Q_PROPERTY(int hitOffset READ hitOffset NOTIFY hitChanged)
    // The first matches, each {section, chapter, context, at, length}, for a
    // list to choose from.
    Q_PROPERTY(QVariantList hitList READ hitList NOTIFY searchChanged)
    // The matches on the pages shown, each {page, x, y, width, height, current}.
    Q_PROPERTY(QVariantList pageHits READ pageHits NOTIFY hitChanged)

    // The width the text is laid out in, so an EPUB's images fit inside it.
    Q_PROPERTY(int readingWidth READ readingWidth WRITE setReadingWidth NOTIFY readingWidthChanged)
    // The reading text's size in pixels, which a book's own spacing is measured in.
    Q_PROPERTY(int readingSize READ readingSize WRITE setReadingSize NOTIFY readingWidthChanged)
    // The reading text's size as a multiple of the desktop's text size.
    Q_PROPERTY(double textScale READ textScale WRITE setTextScale NOTIFY settingsChanged)
    // Pages in the theme's colors: kept for PDFs and for comics apart, and
    // here for the kind of book open.
    Q_PROPERTY(bool tintPages READ tintPages WRITE setTintPages NOTIFY tintChanged)
    // Two pages side by side, as a printed book or comic opens.
    Q_PROPERTY(bool spread READ spread WRITE setSpread NOTIFY settingsChanged)
    // A flowing book open at two pages. Apart from the one above, so comics
    // read in twos don't open every novel that way.
    Q_PROPERTY(bool facingPages READ facingPages WRITE setFacingPages NOTIFY settingsChanged)
    Q_PROPERTY(bool panelView READ panelView WRITE setPanelView NOTIFY sectionChanged)
    Q_PROPERTY(int step READ step NOTIFY sectionChanged)
    Q_PROPERTY(int stepBack READ stepBack NOTIFY sectionChanged)
    // How a page turns: one of transitions, "slide" by default.
    Q_PROPERTY(QString transition READ transition WRITE setTransition NOTIFY settingsChanged)
    Q_PROPERTY(QStringList transitions READ transitions CONSTANT)
    // Where the reader is, as the book names it: the part and the chapter,
    // "Part II · V", leaving out an entry that only repeats the book's title.
    Q_PROPERTY(QString chapterLabel READ chapterLabel NOTIFY chapterChanged)
    // The first character on the page being read, counted into the section's
    // text: which chapter that is, in a file that holds several.
    Q_PROPERTY(int character READ character WRITE setCharacter NOTIFY characterChanged)
    // The last character on that page: a chapter that begins partway down
    // it is the one the page is named for, as the contents give its page.
    Q_PROPERTY(int characterEnd READ characterEnd WRITE setCharacterEnd NOTIFY characterChanged)
    // Minutes left at the reader's pace, in this section and in the whole
    // book's text; -1 when the book has no words to count, as a PDF or comic.
    // The book's pages at the window's size and the reading settings, as Space
    // turns them; 0 while they are being counted, and for a PDF or comic.
    Q_PROPERTY(int pageCount READ pageCount NOTIFY pagesChanged)
    // While the pages are being counted again; the last count stays shown.
    Q_PROPERTY(bool countingPages READ countingPages NOTIFY pagesChanged)
    // Whether the open book is read from right to left, as manga are: pages
    // side by side start on the right, and the arrows turn the other way.
    Q_PROPERTY(bool rightToLeft READ rightToLeft WRITE setRightToLeft NOTIFY bookChanged)
    // Counts up whenever a page's panels have been found, for bindings to ask again.
    Q_PROPERTY(int panelsFound READ panelsFound NOTIFY panelsChanged)
    // Whether a PDF's or comic's white margins are trimmed, for every book.
    Q_PROPERTY(bool trimMargins READ trimMargins WRITE setTrimMargins NOTIFY settingsChanged)
    // The open book's bookmarks, in reading order, each {section, position,
    // text, chapter}: the place, the first words there, and its chapter.
    Q_PROPERTY(QVariantList bookmarks READ bookmarks NOTIFY bookmarksChanged)
    // The open book's highlights, in reading order, each {section, start, end,
    // text, note, color, chapter}.
    Q_PROPERTY(QVariantList highlights READ highlights NOTIFY highlightsChanged)
    // The bookmarks and highlights together, in reading order, each with its
    // kind ("bookmark" or "highlight") and its index in its own list.
    Q_PROPERTY(QVariantList notebook READ notebook NOTIFY notebookChanged)
    Q_PROPERTY(bool canUndoRemoval READ canUndoRemoval NOTIFY notebookChanged)
    // Time spent reading, today and these last seven days, in minutes, and
    // the books finished this year: {today, week, finishedThisYear}.
    Q_PROPERTY(QVariantMap readingStats READ readingStats NOTIFY statsChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY historyChanged)
    Q_PROPERTY(bool canGoForward READ canGoForward NOTIFY historyChanged)
    Q_PROPERTY(int minutesLeftInChapter READ minutesLeftInChapter NOTIFY positionChanged)
    Q_PROPERTY(int minutesLeftInBook READ minutesLeftInBook NOTIFY positionChanged)
    // The reader's pace, learned from how long a screen takes to read.
    Q_PROPERTY(double wordsPerMinute READ wordsPerMinute NOTIFY positionChanged)
    // What the footer's right side shows: "chapter" or "book" time left,
    // "page", "percent", or "none". P steps through them.
    Q_PROPERTY(QString progressShows READ progressShows WRITE setProgressShows NOTIFY settingsChanged)
    // How the library shows its books: on a "shelf" by their spines (a new
    // library opens on it), with their covers to the room ("display"), as a
    // "grid" of covers, or as a "list"; in
    // "recent", "title", "author" or "progress" order; and "all", "reading",
    // "unread" or "finished" ones.
    Q_PROPERTY(QString libraryView READ libraryView WRITE setLibraryView NOTIFY settingsChanged)
    Q_PROPERTY(QString librarySort READ librarySort WRITE setLibrarySort NOTIFY settingsChanged)
    // How a book's spine looks on the shelf: its cover's edge printed round
    // the spine, the edge alone, a wash of its cover's colors, or cloth.
    Q_PROPERTY(QString spineStyle READ spineStyle WRITE setSpineStyle NOTIFY settingsChanged)
    Q_PROPERTY(QStringList spineStyles READ spineStyles CONSTANT)
    Q_PROPERTY(double shelfHeight READ shelfHeight WRITE setShelfHeight NOTIFY settingsChanged)
    Q_PROPERTY(QString libraryFilter READ libraryFilter WRITE setLibraryFilter NOTIFY settingsChanged)
    Q_PROPERTY(QStringList libraryHidden READ libraryHidden WRITE setLibraryHidden NOTIFY settingsChanged)
    // How a flowing book's text is set, for every book: "serif" or "sans";
    // "compact", "normal" or "relaxed" lines; a "narrow", "medium" or "wide"
    // column; and ragged or justified lines.
    // The typeface may also be the family name of any font installed.
    Q_PROPERTY(QString typeface READ typeface WRITE setTypeface NOTIFY settingsChanged)
    Q_PROPERTY(QString typefaceFamily READ typefaceFamily NOTIFY settingsChanged)
    Q_PROPERTY(QString lineSpacing READ lineSpacing WRITE setLineSpacing NOTIFY settingsChanged)
    Q_PROPERTY(QString columnWidth READ columnWidth WRITE setColumnWidth NOTIFY settingsChanged)
    Q_PROPERTY(bool justify READ justify WRITE setJustify NOTIFY settingsChanged)

public:
    static constexpr double defaultTextScale = 1.5;

    // Tests pass a temp state directory and a fake picker; by default the
    // library lives in ~/.local/state/omaread and files come from the portal.
    explicit Backend(const QString &stateDirectory = {}, FilePicker *picker = nullptr, QObject *parent = nullptr);
    ~Backend() override;

    // For the engine, which takes ownership: draws the open book's pages.
    PageProvider *createPageProvider() const { return new PageProvider(m_open); }

    QVariantList library() const;
    QVariantList calibreBooks() const;
    QString calibreFolder() const { return m_calibre.folder(); }
    bool calibreLoading() const { return m_calibre.loading(); }
    bool calibreFailed() const { return m_calibre.failed(); }
    bool calibreChosen() const { return !m_calibreChosen.isEmpty(); }
    bool calibreUsed() const { return m_calibreUsed; }
    // A library chosen, in place of the one calibre opens; empty for that one.
    Q_INVOKABLE void setCalibreFolder(const QString &folder);
    QString calibreView() const { return m_calibreView; }
    void setCalibreView(const QString &view) { setChoice(&m_calibreView, view, {"grid", "list"}); }
    bool loading() const { return m_loading; }
    QString error() const;
    bool canSave() const { return m_canSave; }
    QString passwordFor() const;
    bool passwordWrong() const { return m_passwordWrong; }

    bool isOpen() const { return bool(m_book); }
    int bookId() const { return m_book ? m_book->id : 0; }
    QString path() const { return m_book ? m_book->path : QString(); }
    QString title() const { return m_book ? m_book->title : QString(); }
    QString author() const { return m_book ? m_book->author : QString(); }
    QString kind() const { return m_book ? m_book->kindName() : QString(); }
    bool paged() const { return m_book && m_book->paged(); }
    int sectionCount() const { return m_book ? m_book->sectionCount() : 0; }
    QVariantList toc() const;
    QVariantList aspects() const;
    int textFormat() const;
    QUrl baseUrl() const;

    int section() const { return m_section; }
    bool inLastReadingSection() const;
    int tocIndex() const;
    QString text() const { return m_text; }
    QVariantList links() const { return m_links; }
    double position() const { return m_position; }
    void setPosition(double position);
    int character() const { return m_character; }
    void setCharacter(int character);
    int characterEnd() const { return m_characterEnd; }
    void setCharacterEnd(int character);
    double progress() const;
    int target() const { return m_target; }

    QString query() const { return m_query; }
    bool searching() const { return m_searching; }
    int hitCount() const { return int(m_hits.size()); }
    int hitIndex() const { return m_hitIndex; }
    int hitSection() const { return m_hitIndex >= 0 ? m_hits[m_hitIndex].section : -1; }
    int hitOccurrence() const { return m_hitIndex >= 0 ? m_hits[m_hitIndex].occurrence : -1; }
    int hitOffset() const { return m_hitIndex >= 0 ? m_hits[m_hitIndex].offset : -1; }
    QVariantList hitList() const;
    static constexpr int listedHits = 300;
    // The part and chapter a section is in, as the footer names them.
    QString chapterLabelFor(int section, int character = -1) const;
    QVariantList pageHits() const;

    int readingWidth() const { return m_readingWidth; }
    int readingSize() const { return m_readingSize; }
    void setReadingSize(int size);
    void setReadingWidth(int width);
    double textScale() const { return m_textScale; }
    void setTextScale(double scale);
    bool tintPages() const { return m_book && m_book->kind == Book::Kind::Comic ? m_tintComics : m_tintPages; }
    void setTintPages(bool tint);
    // The color an EPUB's ink images are drawn in: the theme's text color.
    void setInk(const QColor &ink);
    bool spread() const { return m_spread; }
    void setSpread(bool spread);
    bool facingPages() const { return m_facingPages; }
    void setFacingPages(bool facing);
    bool panelView() const { return m_panelView; }
    void setPanelView(bool enabled);
    int step() const { return pageStep(m_section); }
    int stepBack() const { return pageStep(m_section - 2); }
    QString transition() const { return m_transition; }
    void setTransition(const QString &transition);
    static QStringList transitions() { return {"slide", "flip", "cover", "fade", "none"}; }
    QString chapterLabel() const;
    int pageCount() const;
    bool countingPages() const { return m_countingPages; }
    QVariantList bookmarks() const;
    bool rightToLeft() const;
    int panelsFound() const { return m_panelsFound; }
    bool trimMargins() const { return m_trimMargins; }
    void setTrimMargins(bool trim);
    // Where a page's content lies, as fractions of it, to show trimmed.
    Q_INVOKABLE QRectF contentBox(int page);
    // A page's panels, each {x, y, width, height} as fractions of it, in reading
    // order. The first ask finds them in the background, and says so after.
    Q_INVOKABLE QVariantList panelsOf(int page);
    void setRightToLeft(bool rightToLeft);
    QVariantList highlights() const;
    QVariantList notebook() const;
    bool canUndoRemoval() const { return !m_removals.isEmpty(); }
    bool canGoBack() const { return !m_back.isEmpty(); }
    bool canGoForward() const { return !m_forward.isEmpty(); }
    int minutesLeftInChapter() const;
    int minutesLeftInBook() const;
    double wordsPerMinute() const { return m_wordsPerMinute; }
    // A screen's worth of reading: how long it took, and how much of the
    // section it held. Pauses and skims are left out.
    Q_INVOKABLE void noteReading(double seconds, double fraction);
    // A page read for so long, counted toward the day's time; a page left
    // open while away counts five minutes at most.
    Q_INVOKABLE void noteTimeRead(double seconds);
    QVariantMap readingStats() const;
    QString progressShows() const { return m_progressShows; }
    void setProgressShows(const QString &shows);
    static QStringList progressModes() { return {"chapter", "book", "page", "percent", "none"}; }
    static constexpr double defaultWordsPerMinute = 250;
    QString libraryView() const { return m_libraryView; }
    void setLibraryView(const QString &view) { setChoice(&m_libraryView, view, {"grid", "list", "shelf", "display"}); }
    static QStringList spineStyles() { return {"printed", "cover", "wash", "cloth"}; }
    QString spineStyle() const { return m_spineStyle; }
    void setSpineStyle(const QString &style) { setChoice(&m_spineStyle, style, spineStyles()); }
    // How tall a shelf is drawn, which is the books' size, or 0 for their
    // usual size: kept so, not as a count of shelves, for a window of any
    // size to show books as large, on as many shelves as that makes.
    double shelfHeight() const { return m_shelfHeight; }
    void setShelfHeight(double height);
    QString librarySort() const { return m_librarySort; }
    void setLibrarySort(const QString &sort) { setChoice(&m_librarySort, sort, {"recent", "title", "author", "progress"}); }
    QString libraryFilter() const { return m_libraryFilter; }
    void setLibraryFilter(const QString &filter) {
        setChoice(&m_libraryFilter, filter, {"all", "reading", "unread", "finished"});
    }
    // The types kept out of the library's view. Books are EPUBs; documents
    // are PDFs, Markdown and text. What is hidden is kept, not what is
    // shown, so a type that comes later is seen.
    static QStringList libraryTypes() { return {"books", "comics", "documents"}; }
    QStringList libraryHidden() const { return m_libraryHidden; }
    void setLibraryHidden(const QStringList &hidden);
    QString typeface() const { return m_typeface; }
    void setTypeface(const QString &typeface);
    // The font family the typeface stands for.
    QString typefaceFamily() const;
    // The families installed that a book can be set in, by name.
    Q_INVOKABLE QStringList fontFamilies() const;
    QString lineSpacing() const { return m_lineSpacing; }
    void setLineSpacing(const QString &spacing);
    QString columnWidth() const { return m_columnWidth; }
    void setColumnWidth(const QString &width);
    bool justify() const { return m_justify; }
    void setJustify(bool justify);
    static QStringList typefaces() { return {"serif", "sans"}; }
    static bool isTypeface(const QString &value);
    static QStringList lineSpacings() { return {"compact", "normal", "relaxed"}; }
    static QStringList columnWidths() { return {"narrow", "medium", "wide"}; }

    Q_INVOKABLE void openUrl(const QUrl &url);
    Q_INVOKABLE void openFile(const QString &path, const QString &password = {});
    Q_INVOKABLE void openRecent(int index);
    // Forgets a book by its path, as the library lists it.
    Q_INVOKABLE void forgetPath(const QString &path);
    // Puts back the book last forgotten, as it was and where it stood.
    Q_INVOKABLE void unforget();
    // Marks a book read to the end, or not.
    Q_INVOKABLE void setFinished(const QString &path, bool finished);
    // The folders whose books join the library by themselves: ~/Books.
    QStringList folders() const { return m_folders; }
    void setFolders(const QStringList &folders);
    Q_INVOKABLE void forget(int index);
    Q_INVOKABLE void pickFile();
    // Reads the calibre library, the first time it's shown.
    Q_INVOKABLE void readCalibre();
    Q_INVOKABLE void pickCalibre();
    Q_INVOKABLE void close();
    Q_INVOKABLE void goTo(int section, double position = 0);
    // While held, a book that has finished loading waits to be taken in,
    // which can stop the window a moment, until let go: the library's
    // opening animation loads the book as it flies and takes it in once it
    // has landed.
    Q_INVOKABLE void holdOpening(bool hold);
    // While held, the chapters' opening words, found after the book has
    // opened, wait to be told to the contents, which rebuilding stops the
    // window a moment: the opening animation holds them until it is done.
    Q_INVOKABLE void holdContents(bool hold);
    Q_INVOKABLE void goToEntry(int tocIndex);
    // Follows a link inside the book, and says whether it was one.
    Q_INVOKABLE bool followLink(const QString &link);
    // The places left by jumps (the contents, a link, Go to, a search), to
    // go back to with Backspace and on to again, as a browser does.
    Q_INVOKABLE void markPlace();
    // Bookmarks the page on view, from position from to position to of the
    // section, or removes the ones on it. Returns whether it is now marked.
    Q_INVOKABLE bool toggleBookmark(double from, double to, const QString &text);
    Q_INVOKABLE void goToBookmark(int index);
    // Highlights in the section on view, by character positions in its text.
    // A new one takes in any it overlaps, and any of its color it carries on
    // from, keeping their notes.
    Q_INVOKABLE int addHighlight(int start, int end, const QString &text, const QString &color);
    // The highlight in this section at a character position, or -1.
    Q_INVOKABLE int highlightAt(int position) const;
    // On a PDF page: the area dragged across, as fractions of the page, and
    // the highlight under a point of it, or -1.
    Q_INVOKABLE int addPageHighlight(int page, double x, double y, double width, double height, const QString &color);
    Q_INVOKABLE int pageHighlightAt(int page, double x, double y) const;
    // The words in an area of a page, for a note or a look-up.
    Q_INVOKABLE QString pageText(int page, double x, double y, double width, double height) const;
    Q_INVOKABLE void setHighlightColor(int index, const QString &color);
    Q_INVOKABLE void setHighlightNote(int index, const QString &note);
    Q_INVOKABLE void removeNote(int index);
    Q_INVOKABLE void removeHighlight(int index);
    Q_INVOKABLE void undoRemoval();
    Q_INVOKABLE void clearRemovals();
    Q_INVOKABLE void goToHighlight(int index);
    // Draws this section's highlights in a chapter's text, colors by name.
    // Also gives the links and note numbers the link color, Qt's own being a
    // dark blue that disappears on a dark theme.
    Q_INVOKABLE void paintHighlights(QQuickTextDocument *document, const QVariantMap &colors,
                                     const QVariantMap &inks = {}, const QColor &link = {}) const;
    // The open book's highlights and notes as Markdown, copied to the
    // clipboard: the notebook's rows given, or all of them when none are.
    Q_INVOKABLE void copyNotes(const QVariantList &chosen = {});
    // Looks a word up in a dictionary installed here, sdcv's or dictd's; the
    // answer comes in lookedUp, with an empty definition when there was none.
    Q_INVOKABLE void lookUp(const QString &word);
    // Whether a dictionary is installed at all.
    Q_INVOKABLE bool canLookUp() const;
    static QStringList highlightColors() { return {"yellow", "green", "blue", "pink"}; }
    // Where the library is kept, for the commands, which read it as it is.
    static QString stateFile();
    // What a chapter named only by its number begins with, from its text:
    // the first line that isn't its heading or those of the parts it is in,
    // cut at a word to about a line.
    static QString openingWords(const QString &plain, const QStringList &headings = {});
    Q_INVOKABLE void removeBookmark(int index);
    Q_INVOKABLE bool goBack();
    Q_INVOKABLE bool goForward();
    // The footnote or endnote a link inside the book points at, as HTML to
    // show in place, or an empty string when it points at something else.
    Q_INVOKABLE QString note(const QString &link) const;
    Q_INVOKABLE void dismissError();
    Q_INVOKABLE void unlock(const QString &password);
    Q_INVOKABLE void cancelPassword();

    // Searches the whole book, and goes to the first match from here on.
    Q_INVOKABLE void find(const QString &words);
    Q_INVOKABLE void nextHit();
    Q_INVOKABLE void chooseHit(int index);
    Q_INVOKABLE void previousHit();
    Q_INVOKABLE void clearSearch();
    // Copies the words inside an area of a page, given as fractions of it, and
    // says whether there were any.
    Q_INVOKABLE bool copyPageText(int page, double x, double y, double width, double height);
    Q_INVOKABLE void copyText(const QString &text);
    // Opens up a chapter's lines for reading, as a factor of their height.
    // TextEdit has no line height of its own, so it is set on every block.
    // Sets a flowing chapter's lines: their height as a multiple of the text
    // size, the gap after a Markdown paragraph, and justified or ragged.
    Q_INVOKABLE void typeset(QQuickTextDocument *document, double lineHeight, double paragraphGap = 0,
                             bool justify = false);
    // What the window shows a flowing book's text in. The book's pages are
    // counted for it in the background, again whenever it changes.
    Q_INVOKABLE void setPageLayout(int width, int height, const QString &family, int pixelSize, double lineHeight,
                                   bool justify);
    // The page at a scroll offset in a section, counting from the book's
    // first, or 0 while the pages are still being counted.
    Q_INVOKABLE int pageAt(int section, double contentY) const;
    // The chapter on screen split into pages, as the page count splits it:
    // where each starts, as the view's scroll offset, in a view this tall.
    Q_INVOKABLE QVariantList pageStarts(QQuickTextDocument *document, double viewHeight) const;
    // What a page holds, for skimming: {section, position, chapter, text},
    // its first words. Pages count from 1; a book whose pages are still being
    // counted, and a PDF or comic, number its sections instead.
    Q_INVOKABLE QVariantMap pagePreview(int page) const;
    // Goes to a page, leaving a place to come back to.
    Q_INVOKABLE void goToPage(int page);
    // The page a contents entry begins on; 0 before the pages are counted.
    Q_INVOKABLE int pageOfEntry(int tocIndex) const;
    // Puts a chapter's images into its document as it arrives. Left to the
    // TextEdit, an image it hasn't drawn before loads late and is never shown.
    Q_INVOKABLE void loadImages(QQuickTextDocument *document);
    // The links in a chapter's text, in reading order, each {start, end, href}
    // by character position, so the keyboard can reach them.
    Q_INVOKABLE QVariantList linksIn(QQuickTextDocument *document) const;

    // Writes the library now rather than after the pause that gathers changes.
    void save();

public slots:
    // The error is translated when it is read, so a language switch shows it anew.
    void retranslate() { emit errorChanged(); }

signals:
    void libraryChanged();
    void calibreChanged();
    // A calibre library was chosen, to be shown.
    void calibrePicked();
    void loadingChanged();
    void errorChanged();
    void passwordChanged();
    void bookChanged();
    // A new book's contents, or the opening words of its chapters, found after it.
    void tocChanged();
    void sectionChanged();
    void textChanged();
    void positionChanged();
    void characterChanged();
    // The chapter being read is another: with the section, or within it.
    void chapterChanged();
    // Just before new text: the window stops taking its scroll for the
    // reader's place until the new text is laid out and the place restored.
    void textAboutToChange();
    void pagesChanged();
    void historyChanged();
    void bookmarksChanged();
    void highlightsChanged();
    void notebookChanged();
    void panelsChanged();
    void lookedUp(const QString &word, const QString &definition);
    // The book open was just read to its end.
    void bookFinished();
    void statsChanged();
    void tintChanged();
    void targetChanged();
    void searchChanged();
    void hitChanged();
    void readingWidthChanged();
    void settingsChanged();

private:
    enum class Problem { None, Missing, Unreadable, Unsupported, Empty, Protected, Picker, Unsaved, LibraryUnreadable, NotCalibre };
    struct Entry {
        QString path, title, author, kind;
        int section = 0, sections = 0;
        double position = 0;
        qint64 opened = 0;
        // How much of the book's text has been read, as the open book counts
        // it; -1 for an entry saved before it was kept.
        double progress = -1;
        using Bookmark = ::Bookmark;
        QList<Bookmark> bookmarks;
        QList<Highlight> highlights;
        bool finished = false;
        // When it was read to its end, for the year's count.
        qint64 finishedAt = 0;
        // Read right to left: the book's own say, until the reader changes it.
        int rightToLeft = -1;
        // When a book found in a watched folder arrived there; 0 for one opened.
        qint64 added = 0;
        // Forgotten, though its file stays in a watched folder.
        bool hidden = false;
        // The cover's own color, as "#rrggbb", and the cover file it was
        // taken from: a new cover has its color found again.
        QString tone, toneOf;
        // The series it's a volume of and which volume, and the file as it
        // was when they were read: a changed file is read for them again.
        QString series;
        double seriesIndex = 0;
        QString seriesOf;
        // How long it is, in words, and the file as it was when counted.
        qint64 length = 0;
        QString lengthOf;
        // How light the cover is along the edge a spine shows, 0 to 1, taken
        // with its color from the same file; -1 until it's been looked at.
        double edge = -1;
        // And how busy it is there: how far its lightness strays, 0 to 0.5.
        double edgeSpread = 0;
        // An encrypted PDF deliberately has no cover. Only check it again
        // when the file changes.
        QString encryptedOf = {};
        // Opened from calibre: its name there, by which it's found again
        // when calibre moves its file, and is called what calibre calls it.
        QString calibre = {};
        // Where calibre has moved it, only while the library follows it there.
        QString calibrePath = {};
        // How far it's been read, 0 to 1, as the library shows it.
        double read() const;
        // Takes on the notes, and the place if it's further, of an entry
        // for the same book where its file was before.
        void takeFrom(const Entry &old);
    };
    struct Loaded {
        std::shared_ptr<Book> book;
        Book::Error error = Book::Error::None;
    };

    void loaded(int generation, const QString &path, const Loaded &result);
    // A book loaded while held, kept until let go.
    struct Held {
        int generation = 0;
        QString path;
        Loaded result;
    };
    bool m_holding = false;
    std::optional<Held> m_held;
    bool m_contentsHeld = false;
    bool m_contentsWaiting = false;
    void setProblem(Problem problem, const QString &detail = {});
    void setTarget(int target);
    void updateText();
    void updateLinks();
    int pageStep(int page) const;
    void updateSpread();
    void showHit(int index);
    void remember();
    void scheduleSave();
    bool readState();

    QString m_stateFile;
    bool m_canSave = true;
    FilePicker *m_picker = nullptr;
    QList<Entry> m_library;
    // In the modal notebook only removals can change the lists. Undo in
    // reverse order so every index is back where it was when we need it.
    struct Removal {
        int index;
        std::variant<Bookmark, Highlight, QString> removed;
    };
    QList<Removal> m_removals;
    // The book last forgotten and where it stood, for it to be put back.
    std::optional<Entry> m_forgotten;
    qsizetype m_forgottenAt = 0;
    std::shared_ptr<OpenBook> m_open = std::make_shared<OpenBook>();
    std::shared_ptr<Book> m_book;
    // By contents entry, for those named only by a number; found after the
    // book opens, with its text.
    QStringList m_openings;
    int m_character = -1;
    int m_characterEnd = -1;
    int m_chapter = -1;
    int m_nextId = 1;
    int m_generation = 0;
    bool m_loading = false;
    Problem m_problem = Problem::None;
    QString m_problemDetail;
    QString m_passwordPath;
    bool m_passwordWrong = false;
    int m_section = 0;
    double m_position = 0;
    int m_target = -1;
    QString m_text;
    QColor m_ink;
    struct Place {
        int section = 0;
        double position = 0;
    };
    QList<Place> m_back, m_forward;
    QHash<int, QList<QRectF>> m_panels;
    QHash<int, QRectF> m_contentBoxes;
    bool m_trimMargins = false;
    QSet<int> m_panelsAsked;
    int m_panelsFound = 0;
    mutable bool m_painting = false;
    // Covers, as small images in a cache, and the book whose cover is being made.
    QString m_coverDirectory;
    // Each book tried, with its file's size and time as they were then: a
    // book still being written, as a download is, is tried again once the
    // file has changed, and checked back on while it does.
    QHash<QString, QString> m_coverTried;
    QTimer m_coverRetry;
    QTimer m_filledTimer;
    bool m_coverBusy = false;
    QString coverFile(const QString &path, const QString &kind = {}) const;
    void fillCovers();
    // Each cover's color, found in the background from its saved image.
    QSet<QString> m_toneTried;
    bool m_toneBusy = false;
    // Each saved cover's width over its height, read from its file's header
    // once: the file's name changes with the book's, so it never goes stale.
    mutable QHash<QString, double> m_coverAspect;
    // The library as last listed, kept until it changes or the event loop
    // turns: the window reads it a book at a time, and each read would
    // otherwise list the whole library again.
    mutable QVariantList m_listed;
    mutable bool m_listedValid = false;
    double coverAspect(const QString &file) const;
    QVariantList listLibrary() const;
    void libraryEdited();
    void libraryFilled();
    void fillTones();
    // Each EPUB's series, read in the background from its package alone.
    bool m_seriesBusy = false;
    void fillSeries();
    // Each book's length, counted in the background, a book at a time.
    bool m_lengthBusy = false;
    QSet<QString> m_lengthTried;
    void fillLengths();
    void saveCover(const std::shared_ptr<Book> &book);
    Calibre m_calibre;
    // The library chosen by hand; empty for the one calibre opens.
    QString m_calibreChosen;
    QString m_calibreView = "grid";
    mutable QVariantList m_calibreListed;
    mutable bool m_calibreListedValid = false;
    bool m_calibreUsed = false;
    bool m_readsCalibreSettings = false;
    QString usualCalibreFolder() const;
    void followCalibre();
    void seekMoved();
    // Watched folders.
    QStringList m_folders;
    QFileSystemWatcher m_watcher;
    QTimer m_scanTimer;
    void scanFolders();
    Entry *openEntry();
    Layout::Page m_page;
    QList<Layout::Pages> m_pages;
    QList<int> m_pagesBefore;
    QTimer m_pageTimer;
    int m_pageGeneration = 0;
    bool m_countingPages = false;
    QString m_pagesPath;
    std::shared_ptr<std::atomic_bool> m_pageCancel;
    void countPages();
    QVariantList m_links;

    QString m_query;
    bool m_searching = false;
    QList<SearchHit> m_hits;
    int m_hitIndex = -1;
    int m_searchGeneration = 0;
    std::shared_ptr<std::atomic_bool> m_searchCancel;

    int m_readingWidth = 0;
    int m_readingSize = 18;
    double m_textScale = defaultTextScale;
    bool m_tintPages = false;
    bool m_tintComics = false;
    // A book reads best in a serif, as printed books are set.
    double m_wordsPerMinute = defaultWordsPerMinute;
    QString m_progressShows = "chapter";
    QString m_libraryView = "shelf", m_librarySort = "recent", m_libraryFilter = "all";
    QStringList m_libraryHidden;
    QString m_spineStyle = "printed";
    double m_shelfHeight = 0;
    // Seconds read on each day, by "2026-11-24".
    QMap<QString, double> m_readingDays;
    void setChoice(QString *setting, const QString &value, const QStringList &choices);
    QString m_typeface = "serif";
    QString m_lineSpacing = "normal";
    QString m_columnWidth = "medium";
    bool m_justify = false;
    bool m_spread = false;
    bool m_facingPages = false;
    bool m_panelView = false;
    // As on a Kindle, pages change at once until the reader picks a turn.
    QString m_transition = "none";
    QTimer m_saveTimer;
};
