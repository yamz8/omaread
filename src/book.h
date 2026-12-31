#pragma once

#include <QByteArray>
#include <QColor>
#include <QHash>
#include <QImage>
#include <QList>
#include <QMutex>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QStringList>

#include <atomic>
#include <memory>

// One entry in a book's table of contents: where it goes and how deep it sits.
// The fragment names a place inside the section, for a book that keeps several
// chapters in one file.
struct TocEntry {
    QString title;
    int section = 0;
    int depth = 0;
    QString fragment;
};

// One place a search found. On a page, rect is where, as fractions of the
// page; in flowing text, occurrence counts the matches before it in its section.
struct SearchHit {
    int section = 0;
    int occurrence = 0;
    QRectF rect;
    // In flowing text: where the match starts in its section's text, and the
    // words around it, with where the match sits in them.
    int offset = -1;
    QString context;
    int contextAt = 0;
};

// A passage the reader marked, by where it starts and ends in its section's
// text, with the words themselves, a note on it, and its color's name.
struct Highlight {
    int section = 0;
    int start = 0;
    int end = 0;
    QString text;
    QString note;
    QString color = "yellow";
    // On a PDF's or comic's page, the area marked, as fractions of the page;
    // empty for a flowing book's words.
    QRectF area;
};

// A marked page: its section, how far down it the page starts, and its first words.
struct Bookmark {
    int section = 0;
    double position = 0;
    QString text;
};

// A link on a PDF page: the area, as fractions of the page, and where it goes,
// another page or a web address.
struct PageLink {
    QRectF rect;
    int page = -1;
    QString url;
};

// A book or document, read whole from disk and never written back. It is
// loaded on a worker thread and then only read; drawing and searching happen
// on other threads too, and only touch what loading left behind.
//
// Every book is a list of sections. A paged book (PDF, comic) has one per
// page, drawn as an image. A flowing book (EPUB, Markdown, text) has one per
// chapter, as text the window lays out in the theme's colors.
class Book {
public:
    enum class Kind { Pdf, Epub, Comic, Markdown, Text, Json };
    enum class Error { None, Missing, Unreadable, Unsupported, Locked, WrongPassword, Empty, Protected };

    ~Book();

    // Reads the file at path, as the book the backend calls id, with the
    // password a locked PDF needs. On failure returns null and sets error.
    static std::shared_ptr<Book> load(const QString &path, int id, Error *error, const QString &password = {});

    Kind kind = Kind::Text;
    QString path;
    QString title;
    QString author;
    // The series it's a volume of, and which volume: none for most books.
    QString series;
    double seriesIndex = 0;
    QList<TocEntry> toc;
    // The width over height of every section: pages for a paged book, and 0
    // for a flowing one.
    QList<double> aspects;
    // A picture much wider than the median page stands on its own.
    double usualAspect = 0;
    // A flowing book's sections: HTML for an EPUB, Markdown, or plain text.
    QStringList sections;
    // An EPUB's footnotes and endnotes, as HTML like a section's, by
    // "<section>#<id>": where a link to one points.
    QHash<QString, QString> notes;
    // Read from right to left, as manga are: a comic says so in its
    // ComicInfo.xml, an EPUB in its spine.
    bool rightToLeft = false;
    // How many words each flowing section holds, and whether it is the book's
    // text to read, rather than a title page, the imprint, the contents or
    // the endnotes. Progress and time left count only what is read.
    QList<int> words;
    QList<bool> reading;
    // Where a section sits, as the book names it: its part and chapter,
    // "Part II · V", leaving out an entry that only repeats the book's title.
    // The label at a place in a section: `character` counts into the
    // section's text, for a file that holds several chapters, each at a
    // fragment of its own; -1 for a place not known, which names what the
    // section begins in.
    QString chapterLabel(int section, int character = -1) const;
    // The contents entry being read at that place; -1 for none.
    int tocIndexAt(int section, int character = -1) const;
    // How far into its section's text a contents entry begins: 0 for one
    // that names the section whole, or before prepareTocOffsets() is done.
    int tocOffset(int index) const;
    // Finds where each entry with a fragment begins. Slow in a long book of
    // few files, so the window runs it on another thread.
    void prepareTocOffsets() const;
    bool tocOffsetsReady() const;
    // Makes every section's plain text ready for searching, as the first
    // search would; the window does it in the background once a book opens.
    void preparePlainText() const;
    // Highlights and their notes as Markdown, under the book's title and
    // each chapter's name, to keep or share.
    QString notesMarkdown(const QList<Highlight> &highlights, const QList<Bookmark> &bookmarks = {}) const;
    // Where in its section a highlight or a bookmark lies, comparable between
    // the two: a character for a flowing book's words, a height on a page.
    double placeOf(const Highlight &highlight) const;
    double placeOf(const Bookmark &bookmark) const;

    // A comic page's panels, as fractions of the page, in reading order: rows
    // from the top, and in a row from the left, or from the right when the
    // book reads right to left. Empty when the page isn't cut into panels.
    QList<QRectF> panels(int page, bool rightToLeft) const;
    // Where a page's content lies, as fractions of it: its white margins left
    // out, with a little room kept. The whole page when it has none.
    QRectF contentBox(int page) const;
    static QRectF contentBox(const QImage &page);
    // The same, for a page already drawn.
    static QList<QRectF> findPanels(const QImage &page, bool rightToLeft);

    // An encrypted PDF never supplies a thumbnail, even while unlocked.
    bool encrypted = false;
    // The book's cover, no taller than height: an EPUB's cover image, or a
    // PDF's or comic's first page. Null for a book without one.
    QImage cover(int height) const;
    // A title from a file's name, for a book that names none itself:
    // "the_night-ferry" reads "The Night Ferry".
    static QString titleFromFileName(const QString &path);
    // An EPUB's series and its place in it, from its package alone, without
    // reading the rest of the book; false if it couldn't be read.
    static bool readSeries(const QString &path, QString *series, double *index);
    static void readSeries(const QByteArray &opf, QString *series, double *index);
    static bool isJsonBook(const QString &path);

    // The words read once the given place is reached, and all there are.
    qint64 wordsBefore(int section, double position) const;
    qint64 totalWords() const;
    // Given by the backend, so an image request for a book that has since been
    // replaced is told apart from one for this book.
    int id = 0;

    bool paged() const { return kind == Kind::Pdf || kind == Kind::Comic; }
    bool isRichText() const { return kind == Kind::Epub || kind == Kind::Json; }
    int sectionCount() const { return paged() ? int(aspects.size()) : int(sections.size()); }
    // How long it is, in words: a paged book's pages counted as a page of
    // print holds, so a comic and a novel stand by their size as books.
    qint64 length() const { return paged() ? qint64(aspects.size()) * 250 : totalWords(); }
    QString kindName() const;

    // The section a link inside the book leads to, or -1, and the place in it.
    int sectionForLink(const QString &link, QString *fragment = nullptr) const;
    // How many characters of a flowing section's text come before the place a
    // fragment names, or -1 when it names none.
    int fragmentOffset(int section, const QString &fragment) const;

    // A page drawn to fit size. With a tint, white turns into background and
    // black into foreground, so a page reads like the theme.
    QImage renderPage(int page, const QSize &size, const QColor &background = {}, const QColor &foreground = {}) const;
    // An image an EPUB chapter shows, by its path inside the archive.
    QImage resource(const QString &path) const;
    // A section's words, as plain text: a PDF page's, or a chapter's without markup.
    QString plainText(int section) const;
    // The words inside an area of a PDF page, given as fractions of the page.
    QString pageText(int page, const QRectF &area) const;
    QList<PageLink> pageLinks(int page) const;
    // Every place the words appear, ignoring case, in reading order. Stops
    // early, with what it found so far, when cancel turns true.
    QList<SearchHit> search(const QString &words, const std::atomic_bool *cancel = nullptr) const;

    // A chapter's HTML with images no wider than width, keeping their shape.
    static QString fitImages(const QString &html, int width);
    // The text of a counted URL for an image the book holds, for <img src>.
    static QString resourceUrl(int bookId, const QString &path);
    // The same for an ink image: dark lines on a transparent ground, as a
    // title page's lettering or an ornament often is. A window gives it the
    // theme's text color by appending /<rrggbb> (see withInk), so it reads on
    // a dark theme as well as a light one.
    static QString inkUrl(int bookId, const QString &path);
    static QString withInk(const QString &html, const QColor &ink);
    // Whether an image is ink, and the image redrawn in another color.
    static bool isInk(const QImage &image);
    static QImage inked(const QImage &image, const QColor &ink);
    // Where a page's photographs lie, as fractions of it: areas of many tones
    // on the paper, one that isn't a rectangle as a line of it each. Words,
    // line drawings, flat panels and a scan's paper are none.
    static QList<QRectF> findPictures(const QImage &page);
    // A page in the theme's colors, its pictures left as they are and what is
    // drawn in color keeping its hue.
    static QImage themed(const QImage &page, const QColor &background, const QColor &foreground,
                         const QList<QRectF> &pictures);

private:
    Book() = default;
    bool loadPdf(Error *error, const QString &password);
    bool loadEpub(Error *error);
    bool loadComic(Error *error);
    bool loadMarkdown(Error *error);
    bool loadText(Error *error);
    bool loadJson(Error *error);

    QByteArray m_password;
    // Comic pages, as their encoded bytes, and an EPUB's images.
    QList<QByteArray> m_pages;
    QHash<QString, QByteArray> m_resources;
    // An EPUB's cover image, by its path inside the archive.
    QString m_coverPath;
    // A flowing book's sections as plain text, made on the first search, a
    // section to a core, and kept: laying out a chapter's HTML to read its
    // words is what a search spends its time on.
    mutable QMutex m_plainMutex;
    // Each page's pictures, found the first time it is drawn in the theme.
    mutable QMutex m_pictureMutex;
    mutable QHash<int, QList<QRectF>> m_pictures;
    mutable QMutex m_tocMutex;
    mutable QList<int> m_tocOffsets;
    mutable bool m_tocOffsetsReady = false;
    mutable QStringList m_plain;
};
