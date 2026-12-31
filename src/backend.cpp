#include "backend.h"

#include <utility>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QRawFont>
#include <QRegularExpression>
#include <QQuickTextDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextList>
#include <QThreadPool>
#include <QtConcurrent>

#include <algorithm>
#include <tuple>
#include <cmath>
#include <filesystem>

#include "layout.h"
#include "portalfilepicker.h"
#include "stylesheet.h"
#include "textflow.h"

namespace {

// Enough to find any recent book again without the list becoming an archive.
constexpr int maxOpened = 500;
// Covers are kept this tall: enough for the library's grid on any screen.
constexpr int coverHeight = 480;
// The files a watched folder's books are.
const QStringList bookSuffixes = {"epub", "pdf", "cbz", "cbr", "cb7", "cbt", "md", "markdown", "txt"};

// What a file's suffix says it is, before it's read.
QString kindOf(const QString &suffix) {
    return suffix == "pdf" ? "pdf" : suffix == "epub" ? "epub" : suffix.startsWith("cb") ? "comic"
         : suffix == "txt" ? "text" : "markdown";
}

QString defaultStateDirectory() {
    QString state = qEnvironmentVariable("XDG_STATE_HOME");
    if (state.isEmpty())
        state = QDir::homePath() + "/.local/state";
    return state + "/omaread";
}

QVariantMap area(int page, const QRectF &rect) {
    return {{"page", page}, {"x", rect.x()}, {"y", rect.y()}, {"width", rect.width()}, {"height", rect.height()}};
}

} // namespace

Backend::Backend(const QString &stateDirectory, FilePicker *picker, QObject *parent)
    : QObject(parent),
      m_stateFile((stateDirectory.isEmpty() ? defaultStateDirectory() : stateDirectory) + "/library.json"),
      m_picker(picker ? picker : new PortalFilePicker(this)) {
    TextFlow::registerType();
    // The chapter being read follows the section, and the place within it.
    const auto chapter = [this] {
        m_chapter = tocIndex();
        emit chapterChanged();
    };
    connect(this, &Backend::sectionChanged, this, chapter);
    connect(this, &Backend::bookChanged, this, chapter);
    m_coverDirectory = stateDirectory.isEmpty()
        ? (qEnvironmentVariable("XDG_CACHE_HOME").isEmpty() ? QDir::homePath() + "/.cache" : qEnvironmentVariable("XDG_CACHE_HOME"))
              + "/omaread/covers"
        : stateDirectory + "/covers";
    // Books put in ~/Books join the library by themselves; tests choose their own.
    if (stateDirectory.isEmpty())
        m_folders = {QDir::homePath() + "/Books"};
    // The notebook lists both, and follows either.
    connect(this, &Backend::bookmarksChanged, this, &Backend::notebookChanged);
    connect(this, &Backend::highlightsChanged, this, &Backend::notebookChanged);
    connect(this, &Backend::bookChanged, this, [this] {
        m_removals.clear();
        emit notebookChanged();
    });
    connect(this, &Backend::bookChanged, this, &Backend::tocChanged);
    connect(this, &Backend::bookChanged, this, &Backend::tintChanged);
    m_scanTimer.setSingleShot(true);
    m_scanTimer.setInterval(400);
    connect(&m_scanTimer, &QTimer::timeout, this, &Backend::scanFolders);
    m_filledTimer.setSingleShot(true);
    m_filledTimer.setInterval(200);
    connect(&m_filledTimer, &QTimer::timeout, this, &Backend::libraryChanged);
    m_coverRetry.setSingleShot(true);
    m_coverRetry.setInterval(3000);
    connect(&m_coverRetry, &QTimer::timeout, this, &Backend::fillCovers);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_scanTimer, qOverload<>(&QTimer::start));
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(800);
    connect(&m_saveTimer, &QTimer::timeout, this, &Backend::save);
    m_pageTimer.setSingleShot(true);
    m_pageTimer.setInterval(250);
    connect(&m_pageTimer, &QTimer::timeout, this, &Backend::countPages);
    connect(m_picker, &FilePicker::openSelected, this, &Backend::openUrl);
    connect(m_picker, &FilePicker::failed, this, [this](const QString &message) { setProblem(Problem::Picker, message); });
    connect(m_picker, &FilePicker::directorySelected, this, [this](const QUrl &url) {
        if (!Calibre::isLibrary(url.toLocalFile())) {
            setProblem(Problem::NotCalibre, url.toLocalFile());
            return;
        }
        setProblem(Problem::None);
        setCalibreFolder(url.toLocalFile());
        emit calibrePicked();
    });
    const auto calibreEdited = [this] {
        m_calibreListedValid = false;
        emit calibreChanged();
    };
    connect(&m_calibre, &Calibre::changed, this, [this, calibreEdited] {
        followCalibre();
        calibreEdited();
    });
    // Its books show how far they've been read, which the library knows.
    connect(this, &Backend::libraryChanged, this, calibreEdited);
    m_canSave = readState();
    // Tests choose their own.
    m_readsCalibreSettings = stateDirectory.isEmpty();
    m_calibre.setFolder(m_calibreChosen.isEmpty() ? usualCalibreFolder() : m_calibreChosen);
    if (!m_canSave)
        setProblem(Problem::LibraryUnreadable, m_stateFile);
    // After the window has what it needs: the folders, then the covers.
    QTimer::singleShot(0, this, [this] {
        scanFolders();
        fillCovers();
    });
}

Backend::~Backend() {
    if (m_searchCancel)
        *m_searchCancel = true;
    if (m_pageCancel)
        *m_pageCancel = true;
    if (m_saveTimer.isActive())
        save();
}

bool Backend::readState() {
    QFile file(m_stateFile);
    if (!file.open(QIODevice::ReadOnly)) {
        // Only a missing file means a new library. A save can replace a file
        // that we have no permission to read, taking every old note with it.
        std::error_code error;
        return std::filesystem::symlink_status(file.filesystemFileName(), error).type()
               == std::filesystem::file_type::not_found;
    }
    const QByteArray written = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return false;
    QJsonParseError parsed;
    const QJsonDocument document = QJsonDocument::fromJson(written, &parsed);
    // A library that can't be read, cut short by a full disk or edited by
    // hand, is set aside before the next save writes over it: the highlights
    // and notes in it are still there for whoever can mend it.
    if (!written.trimmed().isEmpty() && (parsed.error != QJsonParseError::NoError || !document.isObject()))
        return QFile::copy(m_stateFile, m_stateFile + ".broken-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"));
    const QJsonObject state = document.object();
    m_textScale = std::clamp(state.value("textScale").toDouble(defaultTextScale), 0.8, 4.0);
    m_tintPages = state.value("tintPages").toBool();
    // One choice for both until they were kept apart.
    m_tintComics = state.value("tintComics").toBool(m_tintPages);
    m_spread = state.value("spread").toBool();
    m_facingPages = state.value("facingPages").toBool();
    if (const QString transition = state.value("transition").toString(); transitions().contains(transition))
        m_transition = transition;
    if (const QString value = state.value("typeface").toString(); isTypeface(value))
        m_typeface = value;
    if (const QString value = state.value("lineSpacing").toString(); lineSpacings().contains(value))
        m_lineSpacing = value;
    if (const QString value = state.value("columnWidth").toString(); columnWidths().contains(value))
        m_columnWidth = value;
    m_justify = state.value("justify").toBool();
    m_trimMargins = state.value("trimMargins").toBool();
    const QJsonObject days = state.value("readingDays").toObject();
    for (auto it = days.begin(); it != days.end(); ++it)
        m_readingDays.insert(it.key(), it.value().toDouble());
    m_wordsPerMinute = std::clamp(state.value("wordsPerMinute").toDouble(defaultWordsPerMinute), 80.0, 900.0);
    if (const QString value = state.value("progressShows").toString(); progressModes().contains(value))
        m_progressShows = value;
    if (const QString value = state.value("libraryView").toString(); QStringList{"grid", "list", "shelf", "display"}.contains(value))
        m_libraryView = value;
    if (const QString value = state.value("spineStyle").toString(); spineStyles().contains(value))
        m_spineStyle = value;
    setShelfHeight(state.value("shelfHeight").toDouble());
    if (const QString value = state.value("librarySort").toString(); QStringList{"recent", "title", "author", "progress"}.contains(value))
        m_librarySort = value;
    if (const QString value = state.value("libraryFilter").toString(); QStringList{"all", "reading", "unread", "finished"}.contains(value))
        m_libraryFilter = value;
    for (const QString &type : libraryTypes())
        if (state.value("libraryHidden").toArray().contains(type))
            m_libraryHidden << type;
    if (state.contains("folders")) {
        m_folders.clear();
        for (const QJsonValue &folder : state.value("folders").toArray())
            m_folders << folder.toString();
    }
    m_calibreChosen = state.value("calibreFolder").toString();
    m_calibreUsed = state.value("calibreUsed").toBool();
    if (state.value("calibreView").toString() == "list")
        m_calibreView = "list";
    for (const QJsonValue &value : state.value("books").toArray()) {
        const QJsonObject book = value.toObject();
        Entry entry{book.value("path").toString(), book.value("title").toString(), book.value("author").toString(),
                    book.value("kind").toString(), book.value("section").toInt(), book.value("sections").toInt(),
                    std::clamp(book.value("position").toDouble(), 0.0, 1.0), qint64(book.value("opened").toDouble()),
                    book.value("progress").toDouble(-1), {}, {},
                    book.value("finished").toBool(), qint64(book.value("finishedAt").toDouble()),
                    book.value("rightToLeft").toInt(-1),
                    qint64(book.value("added").toDouble()), book.value("hidden").toBool(),
                    book.value("tone").toString(), book.value("toneOf").toString(),
                    book.value("series").toString(), book.value("seriesIndex").toDouble(),
                    book.value("seriesOf").toString(), qint64(book.value("length").toDouble()),
                    book.value("lengthOf").toString()};
        entry.edge = book.value("edgeSpread").isDouble() ? book.value("edge").toDouble(-1) : -1;
        entry.edgeSpread = book.value("edgeSpread").toDouble();
        entry.encryptedOf = book.value("encryptedOf").toString();
        entry.calibre = book.value("calibre").toString();
        for (const QJsonValue &mark : book.value("highlights").toArray()) {
            const QJsonObject m = mark.toObject();
            Highlight h{m.value("section").toInt(), m.value("start").toInt(), m.value("end").toInt(),
                        m.value("text").toString(), m.value("note").toString(), m.value("color").toString(), {}};
            if (!highlightColors().contains(h.color))
                h.color = "yellow";
            if (const QJsonArray area = m.value("area").toArray(); area.size() == 4)
                h.area = QRectF(area[0].toDouble(), area[1].toDouble(), area[2].toDouble(), area[3].toDouble());
            if (h.end > h.start || !h.area.isEmpty())
                entry.highlights << h;
        }
        for (const QJsonValue &mark : book.value("bookmarks").toArray()) {
            const QJsonObject m = mark.toObject();
            entry.bookmarks << Entry::Bookmark{m.value("section").toInt(),
                                               std::clamp(m.value("position").toDouble(), 0.0, 1.0),
                                               m.value("text").toString()};
        }
        if (!entry.path.isEmpty())
            m_library << entry;
    }
    return true;
}

void Backend::save() {
    m_saveTimer.stop();
    if (!m_canSave)
        return;
    QJsonArray books;
    for (const Entry &entry : std::as_const(m_library)) {
        books.append(QJsonObject{{"path", entry.path},         {"title", entry.title},
                                 {"author", entry.author},     {"kind", entry.kind},
                                 {"section", entry.section},   {"sections", entry.sections},
                                 {"position", entry.position}, {"opened", double(entry.opened)},
                                 {"progress", entry.progress}, {"finished", entry.finished},
                                 {"added", double(entry.added)}, {"hidden", entry.hidden},
                                 {"rightToLeft", entry.rightToLeft}, {"finishedAt", double(entry.finishedAt)},
                                 {"tone", entry.tone}, {"toneOf", entry.toneOf}, {"edge", entry.edge},
                                 {"edgeSpread", entry.edgeSpread},
                                 {"encryptedOf", entry.encryptedOf},
                                 {"series", entry.series}, {"seriesIndex", entry.seriesIndex},
                                 {"seriesOf", entry.seriesOf},
                                 {"length", double(entry.length)}, {"lengthOf", entry.lengthOf},
                                 {"highlights", [&] {
                                      QJsonArray marks;
                                      for (const Highlight &h : entry.highlights)
                                      {
                                          QJsonObject mark{{"section", h.section}, {"start", h.start},
                                                           {"end", h.end},         {"text", h.text},
                                                           {"note", h.note},       {"color", h.color}};
                                          if (!h.area.isEmpty())
                                              mark.insert("area", QJsonArray{h.area.x(), h.area.y(), h.area.width(),
                                                                             h.area.height()});
                                          marks.append(mark);
                                      }
                                      return marks;
                                  }()},
                                 {"bookmarks", [&] {
                                      QJsonArray marks;
                                      for (const Entry::Bookmark &mark : entry.bookmarks)
                                          marks.append(QJsonObject{{"section", mark.section},
                                                                   {"position", mark.position},
                                                                   {"text", mark.text}});
                                      return marks;
                                  }()}});
        // Only a book from calibre has one.
        if (!entry.calibre.isEmpty()) {
            QJsonObject book = books.last().toObject();
            book.insert("calibre", entry.calibre);
            books.replace(books.size() - 1, book);
        }
    }
    const QJsonObject state{
        {"textScale", m_textScale}, {"tintPages", m_tintPages}, {"tintComics", m_tintComics}, {"spread", m_spread}, {"facingPages", m_facingPages},
        {"transition", m_transition},
        {"typeface", m_typeface},   {"lineSpacing", m_lineSpacing}, {"columnWidth", m_columnWidth},
        {"justify", m_justify}, {"wordsPerMinute", m_wordsPerMinute},
        {"progressShows", m_progressShows}, {"folders", QJsonArray::fromStringList(m_folders)},
        {"trimMargins", m_trimMargins}, {"libraryView", m_libraryView}, {"readingDays", [&] {
             QJsonObject days;
             for (auto it = m_readingDays.cbegin(); it != m_readingDays.cend(); ++it)
                 days.insert(it.key(), std::round(it.value()));
             return days;
         }()}, {"librarySort", m_librarySort}, {"libraryFilter", m_libraryFilter},
        {"libraryHidden", QJsonArray::fromStringList(m_libraryHidden)}, {"spineStyle", m_spineStyle}, {"shelfHeight", m_shelfHeight},
        {"calibreFolder", m_calibreChosen}, {"calibreView", m_calibreView}, {"calibreUsed", m_calibreUsed},
        {"books", books}};
    QDir().mkpath(QFileInfo(m_stateFile).path());
    // Atomic, so a crash mid-write never loses the whole library.
    QSaveFile file(m_stateFile);
    file.setDirectWriteFallback(false);
    // A place, a highlight or a note that can't be kept is said, not lost quietly.
    const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(state).toJson()) >= 0 && file.commit();
    if (!saved)
        setProblem(Problem::Unsaved, m_stateFile);
    else if (m_problem == Problem::Unsaved)
        setProblem(Problem::None);
}

// Saved a moment after the first change, not the last: a library being
// read in, a change every moment for minutes, is still saved as it goes.
void Backend::scheduleSave() {
    if (m_canSave && !m_saveTimer.isActive())
        m_saveTimer.start();
}

// A file as it stands: its size and when it last changed.
static QString fileStamp(const QString &path) {
    const QFileInfo info(path);
    return QString::number(info.size()) + ':' + QString::number(info.lastModified().toMSecsSinceEpoch());
}

// The library changed: listed afresh for the window, which reads it as
// soon as it's told, before anything else hears.
void Backend::libraryEdited() {
    m_listedValid = false;
    emit libraryChanged();
}

// A change from reading the library's books in, one at a time in the
// background: said a few times a second rather than once a book, since each
// time the window lists every book again, and with a thousand books to read
// that would be all it did.
void Backend::libraryFilled() {
    m_listedValid = false;
    if (!m_filledTimer.isActive())
        m_filledTimer.start();
}

QVariantList Backend::library() const {
    if (m_listedValid)
        return m_listed;
    m_listed = listLibrary();
    m_listedValid = true;
    // Kept only for what reads it now: a file gone or come back is seen
    // the next time round.
    QTimer::singleShot(0, const_cast<Backend *>(this), [this] { m_listedValid = false; });
    return m_listed;
}

double Backend::Entry::read() const {
    const double part = progress >= 0 ? progress
                      : sections <= 0 ? 0
                      : kind == "pdf" || kind == "comic" ? double(section + 1) / sections
                                                         : (section + position) / sections;
    return finished ? 1.0 : std::clamp(part, 0.0, 1.0);
}

void Backend::Entry::takeFrom(const Entry &old) {
    for (const Bookmark &mark : old.bookmarks)
        if (std::none_of(bookmarks.cbegin(), bookmarks.cend(), [&](const Bookmark &own) {
                return own.section == mark.section && qAbs(own.position - mark.position) < 0.0001;
            }))
            bookmarks << mark;
    std::sort(bookmarks.begin(), bookmarks.end(), [](const Bookmark &a, const Bookmark &b) {
        return std::tie(a.section, a.position) < std::tie(b.section, b.position);
    });
    for (const Highlight &mark : old.highlights) {
        const auto same = std::find_if(highlights.begin(), highlights.end(), [&](const Highlight &own) {
            return own.section == mark.section && own.start == mark.start && own.end == mark.end && own.area == mark.area;
        });
        if (same == highlights.end())
            highlights << mark;
        else if (same->note.trimmed().isEmpty())
            same->note = mark.note;
        else if (!mark.note.trimmed().isEmpty() && mark.note != same->note)
            same->note = mark.note + "\n\n" + same->note;
    }
    // As they're kept when they are made: a page's by where they are on it.
    std::stable_sort(highlights.begin(), highlights.end(), [](const Highlight &a, const Highlight &b) {
        return std::make_tuple(a.section, a.start, a.area.y(), a.area.x())
             < std::make_tuple(b.section, b.start, b.area.y(), b.area.x());
    });
    // The place read furthest.
    if (old.read() > read()) {
        section = old.section;
        sections = old.sections;
        position = old.position;
        progress = old.progress;
    }
    if (old.finished) {
        finishedAt = finished && finishedAt > 0 ? std::min(finishedAt, old.finishedAt) : old.finishedAt;
        finished = true;
    }
    if (rightToLeft < 0)
        rightToLeft = old.rightToLeft;
    calibre = old.calibre;
}

QVariantList Backend::calibreBooks() const {
    if (m_calibreListedValid)
        return m_calibreListed;
    QHash<QString, const Entry *> opened;
    for (const Entry &entry : m_library)
        if (!entry.hidden)
            opened.insert(entry.path, &entry);
    QHash<QString, int> volumes;
    for (const Calibre::Item &item : m_calibre.items())
        if (!item.series.isEmpty())
            ++volumes[item.series];
    QVariantList list;
    list.reserve(m_calibre.items().size());
    for (const Calibre::Item &item : m_calibre.items()) {
        // The best of its formats, or the one it's being read in, where its
        // place and notes are.
        QString path = item.path;
        const Entry *entry = opened.value(path);
        for (const QString &file : item.files)
            if (const Entry *other = opened.value(file); other && other->opened > (entry ? entry->opened : 0)) {
                entry = other;
                path = file;
            }
        const QFileInfo info(path);
        const bool started = entry && entry->opened > 0, volume = volumes.value(item.series) > 1;
        list << QVariantMap{{"path", path},
                            {"title", item.title},
                            {"author", item.author},
                            {"kind", kindOf(info.suffix().toLower())},
                            {"fileName", info.fileName()},
                            {"progress", entry ? entry->read() : 0.0},
                            {"exists", item.exists},
                            {"size", double(path == item.path ? item.size : info.size())},
                            {"finished", entry && entry->finished},
                            {"started", started},
                            {"marks", entry ? int(entry->highlights.size() + entry->bookmarks.size()) : 0},
                            {"recent", double(started ? entry->opened : item.added)},
                            {"series", volume ? item.series : QString()},
                            {"seriesIndex", volume ? item.seriesIndex : 0.0},
                            {"cover", item.cover.isEmpty() ? QString() : QUrl::fromLocalFile(item.cover).toString()},
                            {"aspect", item.aspect},
                            // Whether the library has it too, to be marked there.
                            {"kept", entry != nullptr}};
    }
    m_calibreListed = list;
    m_calibreListedValid = true;
    // As the library's own list is: the place in a book moves as it's read.
    QTimer::singleShot(0, const_cast<Backend *>(this), [this] { m_calibreListedValid = false; });
    return list;
}

void Backend::setCalibreFolder(const QString &folder) {
    m_calibreChosen = folder;
    m_calibre.setFolder(folder.isEmpty() ? usualCalibreFolder() : folder);
    scheduleSave();
}

// Tests choose their own.
QString Backend::usualCalibreFolder() const {
    return m_readsCalibreSettings ? Calibre::configuredFolder() : QString();
}

void Backend::pickCalibre() {
    m_picker->openDirectory();
}

// The books opened from calibre, as it has them now. It names a book's file
// and folder after its title and author, and moves them when either is
// corrected: its place, highlights and notes go with it. They are places in
// that one format, so a book stays in the format it was read in.
void Backend::followCalibre() {
    if (m_calibre.loading() || std::none_of(m_library.cbegin(), m_library.cend(),
                                            [](const Entry &entry) { return !entry.calibre.isEmpty(); }))
        return;
    QHash<QString, const Calibre::Item *> items;
    for (const Calibre::Item &item : m_calibre.items())
        items.insert(item.uuid, &item);
    bool edited = false;
    // Found again by a watched folder, or opened where it is now, before
    // calibre said it was the same book.
    QSet<QString> doubles;
    for (Entry &entry : m_library) {
        const Calibre::Item *item = entry.calibre.isEmpty() ? nullptr : items.value(entry.calibre);
        // The one being read is known by its path until it's closed.
        if (!item || (m_book && m_book->path == entry.path))
            continue;
        if (!item->files.contains(entry.path) && !QFileInfo::exists(entry.path)) {
            const QString suffix = QFileInfo(entry.path).suffix();
            const auto moved = std::find_if(item->files.cbegin(), item->files.cend(),
                                            [&](const QString &file) { return QFileInfo(file).suffix() == suffix; });
            const auto there = moved == item->files.cend() ? m_library.end()
                : std::find_if(m_library.begin(), m_library.end(), [&](const Entry &other) { return other.path == *moved; });
            const bool onlyFound = there != m_library.end() && there->opened == 0
                                   && there->bookmarks.isEmpty() && there->highlights.isEmpty();
            if (moved != item->files.cend() && (there == m_library.end() || onlyFound)) {
                if (onlyFound) {
                    // It's in the watched folder now, and stays as those do.
                    entry.added = there->added;
                    doubles.insert(*moved);
                }
                // Renamed after the loop, so the double is told from it.
                entry.calibrePath = *moved;
                edited = true;
            } else if (there != m_library.end() && !(m_book && m_book->path == there->path)) {
                // One opened there since takes on its notes; one still being
                // read, once it's closed.
                there->takeFrom(entry);
                there->title = item->title;
                if (!item->author.isEmpty())
                    there->author = item->author;
                doubles.insert(entry.path);
                edited = true;
                continue;
            }
        }
        const QString author = item->author.isEmpty() ? entry.author : item->author;
        if (entry.title != item->title || entry.author != author) {
            entry.title = item->title;
            entry.author = author;
            edited = true;
        }
    }
    m_library.removeIf([&](const Entry &entry) { return doubles.contains(entry.path); });
    for (Entry &entry : m_library)
        if (!entry.calibrePath.isEmpty())
            entry.path = std::exchange(entry.calibrePath, {});
    if (edited) {
        libraryEdited();
        scheduleSave();
        fillCovers();
    }
}

// A book opened from calibre that isn't where it was: calibre says where it
// went.
void Backend::seekMoved() {
    if (std::any_of(m_library.cbegin(), m_library.cend(), [](const Entry &entry) {
            return !entry.calibre.isEmpty() && !QFileInfo::exists(entry.path);
        })) {
        m_calibre.load();
        followCalibre();
    }
}

void Backend::readCalibre() {
    if (!m_calibreUsed) {
        m_calibreUsed = true;
        emit settingsChanged();
        scheduleSave();
    }
    m_calibre.load();
}

QVariantList Backend::listLibrary() const {
    // Only two volumes or more make a set: a lone one stands as any book.
    // Each volume keeps its own cover's color.
    QHash<QString, int> volumes;
    for (const Entry &entry : m_library)
        if (!entry.hidden && !entry.series.isEmpty())
            ++volumes[entry.series];
    QVariantList list;
    for (const Entry &entry : m_library) {
        if (entry.hidden)
            continue;
        const QString cover = coverFile(entry.path, entry.kind);
        const bool sameCover = entry.toneOf == QFileInfo(cover).fileName();
        list << QVariantMap{{"path", entry.path},
                            // A title that is only the file's name, as older entries kept it, tidied.
                            {"title", entry.title.isEmpty() || entry.title == QFileInfo(entry.path).completeBaseName()
                                          ? Book::titleFromFileName(entry.path) : entry.title},
                            {"author", entry.author},
                            {"kind", entry.kind},
                            {"fileName", QFileInfo(entry.path).fileName()},
                            {"progress", entry.read()},
                            {"exists", QFileInfo::exists(entry.path)},
                            // How thick its spine stands on the shelf.
                            {"size", double(QFileInfo(entry.path).size())},
                            {"finished", entry.finished},
                            {"started", entry.opened > 0},
                            // What forgetting the book would lose, so the library can ask first.
                            {"marks", int(entry.highlights.size() + entry.bookmarks.size())},
                            // Most recently opened, or for one never opened, arrived.
                            {"recent", double(entry.opened > 0 ? entry.opened : entry.added)},
                            // The cover's own color, for a spine drawn without its picture.
                            // The series it's a volume of, and which volume.
                            {"series", volumes.value(entry.series) > 1 ? entry.series : QString()},
                            {"seriesIndex", volumes.value(entry.series) > 1 ? entry.seriesIndex : 0.0},
                            // How long it is, in words; 0 until counted.
                            {"length", entry.lengthOf == fileStamp(entry.path) ? double(entry.length) : 0.0},
                            {"tone", sameCover ? entry.tone : QString()},
                            // How light its spine's edge of the cover is; -1 until known.
                            {"edge", sameCover ? entry.edge : -1.0},
                            {"edgeSpread", entry.edgeSpread},
                            {"cover", QFileInfo::exists(cover) ? QUrl::fromLocalFile(cover).toString() : QString()},
                            // Its shape, so a cover shown whole is laid out at it; 0 without one.
                            {"aspect", coverAspect(cover)}};
    }
    return list;
}

QString Backend::error() const {
    const QString name = QFileInfo(m_problemDetail).fileName();
    switch (m_problem) {
    case Problem::None: return {};
    case Problem::Missing: return tr("%1 isn't there any more.").arg(name);
    case Problem::Unreadable: return tr("%1 couldn't be read. It may be damaged.").arg(name);
    case Problem::Unsupported:
        return tr("Omaread can't read %1. It opens PDF, EPUB, comic archives, Markdown and text files.").arg(name);
    case Problem::Empty: return tr("%1 has nothing in it to read.").arg(name);
    case Problem::Protected: return tr("%1 is copy-protected, so Omaread can't open it.").arg(name);
    case Problem::Picker: return m_problemDetail;
    case Problem::NotCalibre:
        return tr("%1 isn't a Calibre library. Choose the folder with metadata.db in it.").arg(name);
    case Problem::LibraryUnreadable:
        return tr("Couldn't read %1. Saving is disabled until you reopen Omaread.").arg(m_problemDetail);
    case Problem::Unsaved:
        return tr("Your places, highlights and notes couldn't be saved in %1.").arg(QFileInfo(m_problemDetail).path());
    }
    return {};
}

void Backend::setProblem(Problem problem, const QString &detail) {
    if (m_problem == problem && m_problemDetail == detail)
        return;
    m_problem = problem;
    m_problemDetail = detail;
    emit errorChanged();
}

void Backend::dismissError() {
    setProblem(Problem::None);
}

QString Backend::passwordFor() const {
    return m_passwordPath.isEmpty() ? QString() : QFileInfo(m_passwordPath).fileName();
}

void Backend::unlock(const QString &password) {
    if (!m_passwordPath.isEmpty())
        openFile(m_passwordPath, password);
}

void Backend::cancelPassword() {
    if (m_passwordPath.isEmpty())
        return;
    m_passwordPath.clear();
    m_passwordWrong = false;
    emit passwordChanged();
}

// A chapter a book names by its number alone, "I" or "12", is called
// "Chapter I" where it's shown, as a printed book's heading does; the book's
// own contents keep their words otherwise.
// A chapter's number, when that is all its name is: "V", "12." or "XIV".
static QString bareNumber(const QString &title) {
    static const QRegularExpression bare(QStringLiteral("^([IVXLCDM]+|[0-9]+)\\.?$"));
    const QRegularExpressionMatch match = bare.match(title.trimmed());
    return match.hasMatch() ? match.captured(1) : QString();
}

static QString chapterTitle(const QString &title) {
    const QString number = bareNumber(title);
    return number.isEmpty() ? title : Backend::tr("Chapter %1").arg(number);
}

QString Backend::openingWords(const QString &plain, const QStringList &headings) {
    static const QRegularExpression breaks(QStringLiteral("[\\n\\x{2028}\\x{2029}]"));
    constexpr int longest = 40;
    int skipped = 0;
    for (const QString &raw : plain.split(breaks, Qt::SkipEmptyParts)) {
        const QString line = raw.simplified();
        if (line.isEmpty())
            continue;
        if (std::any_of(headings.begin(), headings.end(), [&line](const QString &heading) {
                return line.compare(heading.simplified(), Qt::CaseInsensitive) == 0;
            }))
            continue;
        // The heading as the chapter prints it, its number alone or with a
        // word or two, comes first, and isn't what it begins with.
        const QStringList words = line.split(' ');
        if (words.size() < 4 && ++skipped <= 3)
            continue;
        if (line.size() <= longest)
            return line;
        QString cut;
        for (const QString &word : words) {
            if (!cut.isEmpty() && cut.size() + 1 + word.size() > longest)
                break;
            cut += (cut.isEmpty() ? QString() : QStringLiteral(" ")) + word;
        }
        // Without a mark ended on before the ellipsis.
        while (!cut.isEmpty() && QStringLiteral(",;:—–-").contains(cut.back()))
            cut.chop(1);
        return cut + QChar(0x2026);
    }
    return {};
}

QVariantList Backend::toc() const {
    QVariantList list;
    if (!m_book)
        return list;
    const QList<TocEntry> &toc = m_book->toc;
    for (int i = 0; i < toc.size(); ++i) {
        const TocEntry &entry = toc[i];
        // The entry it sits under, and, for one with entries under it, how
        // many chapters it holds: those with none under them in turn.
        int parent = -1;
        for (int j = i - 1; j >= 0; --j)
            if (toc[j].depth < entry.depth) {
                parent = j;
                break;
            }
        int chapters = 0;
        for (int j = i + 1; j < toc.size() && toc[j].depth > entry.depth; ++j)
            if (j + 1 >= toc.size() || toc[j + 1].depth <= toc[j].depth)
                ++chapters;
        list << QVariantMap{{"title", chapterTitle(entry.title)},
                            {"number", bareNumber(entry.title)},
                            {"opening", i < m_openings.size() ? m_openings[i] : QString()},
                            {"section", entry.section},
                            {"depth", entry.depth},
                            {"parent", parent},
                            {"chapters", chapters},
                            // Title pages and the like, which progress doesn't count.
                            {"front", entry.section >= 0 && entry.section < m_book->reading.size()
                                          && !m_book->reading[entry.section]}};
    }
    return list;
}

QVariantList Backend::aspects() const {
    QVariantList list;
    if (m_book)
        for (const double aspect : m_book->aspects)
            list << aspect;
    return list;
}

int Backend::textFormat() const {
    if (!m_book)
        return Qt::PlainText;
    switch (m_book->kind) {
    case Book::Kind::Epub: return Qt::RichText;
    case Book::Kind::Markdown: return Qt::MarkdownText;
    default: return Qt::PlainText;
    }
}

QUrl Backend::baseUrl() const {
    return m_book ? QUrl::fromLocalFile(QFileInfo(m_book->path).absolutePath() + '/') : QUrl();
}

int Backend::tocIndex() const {
    return m_book ? m_book->tocIndexAt(m_section, m_character < 0 ? -1 : std::max(m_character, m_characterEnd)) : -1;
}

void Backend::setCharacterEnd(int character) {
    if (character == m_characterEnd)
        return;
    m_characterEnd = character;
    emit characterChanged();
    if (const int chapter = tocIndex(); chapter != m_chapter) {
        m_chapter = chapter;
        emit chapterChanged();
    }
}

void Backend::setCharacter(int character) {
    if (character == m_character)
        return;
    m_character = character;
    emit characterChanged();
    if (const int chapter = tocIndex(); chapter != m_chapter) {
        m_chapter = chapter;
        emit chapterChanged();
    }
    // Within a file of several chapters, the time left in this one changes
    // with the page.
    emit positionChanged();
}

int Backend::pageOfEntry(int index) const {
    if (!m_book || index < 0 || index >= m_book->toc.size())
        return 0;
    const int section = m_book->toc[index].section;
    if (m_book->paged())
        return section + 1;
    if (section < 0 || section >= m_pages.size() || m_pages[section].tops.isEmpty())
        return 0;
    // The last page that begins at or before the entry.
    const QList<int> &starts = m_pages[section].characters;
    const auto it = std::upper_bound(starts.begin(), starts.end(), m_book->tocOffset(index));
    return m_pagesBefore.value(section) + std::max(1, int(it - starts.begin()));
}

bool Backend::inLastReadingSection() const {
    if (!m_book || paged())
        return false;
    // The last words counted by progress() may come before an EPUB's
    // endnotes, index or colophon. A wordless book counts every section.
    for (int i = sectionCount() - 1; i >= 0; --i)
        if (m_book->reading[i] && m_book->words[i] > 0)
            return m_section == i;
    return m_section + 1 == sectionCount();
}

double Backend::progress() const {
    const int count = sectionCount();
    if (count == 0)
        return 0;
    if (paged())
        return double(m_section + step()) / count;
    // By words, and only of the book's text: a title page weighs nothing and
    // a long chapter more than a short one.
    const qint64 total = m_book->totalWords();
    if (total <= 0)
        return std::clamp((m_section + m_position) / count, 0.0, 1.0);
    return std::clamp(double(m_book->wordsBefore(m_section, m_position)) / total, 0.0, 1.0);
}

// The footer's: a chapter named and numbered, "I: Loomings", gives only its
// name, which then sits under the same name in the heading above; the
// number is in that heading and in the contents.
QString Backend::chapterLabel() const {
    QString label = chapterLabelFor(m_section, m_character < 0 ? -1 : std::max(m_character, m_characterEnd));
    static const QRegularExpression numbered(QStringLiteral("^(?:[IVXLCDM]+|[0-9]+)[.:]\\s+(\\S.*)$"));
    const qsizetype last = label.lastIndexOf(QStringLiteral("  ·  "));
    const qsizetype start = last < 0 ? 0 : last + 5;
    if (const QRegularExpressionMatch match = numbered.match(label.mid(start)); match.hasMatch())
        label = label.left(start) + match.captured(1);
    return label;
}

QString Backend::chapterLabelFor(int section, int character) const {
    if (!m_book)
        return {};
    // The chapter under its part, "Part II  ·  I", is named as the contents
    // name it: "Part II  ·  Chapter I".
    static const QString joint = QStringLiteral("  ·  ");
    QStringList chain = m_book->chapterLabel(section, character).split(joint);
    chain.last() = chapterTitle(chain.last());
    return chain.join(joint);
}

int Backend::minutesLeftInChapter() const {
    if (!m_book || m_book->words.isEmpty() || m_section >= m_book->words.size())
        return -1;
    double left = m_book->words[m_section] * (1 - m_position);
    // In a file of several chapters, only to where the next one begins.
    if (const int chapter = tocIndex(); m_character >= 0 && chapter >= 0 && m_book->tocOffsetsReady()) {
        const QList<TocEntry> &toc = m_book->toc;
        bool shared = false;
        for (const TocEntry &entry : toc)
            shared = shared || (entry.section == m_section && !entry.fragment.isEmpty());
        const int length = shared ? int(m_book->plainText(m_section).size()) : 0;
        if (length > 0) {
            int end = length;
            for (int i = chapter + 1; i < toc.size() && toc[i].section == m_section; ++i)
                if (m_book->tocOffset(i) > m_character) {
                    end = m_book->tocOffset(i);
                    break;
                }
            left = m_book->words[m_section] * double(end - std::min(m_character, end)) / length;
        }
    }
    return int(std::ceil(left / m_wordsPerMinute));
}

int Backend::minutesLeftInBook() const {
    if (!m_book || m_book->words.isEmpty() || m_book->totalWords() <= 0)
        return -1;
    const double left = double(m_book->totalWords() - m_book->wordsBefore(m_section, m_position));
    return int(std::ceil(std::max(0.0, left) / m_wordsPerMinute));
}

void Backend::noteReading(double seconds, double fraction) {
    if (!m_book || m_book->words.isEmpty() || m_section >= m_book->words.size() || seconds <= 0)
        return;
    const double words = m_book->words[m_section] * std::clamp(fraction, 0.0, 1.0);
    // A screen too short to have been read, or one left open while away,
    // says nothing about the reader's pace.
    if (words < 40 || seconds < 4 || seconds > 300)
        return;
    // Nor does a screen turned faster than anyone reads: a page leafed past
    // in ten seconds would otherwise take minutes off the time left.
    const double pace = words / seconds * 60;
    if (pace < 60 || pace > 700)
        return;
    // Moves a tenth of the way each screen, so one slow page doesn't swing it.
    m_wordsPerMinute = std::clamp(m_wordsPerMinute * 0.9 + pace * 0.1, 80.0, 900.0);
    emit positionChanged();
    scheduleSave();
}

void Backend::noteTimeRead(double seconds) {
    if (!m_book || seconds < 2)
        return;
    const QString today = QDate::currentDate().toString(Qt::ISODate);
    m_readingDays[today] += std::min(seconds, 300.0);
    // A year and a little is all the counts ask for.
    while (m_readingDays.size() > 400)
        m_readingDays.erase(m_readingDays.begin());
    emit statsChanged();
    scheduleSave();
}

QVariantMap Backend::readingStats() const {
    const QDate today = QDate::currentDate();
    double week = 0;
    for (int day = 0; day < 7; ++day)
        week += m_readingDays.value(today.addDays(-day).toString(Qt::ISODate));
    int finished = 0;
    for (const Entry &entry : m_library)
        if (entry.finished && entry.finishedAt > 0
            && QDateTime::fromMSecsSinceEpoch(entry.finishedAt).date().year() == today.year())
            ++finished;
    return {{"today", int(m_readingDays.value(today.toString(Qt::ISODate)) / 60)},
            {"week", int(week / 60)},
            {"finishedThisYear", finished}};
}

void Backend::setProgressShows(const QString &shows) {
    if (shows == m_progressShows || !progressModes().contains(shows))
        return;
    m_progressShows = shows;
    emit settingsChanged();
    scheduleSave();
}

void Backend::setPosition(double position) {
    position = std::clamp(position, 0.0, 1.0);
    if (qFuzzyCompare(1 + position, 1 + m_position))
        return;
    m_position = position;
    emit positionChanged();
    remember();
}

void Backend::setTarget(int target) {
    if (target == m_target)
        return;
    m_target = target;
    emit targetChanged();
}

void Backend::setReadingWidth(int width) {
    if (width == m_readingWidth)
        return;
    m_readingWidth = width;
    emit readingWidthChanged();
    updateText();
}

void Backend::setReadingSize(int size) {
    if (size == m_readingSize || size <= 0)
        return;
    m_readingSize = size;
    emit readingWidthChanged();
    updateText();
}

void Backend::setTextScale(double scale) {
    scale = std::clamp(scale, 0.8, 4.0);
    if (qFuzzyCompare(scale, m_textScale))
        return;
    m_textScale = scale;
    emit settingsChanged();
    scheduleSave();
}

void Backend::setTintPages(bool tint) {
    bool &kept = m_book && m_book->kind == Book::Kind::Comic ? m_tintComics : m_tintPages;
    if (tint == kept)
        return;
    kept = tint;
    emit tintChanged();
    scheduleSave();
}

void Backend::setTransition(const QString &transition) {
    if (transition == m_transition || !transitions().contains(transition))
        return;
    m_transition = transition;
    emit settingsChanged();
    scheduleSave();
}

void Backend::setChoice(QString *setting, const QString &value, const QStringList &choices) {
    if (value == *setting || !choices.contains(value))
        return;
    *setting = value;
    emit settingsChanged();
    scheduleSave();
}

void Backend::setShelfHeight(double height) {
    height = height > 0 ? std::clamp(height, 40.0, 8000.0) : 0;
    if (height == m_shelfHeight)
        return;
    m_shelfHeight = height;
    emit settingsChanged();
    scheduleSave();
}

void Backend::setLibraryHidden(const QStringList &hidden) {
    // Only the types there are, each once, in their own order.
    QStringList kept;
    for (const QString &type : libraryTypes())
        if (hidden.contains(type))
            kept << type;
    if (kept == m_libraryHidden)
        return;
    m_libraryHidden = kept;
    emit settingsChanged();
    scheduleSave();
}

bool Backend::isTypeface(const QString &value) {
    return typefaces().contains(value) || (!value.isEmpty() && QFontDatabase::hasFamily(value));
}

QString Backend::typefaceFamily() const {
    // Noto comes with Omarchy; elsewhere fontconfig finds the nearest.
    return m_typeface == "serif" ? "Noto Serif" : m_typeface == "sans" ? "Noto Sans" : m_typeface;
}

// Whether a font has the letters of a script Qt has no name for, and so
// tells from one of symbols by nothing but its characters.
static bool hasLetters(const QString &family) {
    // A letter each of the scripts written today, as Unicode lists them.
    static constexpr char32_t letters[] = {
        0x0A95, 0x0A15, 0x0B15, 0x0787, 0x0712, 0x07CA, 0x0840, 0x0800, // Gujarati, Gurmukhi, Odia, Thaana, Syriac, N'Ko, Mandaic, Samaritan
        0x1200, 0x13A0, 0x1401, 0x1820, 0x2D30, 0x2C80, 0x3105, 0xA000, // Ethiopic, Cherokee, Syllabics, Mongolian, Tifinagh, Coptic, Bopomofo, Yi
        0x1703, 0x1723, 0x1743, 0x1763, 0x1900, 0x1950, 0x1980, 0x1A00, // Tagalog, Hanunoo, Buhid, Tagbanwa, Limbu, Tai Le, New Tai Lue, Buginese
        0x1A20, 0x1B05, 0x1B83, 0x1BC0, 0x1C00, 0x1C5A, 0xA4D0, 0xA500, // Tai Tham, Balinese, Sundanese, Batak, Lepcha, Ol Chiki, Lisu, Vai
        0xA6A0, 0xA800, 0xA882, 0xA90A, 0xA930, 0xA984, 0xAA00, 0xAA80, // Bamum, Syloti Nagri, Saurashtra, Kayah Li, Rejang, Javanese, Cham, Tai Viet
        0xABC0, 0x104B0, 0x10D00, 0x110D0, 0x11103, 0x11400, 0x118A0,   // Meetei Mayek, Osage, Rohingya, Sora Sompeng, Chakma, Newa, Warang Citi
        0x16A40, 0x16B00, 0x16F00, 0x1E100, 0x1E2C0, 0x1E800, 0x1E900,  // Mro, Pahawh Hmong, Miao, Nyiakeng, Wancho, Mende, Adlam
    };
    const QRawFont font = QRawFont::fromFont(QFont(family));
    return font.isValid() && std::any_of(std::begin(letters), std::end(letters),
                                         [&](char32_t letter) { return font.supportsCharacter(uint(letter)); });
}

QStringList Backend::fontFamilies() const {
    QStringList families;
    for (const QString &family : QFontDatabase::families()) {
        // Not the bitmap fonts, which don't scale, nor those of symbols alone.
        if (QFontDatabase::isPrivateFamily(family) || !QFontDatabase::isSmoothlyScalable(family))
            continue;
        const auto systems = QFontDatabase::writingSystems(family);
        if (std::any_of(systems.begin(), systems.end(), [](auto system) { return system != QFontDatabase::Symbol; })
            || hasLetters(family))
            families << family;
    }
    families.sort(Qt::CaseInsensitive);
    return families;
}

void Backend::setTypeface(const QString &typeface) {
    if (typeface == m_typeface || !isTypeface(typeface))
        return;
    m_typeface = typeface;
    emit settingsChanged();
    scheduleSave();
}

void Backend::setLineSpacing(const QString &spacing) {
    if (spacing == m_lineSpacing || !lineSpacings().contains(spacing))
        return;
    m_lineSpacing = spacing;
    emit settingsChanged();
    scheduleSave();
}

void Backend::setColumnWidth(const QString &width) {
    if (width == m_columnWidth || !columnWidths().contains(width))
        return;
    m_columnWidth = width;
    emit settingsChanged();
    scheduleSave();
}

void Backend::setJustify(bool justify) {
    if (justify == m_justify)
        return;
    m_justify = justify;
    emit settingsChanged();
    scheduleSave();
}

// Page turns, progress, links and search must agree on which pages are
// visible. A wide drawing stands alone, as does a page read panel by panel.
int Backend::pageStep(int page) const {
    if (!paged() || !m_spread || m_panelView || page < 0 || page + 1 >= sectionCount())
        return 1;
    const double wide = m_book->usualAspect * 1.5;
    return wide > 0 && (m_book->aspects[page] > wide || m_book->aspects[page + 1] > wide) ? 1 : 2;
}

void Backend::setSpread(bool spread) {
    if (spread == m_spread)
        return;
    m_spread = spread;
    emit settingsChanged();
    updateSpread();
    scheduleSave();
}

void Backend::setFacingPages(bool facing) {
    if (facing == m_facingPages)
        return;
    m_facingPages = facing;
    emit settingsChanged();
    scheduleSave();
}

void Backend::setPanelView(bool enabled) {
    if (!paged() || enabled == m_panelView)
        return;
    m_panelView = enabled;
    updateSpread();
}

void Backend::updateSpread() {
    if (!paged())
        return;
    updateLinks();
    emit sectionChanged();
    emit hitChanged();
    emit positionChanged();
    remember();
}

void Backend::setInk(const QColor &ink) {
    if (ink == m_ink)
        return;
    m_ink = ink;
    updateText();
}

void Backend::updateText() {
    QString text;
    if (m_book && !m_book->paged() && m_section < m_book->sections.size()) {
        text = m_book->sections[m_section];
        if (m_book->kind == Book::Kind::Epub)
            text = Styling::sized(Book::withInk(Book::fitImages(text, m_readingWidth), m_ink), m_readingSize);
    }
    if (text != m_text) {
        emit textAboutToChange();
        m_text = text;
        emit textChanged();
    }
}

void Backend::updateLinks() {
    m_links.clear();
    if (!m_book || m_book->kind != Book::Kind::Pdf)
        return;
    const int last = m_section + step() - 1;
    for (int page = m_section; page <= last; ++page) {
        for (const PageLink &link : m_book->pageLinks(page)) {
            QVariantMap map = area(page, link.rect);
            map.insert("target", link.page);
            map.insert("url", link.url);
            m_links << map;
        }
    }
}

void Backend::openUrl(const QUrl &url) {
    if (!url.isLocalFile()) {
        setProblem(Problem::Unsupported, url.fileName());
        return;
    }
    openFile(url.toLocalFile());
}

void Backend::openFile(const QString &path, const QString &password) {
    const int generation = ++m_generation;
    const int id = m_nextId++;
    if (!m_loading) {
        m_loading = true;
        emit loadingChanged();
    }
    // A large book takes a moment to unpack; the window stays responsive.
    auto *watcher = new QFutureWatcher<Loaded>(this);
    connect(watcher, &QFutureWatcher<Loaded>::finished, this, [this, watcher, generation, path] {
        loaded(generation, path, watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([path, id, password] {
        Loaded result;
        result.book = Book::load(path, id, &result.error, password);
        return result;
    }));
}

void Backend::holdOpening(bool hold) {
    m_holding = hold;
    if (!hold && m_held) {
        const Held held = *m_held;
        m_held.reset();
        loaded(held.generation, held.path, held.result);
    }
}

void Backend::holdContents(bool hold) {
    m_contentsHeld = hold;
    if (!hold && m_contentsWaiting) {
        m_contentsWaiting = false;
        emit tocChanged();
    }
}

void Backend::loaded(int generation, const QString &path, const Loaded &result) {
    // Only the most recent request counts; an earlier one finishing late is dropped.
    if (generation != m_generation)
        return;
    if (m_holding) {
        m_held = Held{generation, path, result};
        return;
    }
    m_loading = false;
    emit loadingChanged();
    if (!result.book) {
        if (result.error == Book::Error::Locked || result.error == Book::Error::WrongPassword) {
            // Asked for in the window; never kept, so a locked file asks each time.
            m_passwordPath = path;
            m_passwordWrong = result.error == Book::Error::WrongPassword;
            if (m_problem != Problem::LibraryUnreadable)
                setProblem(Problem::None);
            emit passwordChanged();
            return;
        }
        switch (result.error) {
        case Book::Error::Missing: setProblem(Problem::Missing, path); break;
        case Book::Error::Unsupported: setProblem(Problem::Unsupported, path); break;
        case Book::Error::Empty: setProblem(Problem::Empty, path); break;
        case Book::Error::Protected: setProblem(Problem::Protected, path); break;
        default: setProblem(Problem::Unreadable, path); break;
        }
        return;
    }
    // Opening a book from the command line must leave the startup warning
    // visible until the reader dismisses it or another error replaces it.
    if (m_problem != Problem::LibraryUnreadable)
        setProblem(Problem::None);
    cancelPassword();
    clearSearch();
    if (m_saveTimer.isActive())
        save();

    m_book = result.book;
    m_panelView = false;
    m_openings.clear();
    m_contentsWaiting = false;
    m_open->set(m_book);
    m_section = 0;
    m_position = 0;
    m_character = -1;
    m_characterEnd = -1;
    QList<Entry::Bookmark> bookmarks;
    QList<Highlight> highlights;
    bool finished = false;
    qint64 finishedAt = 0;
    int rightToLeft = -1;
    qint64 added = 0;
    QString calibre;
    QString tone, toneOf;
    double edge = -1, edgeSpread = 0;
    const auto it = std::find_if(m_library.begin(), m_library.end(),
                                 [&](const Entry &entry) { return entry.path == m_book->path; });
    // Its length as the open book counts it.
    if (it != m_library.end()) {
        m_section = std::clamp(it->section, 0, m_book->sectionCount() - 1);
        m_position = it->position;
        bookmarks = it->bookmarks;
        highlights = it->highlights;
        finished = it->finished;
        finishedAt = it->finishedAt;
        rightToLeft = it->rightToLeft;
        added = it->added;
        tone = it->tone;
        toneOf = it->toneOf;
        edge = it->edge;
        edgeSpread = it->edgeSpread;
        // Opened from calibre before: still called what calibre calls it.
        calibre = it->calibre;
        if (!calibre.isEmpty()) {
            m_book->title = it->title;
            m_book->author = it->author;
        }
        m_library.erase(it);
    }
    for (const Calibre::Item &item : m_calibre.items())
        if (item.path == m_book->path || item.files.contains(m_book->path)) {
            calibre = item.uuid;
            m_book->title = item.title;
            if (!item.author.isEmpty())
                m_book->author = item.author;
            break;
        }
    const QString stamp = fileStamp(m_book->path);
    m_library.prepend(Entry{m_book->path, m_book->title, m_book->author, m_book->kindName(), m_section,
                            m_book->sectionCount(), m_position, QDateTime::currentMSecsSinceEpoch(), progress(),
                            bookmarks, highlights, finished, finishedAt, rightToLeft, added, false, tone, toneOf,
                            // Its series as the book just read says, for this version of its file.
                            m_book->series, m_book->seriesIndex, stamp, m_book->length(), stamp});
    m_library.first().edge = edge;
    m_library.first().edgeSpread = edgeSpread;
    m_library.first().calibre = calibre;
    if (m_book->encrypted)
        m_library.first().encryptedOf = stamp;
    // Enough to find any recent book again without the list becoming an
    // archive; books in a watched folder stay whatever their age, and so
    // does one with highlights or bookmarks, which would go with it.
    int opened = 0;
    for (qsizetype i = 0; i < m_library.size(); ++i)
        if (m_library[i].opened > 0 && ++opened > maxOpened && m_library[i].added == 0
            && m_library[i].highlights.isEmpty() && m_library[i].bookmarks.isEmpty())
            m_library.removeAt(i--);
    saveCover(m_book);
    // Ready for a search before one is asked for; and, from the same text,
    // what each chapter named only by its number begins with, for the
    // contents. Only where the section begins with the chapter: shared with
    // the parts it is in, their headings come first and are passed over;
    // starting partway through, or shared with another chapter, it would
    // show another's words.
    // A paged book's pages are pictures, read again for their words one by
    // one, and its outline names what it holds.
    QThreadPool::globalInstance()->start([book = m_book, self = QPointer<Backend>(this)] {
        book->preparePlainText();
        if (book->paged())
            return;
        // Where each chapter begins in a file it shares with others, for the
        // footer's label and the contents' pages.
        book->prepareTocOffsets();
        QMetaObject::invokeMethod(qApp, [self, book] {
            if (!self || self->m_book != book)
                return;
            self->m_chapter = self->tocIndex();
            emit self->chapterChanged();
            emit self->positionChanged();
            if (self->m_contentsHeld)
                self->m_contentsWaiting = true;
            else
                emit self->tocChanged();
        }, Qt::QueuedConnection);
        const QList<TocEntry> &toc = book->toc;
        const auto beginsSection = [&toc](int i) {
            if (!toc[i].fragment.isEmpty())
                return false;
            int depth = toc[i].depth;
            for (int j = i - 1; j >= 0 && toc[j].section == toc[i].section; --j) {
                if (toc[j].depth >= depth)
                    return false;
                depth = toc[j].depth;
            }
            return i + 1 >= toc.size() || toc[i + 1].section != toc[i].section;
        };
        QStringList openings;
        bool any = false;
        for (int i = 0; i < toc.size(); ++i) {
            const TocEntry &entry = toc[i];
            if (!beginsSection(i) || bareNumber(entry.title).isEmpty()) {
                openings << QString();
                continue;
            }
            // The headings of the parts it shares its section with come first.
            QStringList headings;
            for (int j = i - 1; j >= 0 && toc[j].section == entry.section; --j)
                headings << toc[j].title;
            openings << openingWords(book->plainText(entry.section), headings);
            any = any || !openings.last().isEmpty();
        }
        if (any)
            QMetaObject::invokeMethod(qApp, [self, book, openings] {
                if (self && self->m_book == book) {
                    self->m_openings = openings;
                    if (self->m_contentsHeld)
                        self->m_contentsWaiting = true;
                    else
                        emit self->tocChanged();
                }
            }, Qt::QueuedConnection);
    }, -1);
    scheduleSave();

    setTarget(-1);
    updateLinks();
    m_back.clear();
    m_forward.clear();
    emit historyChanged();
    emit bookmarksChanged();
    emit highlightsChanged();
    m_panels.clear();
    m_panelsAsked.clear();
    m_contentBoxes.clear();
    emit bookChanged();
    updateText();
    emit sectionChanged();
    emit positionChanged();
    libraryEdited();
    countPages();
}

void Backend::openRecent(int index) {
    if (index >= 0 && index < m_library.size())
        openFile(m_library[index].path);
}

void Backend::forgetPath(const QString &path) {
    const auto it = std::find_if(m_library.begin(), m_library.end(), [&](const Entry &e) { return e.path == path; });
    if (it == m_library.end())
        return;
    m_forgotten = *it;
    m_forgottenAt = it - m_library.begin();
    // A book in a watched folder would come straight back: it is hidden instead.
    const bool watched = std::any_of(m_folders.begin(), m_folders.end(), [&](const QString &folder) {
        return path.startsWith(QDir::cleanPath(folder) + '/');
    });
    if (watched && QFileInfo::exists(path))
        *it = Entry{path, it->title, it->author, it->kind, 0, it->sections, 0, 0, -1, {}, {}, false, 0, -1, it->added, true,
                    {}, {}, {}, 0, {}, 0, {}};
    else
        m_library.erase(it);
    libraryEdited();
    scheduleSave();
}

void Backend::unforget() {
    if (!m_forgotten)
        return;
    Entry entry = *std::exchange(m_forgotten, std::nullopt);
    // Hidden in its watched folder, or found there again since, it is still
    // listed: it takes that one's place, as it was before.
    const auto it = std::find_if(m_library.begin(), m_library.end(), [&](const Entry &e) { return e.path == entry.path; });
    if (it != m_library.end())
        *it = entry;
    else
        m_library.insert(std::min(m_forgottenAt, m_library.size()), entry);
    emit statsChanged();
    libraryEdited();
    scheduleSave();
}

void Backend::setFinished(const QString &path, bool finished) {
    for (Entry &entry : m_library)
        if (entry.path == path && entry.finished != finished) {
            entry.finished = finished;
            entry.finishedAt = finished ? QDateTime::currentMSecsSinceEpoch() : 0;
            emit statsChanged();
            libraryEdited();
            scheduleSave();
        }
}

double Backend::coverAspect(const QString &file) const {
    const QString name = QFileInfo(file).fileName();
    if (const auto it = m_coverAspect.constFind(name); it != m_coverAspect.cend())
        return *it;
    if (!QFileInfo::exists(file))
        return 0;
    const QSize size = QImageReader(file).size();
    const double aspect = size.isValid() && size.height() > 0 ? double(size.width()) / size.height() : 0;
    m_coverAspect.insert(name, aspect);
    return aspect;
}

QString Backend::coverFile(const QString &path, const QString &kind) const {
    const QFileInfo info(path);
    // A changed file is a new cover.
    const QByteArray key = path.toUtf8() + '|' + QByteArray::number(info.size()) + '|'
                           + QByteArray::number(info.lastModified().toMSecsSinceEpoch());
    // Older releases cached even password-protected pages. Only show a PDF
    // thumbnail after the book has been checked by this version.
    const QString prefix = kind == "pdf" ? "pdf-" : "";
    return m_coverDirectory + '/' + prefix + QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex() + ".jpg";
}


void Backend::saveCover(const std::shared_ptr<Book> &book) {
    if (book->encrypted) {
        QFile::remove(coverFile(book->path));
        return;
    }
    const QString file = coverFile(book->path, book->kindName());
    if (QFileInfo::exists(file))
        return;
    m_coverTried.insert(book->path, fileStamp(book->path));
    auto *watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher] {
        watcher->deleteLater();
        if (watcher->result()) {
            libraryEdited();
            fillTones();
        }
    });
    const QString directory = m_coverDirectory;
    watcher->setFuture(QtConcurrent::run([book, file, directory] {
        const QImage cover = book->cover(coverHeight);
        if (cover.isNull())
            return false;
        QDir().mkpath(directory);
        QSaveFile out(file);
        out.setDirectWriteFallback(false);
        return out.open(QIODevice::WriteOnly) && cover.convertToFormat(QImage::Format_RGB32).save(&out, "JPG", 85)
               && out.commit();
    }));
}

// One book at a time, in the background: a book listed without a cover is
// read for it, and for its title and author when it was never opened. Closing
// the window doesn't wait for this, as Omarchy's apps wait for work that
// matters: a cover or title it didn't get to is found again next time, and a
// large library could keep a windowless Omaread running for minutes.
void Backend::fillCovers() {
    if (m_coverBusy)
        return;
    // A book without its cover, or one never read for its title and the
    // rest: its cover may be here from before, from a library since begun
    // again, and its title still only its file's name.
    const auto it = std::find_if(m_library.begin(), m_library.end(), [&](const Entry &entry) {
        if (entry.hidden || !QFileInfo::exists(entry.path))
            return false;
        const QString stamp = fileStamp(entry.path);
        if (entry.encryptedOf == stamp && !QFileInfo::exists(coverFile(entry.path)))
            return false;
        return m_coverTried.value(entry.path) != stamp
               && (!QFileInfo::exists(coverFile(entry.path, entry.kind)) || (entry.opened == 0 && entry.sections == 0));
    });
    if (it == m_library.end()) {
        // A file tried while it was still changing, as one downloading is:
        // look again in a moment, until it has been still for a while.
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        for (auto tried = m_coverTried.cbegin(); tried != m_coverTried.cend(); ++tried)
            if (!QFileInfo::exists(coverFile(tried.key()))
                && !QFileInfo::exists(coverFile(tried.key(), "pdf"))
                && now - QFileInfo(tried.key()).lastModified().toMSecsSinceEpoch() < 30000) {
                m_coverRetry.start();
                break;
            }
        fillTones();
        fillSeries();
        fillLengths();
        return;
    }
    const QString path = it->path, file = coverFile(path, it->kind), directory = m_coverDirectory;
    const QString legacy = coverFile(path), stamp = fileStamp(path);
    m_coverTried.insert(path, stamp);
    m_coverBusy = true;
    struct Found {
        QString title, author, kind;
        int sections = 0;
        qint64 length = 0;
        bool encrypted = false;
    };
    auto *watcher = new QFutureWatcher<Found>(this);
    connect(watcher, &QFutureWatcher<Found>::finished, this, [this, watcher, path, stamp] {
        watcher->deleteLater();
        m_coverBusy = false;
        const Found found = watcher->result();
        for (Entry &entry : m_library) {
            if (entry.path != path || fileStamp(path) != stamp)
                continue;
            if (found.encrypted) {
                entry.encryptedOf = stamp;
                scheduleSave();
            }
            if (entry.opened == 0 && !found.title.isEmpty()) {
                entry.title = found.title;
                entry.author = found.author;
                entry.kind = found.kind;
                entry.sections = found.sections;
                entry.length = found.length;
                entry.lengthOf = stamp;
                scheduleSave();
            }
            break;
        }
        libraryFilled();
        fillCovers();
    });
    watcher->setFuture(QtConcurrent::run([path, file, legacy, directory] {
        Found found;
        Book::Error error = Book::Error::None;
        const auto book = Book::load(path, 0, &error);
        if (book)
            found = {book->title, book->author, book->kindName(), book->sectionCount(), book->length(), book->encrypted};
        else
            found.encrypted = error == Book::Error::Locked;
        if (found.encrypted) {
            QFile::remove(legacy);
            return found;
        }
        if (!book)
            return found;
        if (file != legacy && QFileInfo::exists(legacy))
            QFile::rename(legacy, file);
        if (QFileInfo::exists(file))
            return found;
        const QImage cover = book->cover(coverHeight);
        if (!cover.isNull()) {
            QDir().mkpath(directory);
            QSaveFile out(file);
            out.setDirectWriteFallback(false);
            if (out.open(QIODevice::WriteOnly) && cover.convertToFormat(QImage::Format_RGB32).save(&out, "JPG", 85))
                out.commit();
        }
        return found;
    }));
}

// A cover's color: the hue most of its colored part is, by how strong it
// is there, as a binder would choose cloth to go with a jacket; or, for a
// cover with little color, its plain average.
static QColor coverTone(const QImage &cover) {
    const QImage small = cover.scaled(24, 36, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_RGB32);
    constexpr int buckets = 12;
    double weight[buckets] = {}, red[buckets] = {}, green[buckets] = {}, blue[buckets] = {};
    double r = 0, g = 0, b = 0, colored = 0;
    const int count = small.width() * small.height();
    for (int y = 0; y < small.height(); ++y)
        for (int x = 0; x < small.width(); ++x) {
            const QColor c = QColor::fromRgb(small.pixel(x, y));
            r += c.redF(), g += c.greenF(), b += c.blueF();
            float h, s, v;
            c.getHsvF(&h, &s, &v);
            if (h < 0 || s < 0.2f || v < 0.15f || v > 0.97f)
                continue;
            const int k = std::min(buckets - 1, int(h * buckets));
            const double w = s * v;
            weight[k] += w, red[k] += c.redF() * w, green[k] += c.greenF() * w, blue[k] += c.blueF() * w;
            colored += w;
        }
    if (count == 0)
        return {};
    if (colored < count * 0.06)
        return QColor::fromRgbF(r / count, g / count, b / count);
    int best = 0;
    double bestWeight = -1;
    for (int k = 0; k < buckets; ++k) {
        const double w = weight[(k + buckets - 1) % buckets] + weight[k] + weight[(k + 1) % buckets];
        if (w > bestWeight)
            best = k, bestWeight = w;
    }
    double tr = 0, tg = 0, tb = 0;
    for (int k : {(best + buckets - 1) % buckets, best, (best + 1) % buckets})
        tr += red[k], tg += green[k], tb += blue[k];
    return QColor::fromRgbF(tr / bestWeight, tg / bestWeight, tb / bestWeight);
}

// How light a cover is where a spine shows it, and how busy: its left edge,
// above where a cover prints its title, as the shelf draws it.
static std::pair<double, double> coverEdge(const QImage &cover) {
    const int w = std::max(1, cover.width() / 10), h = std::max(1, cover.height() * 6 / 10);
    const QImage strip = cover.copy(0, 0, w, h).scaled(4, 24, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_RGB32);
    double sum = 0, squares = 0;
    const int count = strip.width() * strip.height();
    for (int y = 0; y < strip.height(); ++y)
        for (int x = 0; x < strip.width(); ++x) {
            const QRgb c = strip.pixel(x, y);
            const double l = (0.2126 * qRed(c) + 0.7152 * qGreen(c) + 0.0722 * qBlue(c)) / 255.0;
            sum += l, squares += l * l;
        }
    const double mean = sum / count;
    return {mean, std::sqrt(std::max(0.0, squares / count - mean * mean))};
}

// The colors of the covers saved since they were last looked at, all in one
// pass off the window's thread.
void Backend::fillTones() {
    if (m_toneBusy)
        return;
    QList<std::pair<QString, QString>> wanted;
    for (const Entry &entry : std::as_const(m_library)) {
        const QString file = coverFile(entry.path, entry.kind);
        if ((entry.toneOf != QFileInfo(file).fileName() || entry.edge < 0) && !m_toneTried.contains(file)
            && QFileInfo::exists(file))
            wanted.append({entry.path, file});
    }
    if (wanted.isEmpty())
        return;
    for (const auto &[path, file] : std::as_const(wanted))
        m_toneTried.insert(file);
    m_toneBusy = true;
    using Found = QList<std::tuple<QString, QString, QString, std::pair<double, double>>>;
    auto *watcher = new QFutureWatcher<Found>(this);
    connect(watcher, &QFutureWatcher<Found>::finished, this, [this, watcher] {
        watcher->deleteLater();
        m_toneBusy = false;
        bool changed = false;
        for (const auto &[path, file, tone, edge] : watcher->result())
            for (Entry &entry : m_library)
                if (entry.path == path && coverFile(path, entry.kind) == file) {
                    entry.tone = tone;
                    entry.edge = edge.first;
                    entry.edgeSpread = edge.second;
                    entry.toneOf = QFileInfo(file).fileName();
                    changed = true;
                }
        if (changed) {
            scheduleSave();
            libraryFilled();
        }
        fillTones();
    });
    watcher->setFuture(QtConcurrent::run([wanted] {
        Found found;
        for (const auto &[path, file] : wanted) {
            const QImage image(file);
            const QColor tone = image.isNull() ? QColor() : coverTone(image);
            found.append({path, file, tone.isValid() ? tone.name() : QString(), image.isNull() ? std::pair{0.3, 0.0} : coverEdge(image)});
        }
        return found;
    }));
}

// Every book's length, counted once for each version of its file: a book
// at a time, as reading one whole is the work of a moment or two.
void Backend::fillLengths() {
    if (m_lengthBusy)
        return;
    const auto it = std::find_if(m_library.cbegin(), m_library.cend(), [&](const Entry &entry) {
        if (entry.hidden || !QFileInfo::exists(entry.path))
            return false;
        const QString stamp = fileStamp(entry.path);
        return entry.lengthOf != stamp && entry.encryptedOf != stamp && !m_lengthTried.contains(entry.path + '|' + stamp);
    });
    if (it == m_library.cend())
        return;
    const QString path = it->path, stamp = fileStamp(path);
    m_lengthTried.insert(path + '|' + stamp);
    m_lengthBusy = true;
    auto *watcher = new QFutureWatcher<qint64>(this);
    connect(watcher, &QFutureWatcher<qint64>::finished, this, [this, watcher, path, stamp] {
        watcher->deleteLater();
        m_lengthBusy = false;
        const qint64 length = watcher->result();
        if (length > 0)
            for (Entry &entry : m_library)
                if (entry.path == path && fileStamp(path) == stamp) {
                    entry.length = length;
                    entry.lengthOf = stamp;
                    scheduleSave();
                    libraryFilled();
                }
        fillLengths();
    });
    watcher->setFuture(QtConcurrent::run([path] {
        Book::Error error = Book::Error::None;
        const auto book = Book::load(path, 0, &error);
        return book ? book->length() : qint64(0);
    }));
}

// Every EPUB's series, read once for each version of its file.
void Backend::fillSeries() {
    if (m_seriesBusy)
        return;
    QList<std::pair<QString, QString>> wanted;
    for (const Entry &entry : std::as_const(m_library))
        if (entry.path.endsWith(".epub", Qt::CaseInsensitive) && QFileInfo::exists(entry.path)
            && entry.seriesOf != fileStamp(entry.path))
            wanted.append({entry.path, fileStamp(entry.path)});
    if (wanted.isEmpty())
        return;
    m_seriesBusy = true;
    using Found = QList<std::tuple<QString, QString, QString, double>>;
    auto *watcher = new QFutureWatcher<Found>(this);
    connect(watcher, &QFutureWatcher<Found>::finished, this, [this, watcher] {
        watcher->deleteLater();
        m_seriesBusy = false;
        for (const auto &[path, stamp, series, index] : watcher->result())
            for (Entry &entry : m_library)
                if (entry.path == path) {
                    entry.series = series;
                    entry.seriesIndex = index;
                    entry.seriesOf = stamp;
                }
        scheduleSave();
        libraryFilled();
    });
    watcher->setFuture(QtConcurrent::run([wanted] {
        Found found;
        for (const auto &[path, stamp] : wanted) {
            QString series;
            double index = 0;
            Book::readSeries(path, &series, &index);
            found.append({path, stamp, series, index});
        }
        return found;
    }));
}

void Backend::setFolders(const QStringList &folders) {
    m_folders = folders;
    scanFolders();
    scheduleSave();
}

// The books in the watched folders: a new one joins the library, not yet
// started, and one gone from there that was never opened leaves it.
void Backend::scanFolders() {
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    QSet<QString> found;
    QStringList watched;
    for (const QString &folder : std::as_const(m_folders)) {
        if (!QFileInfo(folder).isDir()) {
            // ~/Books may first be created while the library is on screen.
            // Watch for it without scanning the rest of the home directory.
            QString parent = QFileInfo(folder).absolutePath();
            while (parent != "/" && !QFileInfo(parent).isDir())
                parent = QFileInfo(parent).absolutePath();
            watched << parent;
            continue;
        }
        watched << folder;
        QDirIterator it(folder, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable,
                        QDirIterator::Subdirectories);
        while (it.hasNext() && found.size() < 5000) {
            const QFileInfo info = it.nextFileInfo();
            if (info.isDir()) {
                if (!info.fileName().startsWith('.'))
                    watched << info.absoluteFilePath();
                continue;
            }
            if (info.fileName().startsWith('.') || !bookSuffixes.contains(info.suffix().toLower()))
                continue;
            found.insert(info.absoluteFilePath());
        }
    }
    watched.removeDuplicates();
    if (!watched.isEmpty())
        m_watcher.addPaths(watched);
    bool changed = false;
    QSet<QString> listed;
    for (const Entry &entry : std::as_const(m_library))
        listed.insert(entry.path);
    for (const QString &path : std::as_const(found)) {
        if (listed.contains(path))
            continue;
        const QFileInfo info(path);
        const QString suffix = info.suffix().toLower();
        m_library << Entry{path, Book::titleFromFileName(path), {}, kindOf(suffix), 0, 0, 0, 0, -1, {}, {}, false, 0, -1,
                           info.birthTime().isValid() ? info.birthTime().toMSecsSinceEpoch()
                                                      : info.lastModified().toMSecsSinceEpoch(), false,
                           {}, {}, {}, 0, {}, 0, {}};
        changed = true;
    }
    const qsizetype before = m_library.size();
    m_library.removeIf([&](const Entry &entry) {
        const bool inFolder = std::any_of(m_folders.begin(), m_folders.end(), [&](const QString &folder) {
            return entry.path.startsWith(QDir::cleanPath(folder) + '/');
        });
        return inFolder && entry.opened == 0 && !found.contains(entry.path);
    });
    changed = changed || m_library.size() != before;
    if (changed) {
        libraryEdited();
        scheduleSave();
        fillCovers();
    }
    // What's new there may be a book calibre has renamed.
    seekMoved();
}

void Backend::forget(int index) {
    if (index < 0 || index >= m_library.size())
        return;
    m_library.removeAt(index);
    libraryEdited();
    scheduleSave();
}

void Backend::pickFile() {
    m_picker->openDocument();
}

void Backend::close() {
    if (!m_book)
        return;
    save();
    clearSearch();
    m_book.reset();
    m_panelView = false;
    m_open->set(nullptr);
    m_section = 0;
    m_position = 0;
    m_character = -1;
    m_characterEnd = -1;
    setTarget(-1);
    m_links.clear();
    m_back.clear();
    m_forward.clear();
    emit historyChanged();
    emit bookmarksChanged();
    emit highlightsChanged();
    m_panels.clear();
    m_panelsAsked.clear();
    m_contentBoxes.clear();
    emit bookChanged();
    updateText();
    emit sectionChanged();
    emit positionChanged();
    libraryEdited();
    // Calibre may have moved it while it was open.
    followCalibre();
    countPages();
}

void Backend::goTo(int section, double position) {
    if (!m_book)
        return;
    section = std::clamp(section, 0, m_book->sectionCount() - 1);
    position = std::clamp(position, 0.0, 1.0);
    const bool moved = section != m_section;
    m_section = section;
    // Until the window says what the page begins with.
    if (moved)
        m_character = m_characterEnd = -1;
    m_position = position;
    setTarget(-1);
    if (moved) {
        // The window hears of the new section before its text arrives, so the
        // old chapter's scroll, as the new text is laid out, isn't taken for
        // the reader's place in the new one.
        updateLinks();
        emit sectionChanged();
        updateText();
        emit hitChanged();
    }
    emit positionChanged();
    remember();
}

void Backend::goToEntry(int index) {
    if (!m_book || index < 0 || index >= m_book->toc.size())
        return;
    const TocEntry &entry = m_book->toc[index];
    markPlace();
    goTo(entry.section, 0);
    setTarget(m_book->fragmentOffset(entry.section, entry.fragment));
}

QString Backend::note(const QString &link) const {
    if (!m_book || m_book->notes.isEmpty())
        return {};
    QString fragment;
    const int section = m_book->sectionForLink(link, &fragment);
    if (section < 0 || fragment.isEmpty())
        return {};
    const QString html = m_book->notes.value(QString("%1#%2").arg(section).arg(fragment));
    return html.isEmpty() ? QString() : Styling::sized(Book::withInk(html, m_ink), m_readingSize);
}

// The open book's entry in the library, which keeps its bookmarks.
Backend::Entry *Backend::openEntry() {
    return m_book && !m_library.isEmpty() && m_library.first().path == m_book->path ? &m_library.first() : nullptr;
}

QVariantList Backend::bookmarks() const {
    QVariantList list;
    if (!m_book || m_library.isEmpty() || m_library.first().path != m_book->path)
        return list;
    for (const Entry::Bookmark &mark : m_library.first().bookmarks)
        list << QVariantMap{{"section", mark.section}, {"position", mark.position},
                            {"text", mark.text},       {"chapter", chapterLabelFor(mark.section, int(m_book->placeOf(mark)))}};
    return list;
}

bool Backend::rightToLeft() const {
    if (!m_book)
        return false;
    if (!m_library.isEmpty() && m_library.first().path == m_book->path && m_library.first().rightToLeft >= 0)
        return m_library.first().rightToLeft == 1;
    return m_book->rightToLeft;
}

void Backend::setTrimMargins(bool trim) {
    if (trim == m_trimMargins)
        return;
    m_trimMargins = trim;
    emit settingsChanged();
    scheduleSave();
}

QRectF Backend::contentBox(int page) {
    if (!m_book || !m_book->paged())
        return QRectF(0, 0, 1, 1);
    // Drawn small, once a page, as it is first shown.
    if (!m_contentBoxes.contains(page))
        m_contentBoxes.insert(page, m_book->contentBox(page));
    return m_contentBoxes.value(page);
}

QVariantList Backend::panelsOf(int page) {
    QVariantList list;
    if (!m_book || !m_book->paged())
        return list;
    if (m_panels.contains(page)) {
        for (const QRectF &r : m_panels.value(page))
            list << QVariantMap{{"x", r.x()}, {"y", r.y()}, {"width", r.width()}, {"height", r.height()}};
        return list;
    }
    if (m_panelsAsked.contains(page))
        return list;
    m_panelsAsked.insert(page);
    auto *watcher = new QFutureWatcher<QList<QRectF>>(this);
    connect(watcher, &QFutureWatcher<QList<QRectF>>::finished, this, [this, watcher, page, book = m_book] {
        watcher->deleteLater();
        if (book != m_book)
            return;
        m_panels.insert(page, watcher->result());
        ++m_panelsFound;
        emit panelsChanged();
    });
    watcher->setFuture(QtConcurrent::run([book = m_book, page, rtl = rightToLeft()] { return book->panels(page, rtl); }));
    return list;
}

void Backend::setRightToLeft(bool rightToLeft) {
    Entry *entry = openEntry();
    if (!entry || rightToLeft == this->rightToLeft())
        return;
    entry->rightToLeft = rightToLeft ? 1 : 0;
    // Panels are read in the other order now.
    m_panels.clear();
    m_panelsAsked.clear();
    ++m_panelsFound;
    emit panelsChanged();
    emit bookChanged();
    scheduleSave();
}

QVariantList Backend::highlights() const {
    QVariantList list;
    if (!m_book || m_library.isEmpty() || m_library.first().path != m_book->path)
        return list;
    for (const Highlight &h : m_library.first().highlights)
        list << QVariantMap{{"section", h.section}, {"start", h.start},     {"end", h.end},
                            {"text", h.text},       {"note", h.note},       {"color", h.color},
                            {"chapter", chapterLabelFor(h.section, m_book->paged() ? -1 : h.start)},
                            {"x", h.area.x()},      {"y", h.area.y()},      {"width", h.area.width()},
                            {"height", h.area.height()}};
    return list;
}

QVariantList Backend::notebook() const {
    QVariantList list;
    if (!m_book || m_library.isEmpty() || m_library.first().path != m_book->path)
        return list;
    const Entry &entry = m_library.first();
    struct Mark {
        int section;
        double place;
        QVariantMap row;
    };
    QList<Mark> marks;
    for (int i = 0; i < entry.highlights.size(); ++i) {
        const Highlight &h = entry.highlights[i];
        marks << Mark{h.section, m_book->placeOf(h),
                      {{"kind", "highlight"}, {"index", i}, {"section", h.section}, {"text", h.text},
                       {"note", h.note}, {"color", h.color},
                       {"chapter", chapterLabelFor(h.section, m_book->paged() ? -1 : h.start)}}};
    }
    for (int i = 0; i < entry.bookmarks.size(); ++i) {
        const Bookmark &b = entry.bookmarks[i];
        marks << Mark{b.section, m_book->placeOf(b),
                      {{"kind", "bookmark"}, {"index", i}, {"section", b.section}, {"text", b.text},
                       {"note", QString()}, {"color", QString()},
                       {"chapter", m_book->paged() ? tr("Page %1").arg(b.section + 1)
                                                     : chapterLabelFor(b.section, int(m_book->placeOf(b)))}}};
    }
    // A bookmark marks where a page starts, so it goes ahead of what's at the same place.
    std::stable_sort(marks.begin(), marks.end(), [](const Mark &x, const Mark &y) {
        const bool a = x.row.value("kind") == "bookmark", b = y.row.value("kind") == "bookmark";
        return std::tuple(x.section, x.place, !a) < std::tuple(y.section, y.place, !b);
    });
    for (const Mark &mark : std::as_const(marks))
        list << mark.row;
    return list;
}

int Backend::addHighlight(int start, int end, const QString &text, const QString &color) {
    Entry *entry = openEntry();
    if (!m_canSave || !entry || end <= start || !highlightColors().contains(color))
        return -1;
    m_removals.clear();
    auto &marks = entry->highlights;
    const QString all = m_book->plainText(m_section);
    // Whether nothing but spaces on one line parts two places in the text.
    const auto meet = [&all](int from, int to) {
        return from <= to && to <= all.size()
            && std::all_of(all.cbegin() + from, all.cbegin() + to, [](QChar c) { return c.isSpace() && c != '\n'; });
    };
    // What it overlaps becomes part of it, and passes on its note. So does one
    // of its own color that it carries on from, as into the next sentence.
    int first = start, last = end;
    QStringList notes;
    marks.removeIf([&](const Highlight &h) {
        if (h.section != m_section || !h.area.isEmpty())
            return false;
        const bool overlaps = h.start < end && start < h.end;
        if (!overlaps && (h.color != color || !(meet(h.end, start) || meet(end, h.start))))
            return false;
        first = std::min(first, h.start);
        last = std::max(last, h.end);
        if (!h.note.trimmed().isEmpty())
            notes << h.note.trimmed();
        return true;
    });
    const QString words = first == start && last == end ? text : all.mid(first, last - first);
    marks << Highlight{m_section, first, last, words.trimmed(), notes.join("\n\n"), color, {}};
    std::sort(marks.begin(), marks.end(), [](const Highlight &a, const Highlight &b) {
        return std::tie(a.section, a.start) < std::tie(b.section, b.start);
    });
    emit highlightsChanged();
    scheduleSave();
    return highlightAt(start);
}

int Backend::addPageHighlight(int page, double x, double y, double width, double height, const QString &color) {
    Entry *entry = openEntry();
    QRectF area(x, y, width, height);
    if (!m_canSave || !entry || !m_book || !m_book->paged() || area.isEmpty() || !highlightColors().contains(color))
        return -1;
    m_removals.clear();
    auto &marks = entry->highlights;
    // What it overlaps on the page becomes part of it, and passes on its note.
    // Grown to take one in, it can reach another, so it looks again until none is left.
    QStringList notes;
    const auto takeIn = [&](const Highlight &h) {
        if (h.section != page || !h.area.intersects(area))
            return false;
        area = area.united(h.area);
        if (!h.note.trimmed().isEmpty())
            notes << h.note.trimmed();
        return true;
    };
    while (marks.removeIf(takeIn) > 0) {}
    marks << Highlight{page, 0, 0, m_book->pageText(page, area).simplified(), notes.join("\n\n"), color, area};
    std::sort(marks.begin(), marks.end(), [](const Highlight &a, const Highlight &b) {
        return std::make_tuple(a.section, a.start, a.area.top()) < std::make_tuple(b.section, b.start, b.area.top());
    });
    emit highlightsChanged();
    scheduleSave();
    return pageHighlightAt(page, area.center().x(), area.center().y());
}

int Backend::pageHighlightAt(int page, double x, double y) const {
    if (!m_book || m_library.isEmpty() || m_library.first().path != m_book->path)
        return -1;
    const auto &marks = m_library.first().highlights;
    for (int i = 0; i < marks.size(); ++i)
        if (marks[i].section == page && marks[i].area.contains(QPointF(x, y)))
            return i;
    return -1;
}

QString Backend::pageText(int page, double x, double y, double width, double height) const {
    return m_book ? m_book->pageText(page, QRectF(x, y, width, height)).simplified() : QString();
}

int Backend::highlightAt(int position) const {
    if (!m_book || m_library.isEmpty() || m_library.first().path != m_book->path)
        return -1;
    const auto &marks = m_library.first().highlights;
    for (int i = 0; i < marks.size(); ++i)
        if (marks[i].section == m_section && marks[i].area.isEmpty() && marks[i].start <= position && position < marks[i].end)
            return i;
    return -1;
}

void Backend::setHighlightColor(int index, const QString &color) {
    Entry *entry = openEntry();
    if (!m_canSave || !entry || index < 0 || index >= entry->highlights.size() || !highlightColors().contains(color))
        return;
    entry->highlights[index].color = color;
    emit highlightsChanged();
    scheduleSave();
}

void Backend::setHighlightNote(int index, const QString &note) {
    Entry *entry = openEntry();
    if (!m_canSave || !entry || index < 0 || index >= entry->highlights.size())
        return;
    m_removals.clear();
    entry->highlights[index].note = note.trimmed();
    emit highlightsChanged();
    scheduleSave();
}

void Backend::removeNote(int index) {
    Entry *entry = openEntry();
    if (!m_canSave || !entry || index < 0 || index >= entry->highlights.size())
        return;
    QString &note = entry->highlights[index].note;
    if (note.isEmpty())
        return;
    m_removals.append({index, note});
    note.clear();
    emit highlightsChanged();
    scheduleSave();
}

void Backend::removeHighlight(int index) {
    Entry *entry = openEntry();
    if (!m_canSave || !entry || index < 0 || index >= entry->highlights.size())
        return;
    m_removals.append({index, entry->highlights.takeAt(index)});
    emit highlightsChanged();
    scheduleSave();
}

void Backend::undoRemoval() {
    Entry *entry = openEntry();
    if (!m_canSave || !entry || m_removals.isEmpty())
        return;
    const Removal last = m_removals.takeLast();
    if (auto *bookmark = std::get_if<Bookmark>(&last.removed)) {
        entry->bookmarks.insert(last.index, *bookmark);
        emit bookmarksChanged();
    } else {
        if (auto *highlight = std::get_if<Highlight>(&last.removed))
            entry->highlights.insert(last.index, *highlight);
        else
            entry->highlights[last.index].note = std::get<QString>(last.removed);
        emit highlightsChanged();
    }
    scheduleSave();
}

void Backend::clearRemovals() {
    if (m_removals.isEmpty())
        return;
    m_removals.clear();
    emit notebookChanged();
}

void Backend::goToHighlight(int index) {
    const Entry *entry = openEntry();
    if (!entry || index < 0 || index >= entry->highlights.size())
        return;
    const Highlight mark = entry->highlights[index];
    markPlace();
    goTo(mark.section, 0);
    setTarget(mark.start);
}

void Backend::paintHighlights(QQuickTextDocument *document, const QVariantMap &colors, const QVariantMap &inks,
                              const QColor &link) const {
    QTextDocument *text = document ? document->textDocument() : nullptr;
    if (!text || !m_book)
        return;
    // Painted with a mark of its own, so the old paint can be taken off
    // without touching the book's own formatting.
    constexpr int painted = QTextFormat::UserProperty + 10;
    // And the words given an ink of their own over it, to take that off too.
    constexpr int inked = QTextFormat::UserProperty + 11;
    // What is to be painted, and whether this document already shows it: the
    // paint changes the text, which the window answers by painting again.
    QString wanted = link.name() + ";";
    if (!m_library.isEmpty() && m_library.first().path == m_book->path)
        for (const Highlight &h : m_library.first().highlights)
            if (h.section == m_section)
                wanted += QString("%1-%2-%3-%4;").arg(h.start).arg(h.end).arg(colors.value(h.color).value<QColor>().name(),
                                                                inks.value(h.color).value<QColor>().name());
    if (m_painting || (text->property("omareadPaint").toString() == wanted
                       && text->property("omareadRevision").toInt() == text->revision()))
        return;
    // The window hears of the change while it's being made, and asks again.
    m_painting = true;
    QTextCursor cursor(text);
    cursor.beginEditBlock();
    QList<std::pair<int, int>> old;
    for (QTextBlock block = text->begin(); block.isValid(); block = block.next())
        for (auto it = block.begin(); !it.atEnd(); ++it)
            if (it.fragment().charFormat().boolProperty(painted))
                old << std::pair{it.fragment().position(), it.fragment().position() + it.fragment().length()};
    for (const auto &[from, to] : old) {
        QTextCursor fragment(text);
        fragment.setPosition(from);
        fragment.setPosition(to, QTextCursor::KeepAnchor);
        QTextCharFormat format = fragment.charFormat();
        format.clearBackground();
        if (format.boolProperty(inked))
            format.clearForeground();
        format.clearProperty(painted);
        format.clearProperty(inked);
        fragment.setCharFormat(format);
    }
    // Links first, so a highlight's ink over one wins.
    if (link.isValid()) {
        QList<std::pair<int, int>> links;
        for (QTextBlock block = text->begin(); block.isValid(); block = block.next())
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextCharFormat format = it.fragment().charFormat();
                // By the address: Qt marks only the first fragment of a
                // link split by its parse as an anchor.
                if (!format.anchorHref().isEmpty())
                    links << std::pair{it.fragment().position(), it.fragment().position() + it.fragment().length()};
            }
        for (const auto &[from, to] : links) {
            QTextCursor range(text);
            range.setPosition(from);
            range.setPosition(to, QTextCursor::KeepAnchor);
            QTextCharFormat format;
            format.setForeground(link);
            format.setProperty(painted, true);
            format.setProperty(inked, true);
            range.mergeCharFormat(format);
        }
    }
    if (!m_library.isEmpty() && m_library.first().path == m_book->path) {
        const int length = text->characterCount() - 1;
        for (const Highlight &h : m_library.first().highlights) {
            if (h.section != m_section || h.start >= length)
                continue;
            QTextCursor range(text);
            range.setPosition(std::clamp(h.start, 0, length));
            range.setPosition(std::clamp(h.end, 0, length), QTextCursor::KeepAnchor);
            QTextCharFormat format;
            format.setBackground(colors.value(h.color).value<QColor>());
            format.setProperty(painted, true);
            if (const QColor ink = inks.value(h.color).value<QColor>(); ink.isValid()) {
                format.setForeground(ink);
                format.setProperty(inked, true);
            }
            range.mergeCharFormat(format);
        }
    }
    cursor.endEditBlock();
    text->setProperty("omareadPaint", wanted);
    text->setProperty("omareadRevision", text->revision());
    m_painting = false;
}

void Backend::copyNotes(const QVariantList &chosen) {
    const Entry *entry = openEntry();
    if (!entry || !m_book)
        return;
    if (chosen.isEmpty()) {
        copyText(m_book->notesMarkdown(entry->highlights, entry->bookmarks));
        return;
    }
    QList<Highlight> highlights;
    QList<Bookmark> bookmarks;
    for (const QVariant &row : chosen) {
        const QVariantMap mark = row.toMap();
        const int index = mark.value("index", -1).toInt();
        if (mark.value("kind").toString() == "bookmark") {
            if (index >= 0 && index < entry->bookmarks.size())
                bookmarks << entry->bookmarks[index];
        } else if (index >= 0 && index < entry->highlights.size()) {
            highlights << entry->highlights[index];
        }
    }
    copyText(m_book->notesMarkdown(highlights, bookmarks));
}

bool Backend::canLookUp() const {
    return !QStandardPaths::findExecutable("sdcv").isEmpty() || !QStandardPaths::findExecutable("dict").isEmpty();
}

void Backend::lookUp(const QString &asked) {
    const QString word = asked.simplified().left(80);
    QString program = QStandardPaths::findExecutable("sdcv");
    QStringList arguments{"--non-interactive", "--utf8-output", "--utf8-input", "--", word};
    if (program.isEmpty()) {
        program = QStandardPaths::findExecutable("dict");
        arguments = {"--", word};
    }
    if (word.isEmpty() || program.isEmpty()) {
        emit lookedUp(word, {});
        return;
    }
    auto *process = new QProcess(this);
    // A dictionary server that doesn't answer isn't waited on for long.
    QTimer::singleShot(5000, process, [process] { process->kill(); });
    connect(process, &QProcess::finished, this, [this, process, word](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        QString text = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
        if (status != QProcess::NormalExit || code != 0 || text.startsWith("Nothing similar")
            || text.startsWith("No definitions"))
            text.clear();
        emit lookedUp(word, text.left(4000));
    });
    // One that can't be started has nothing to say, and says so.
    connect(process, &QProcess::errorOccurred, this, [this, process, word](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        emit lookedUp(word, {});
    });
    process->start(program, arguments);
}

QString Backend::stateFile() {
    return defaultStateDirectory() + "/library.json";
}

bool Backend::toggleBookmark(double from, double to, const QString &text) {
    Entry *entry = openEntry();
    if (!m_canSave || !entry)
        return false;
    m_removals.clear();
    auto &marks = entry->bookmarks;
    const auto here = [&](const Entry::Bookmark &mark) {
        return mark.section == m_section && mark.position >= from - 0.0001 && mark.position < to;
    };
    const bool marked = std::any_of(marks.begin(), marks.end(), here);
    if (marked) {
        marks.removeIf(here);
    } else {
        // A page starting with a picture has its placeholder character for
        // a first word, which isn't one: the bookmark keeps only the words.
        QString words = text;
        words.remove(QChar::ObjectReplacementCharacter);
        marks << Entry::Bookmark{m_section, std::clamp(from, 0.0, 1.0), words.simplified().left(200)};
        std::sort(marks.begin(), marks.end(), [](const Entry::Bookmark &a, const Entry::Bookmark &b) {
            return std::tie(a.section, a.position) < std::tie(b.section, b.position);
        });
    }
    emit bookmarksChanged();
    scheduleSave();
    return !marked;
}

void Backend::goToBookmark(int index) {
    const Entry *entry = openEntry();
    if (!entry || index < 0 || index >= entry->bookmarks.size())
        return;
    const Entry::Bookmark mark = entry->bookmarks[index];
    markPlace();
    goTo(mark.section, mark.position);
}

void Backend::removeBookmark(int index) {
    Entry *entry = openEntry();
    if (!m_canSave || !entry || index < 0 || index >= entry->bookmarks.size())
        return;
    m_removals.append({index, entry->bookmarks.takeAt(index)});
    emit bookmarksChanged();
    scheduleSave();
}

void Backend::markPlace() {
    if (!m_book)
        return;
    // Twice in the same place, as a second jump from where the first landed
    // before reading on, is one place to go back to.
    if (!m_back.isEmpty() && m_back.last().section == m_section && qAbs(m_back.last().position - m_position) < 0.001)
        return;
    m_back << Place{m_section, m_position};
    while (m_back.size() > 50)
        m_back.removeFirst();
    m_forward.clear();
    emit historyChanged();
}

bool Backend::goBack() {
    if (!m_book || m_back.isEmpty())
        return false;
    m_forward << Place{m_section, m_position};
    const Place place = m_back.takeLast();
    goTo(place.section, place.position);
    emit historyChanged();
    return true;
}

bool Backend::goForward() {
    if (!m_book || m_forward.isEmpty())
        return false;
    m_back << Place{m_section, m_position};
    const Place place = m_forward.takeLast();
    goTo(place.section, place.position);
    emit historyChanged();
    return true;
}

bool Backend::followLink(const QString &link) {
    if (!m_book)
        return false;
    QString fragment;
    const int section = m_book->sectionForLink(link, &fragment);
    if (section < 0)
        return false;
    markPlace();
    goTo(section, 0);
    setTarget(m_book->fragmentOffset(section, fragment));
    return true;
}

void Backend::remember() {
    if (!m_book || m_library.isEmpty() || m_library.first().path != m_book->path)
        return;
    m_library.first().section = m_section;
    m_library.first().position = m_position;
    m_library.first().progress = progress();
    // The end of the book's text: it's read.
    if (!m_library.first().finished && m_library.first().progress >= 1.0) {
        m_library.first().finished = true;
        m_library.first().finishedAt = QDateTime::currentMSecsSinceEpoch();
        emit statsChanged();
        emit bookFinished();
        libraryEdited();
    }
    scheduleSave();
}

void Backend::find(const QString &words) {
    const QString query = words.simplified();
    if (!m_book || query.isEmpty()) {
        clearSearch();
        return;
    }
    // Back from a search returns to where it began.
    markPlace();
    if (m_searchCancel)
        *m_searchCancel = true;
    m_searchCancel = std::make_shared<std::atomic_bool>(false);
    const int generation = ++m_searchGeneration;
    m_query = query;
    m_searching = true;
    m_hits.clear();
    m_hitIndex = -1;
    emit searchChanged();
    emit hitChanged();

    // A long book takes a while to search, so it runs beside the window.
    auto *watcher = new QFutureWatcher<QList<SearchHit>>(this);
    connect(watcher, &QFutureWatcher<QList<SearchHit>>::finished, this, [this, watcher, generation] {
        watcher->deleteLater();
        if (generation != m_searchGeneration)
            return;
        m_hits = watcher->result();
        m_searching = false;
        emit searchChanged();
        // The first match from the reader's place on, or else from the start.
        int first = 0;
        for (int i = 0; i < m_hits.size(); ++i) {
            if (m_hits[i].section >= m_section) {
                first = i;
                break;
            }
        }
        showHit(m_hits.isEmpty() ? -1 : first);
    });
    watcher->setFuture(QtConcurrent::run([book = m_book, query, cancel = m_searchCancel] {
        return book->search(query, cancel.get());
    }));
}

void Backend::showHit(int index) {
    m_hitIndex = index;
    if (index >= 0 && m_hits[index].section != m_section) {
        // A spread already showing the match's page stays as it is.
        const bool shown = step() == 2 && m_hits[index].section == m_section + 1;
        if (!shown)
            goTo(m_hits[index].section, 0);
    }
    emit hitChanged();
}

void Backend::chooseHit(int index) {
    if (index >= 0 && index < m_hits.size())
        showHit(index);
}

QVariantList Backend::hitList() const {
    QVariantList list;
    for (int i = 0; i < std::min<int>(int(m_hits.size()), listedHits); ++i) {
        const SearchHit &hit = m_hits[i];
        list << QVariantMap{{"section", hit.section},     {"chapter", chapterLabelFor(hit.section)},
                            {"context", hit.context},     {"at", hit.contextAt},
                            {"length", int(m_query.size())}};
    }
    return list;
}

void Backend::nextHit() {
    if (!m_hits.isEmpty())
        showHit((m_hitIndex + 1) % int(m_hits.size()));
}

void Backend::previousHit() {
    if (!m_hits.isEmpty())
        showHit((m_hitIndex - 1 + int(m_hits.size())) % int(m_hits.size()));
}

void Backend::clearSearch() {
    if (m_searchCancel)
        *m_searchCancel = true;
    ++m_searchGeneration;
    if (m_query.isEmpty() && m_hits.isEmpty() && !m_searching)
        return;
    m_query.clear();
    m_searching = false;
    m_hits.clear();
    m_hitIndex = -1;
    emit searchChanged();
    emit hitChanged();
}

QVariantList Backend::pageHits() const {
    QVariantList list;
    if (!paged())
        return list;
    const int last = m_section + step() - 1;
    for (int i = 0; i < m_hits.size(); ++i) {
        const SearchHit &hit = m_hits[i];
        if (hit.section < m_section || hit.section > last)
            continue;
        QVariantMap map = area(hit.section, hit.rect);
        map.insert("current", i == m_hitIndex);
        list << map;
    }
    return list;
}

bool Backend::copyPageText(int page, double x, double y, double width, double height) {
    if (!m_book)
        return false;
    const QString text = m_book->pageText(page, QRectF(x, y, width, height));
    if (text.isEmpty())
        return false;
    copyText(text);
    return true;
}

void Backend::copyText(const QString &text) {
    if (auto *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

QVariantList Backend::linksIn(QQuickTextDocument *document) const {
    QVariantList links;
    QTextDocument *text = document ? document->textDocument() : nullptr;
    if (!text)
        return links;
    QString href;
    int start = -1, end = -1;
    auto close = [&] {
        if (start >= 0)
            links << QVariantMap{{"start", start}, {"end", end}, {"href", href}};
        start = -1;
    };
    for (QTextBlock block = text->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            const QTextCharFormat format = fragment.charFormat();
            // By the address: Qt marks only the first fragment of a link split
            // by its parse as an anchor, and a note's number of three figures
            // was chosen by its first alone.
            const QString target = format.anchorHref();
            // One link may run over several fragments, as italics inside it.
            if (!target.isEmpty() && target == href && start >= 0 && fragment.position() == end) {
                end = fragment.position() + fragment.length();
                continue;
            }
            close();
            if (!target.isEmpty()) {
                href = target;
                start = fragment.position();
                end = start + fragment.length();
            } else {
                href.clear();
            }
        }
    }
    close();
    return links;
}

void Backend::loadImages(QQuickTextDocument *document) {
    QTextDocument *text = document ? document->textDocument() : nullptr;
    if (!text || !m_book || m_book->kind != Book::Kind::Epub)
        return;
    static const QString scheme = "image://omaread/";
    bool added = false;
    for (QTextBlock block = text->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            if (!format.isImageFormat())
                continue;
            const QString name = format.toImageFormat().name();
            if (!name.startsWith(scheme) || text->resource(QTextDocument::ImageResource, QUrl(name)).isValid())
                continue;
            const QImage image = PageProvider::image(*m_book, name.mid(scheme.size()), {});
            if (image.isNull())
                continue;
            text->addResource(QTextDocument::ImageResource, QUrl(name), image);
            added = true;
        }
    }
    if (added)
        text->markContentsDirty(0, text->characterCount());
}

void Backend::typeset(QQuickTextDocument *document, double lineHeight, double paragraphGap, bool justify) {
    if (!document)
        return;
    // Plain text put in place of a book's takes on the type its first words
    // were set in, a heading's size and weight among it: Qt keeps the format
    // at the cursor. A text file has none of its own.
    // Only a font's properties count: a highlight painted on the first words
    // is a format too, and stays.
    if (QTextDocument *text = document->textDocument(); m_book && m_book->kind == Book::Kind::Text) {
        QTextBlock block = text->begin();
        while (block.isValid() && block.begin().atEnd())
            block = block.next();
        if (block.isValid()) {
            const QTextCharFormat format = block.begin().fragment().charFormat();
            if (format.hasProperty(QTextFormat::FontSizeAdjustment) || format.hasProperty(QTextFormat::FontPointSize)
                || format.hasProperty(QTextFormat::FontPixelSize) || format.hasProperty(QTextFormat::FontWeight)
                || format.hasProperty(QTextFormat::FontItalic) || format.hasProperty(QTextFormat::FontFamilies)
                || format.hasProperty(QTextFormat::FontCapitalization)) {
                QTextCursor all(text);
                all.select(QTextCursor::Document);
                all.setCharFormat(QTextCharFormat());
            }
        }
    }
    Layout::typeset(document->textDocument(), lineHeight, paragraphGap, justify,
                        m_book && m_book->kind == Book::Kind::Markdown);
}

void Backend::setPageLayout(int width, int height, const QString &family, int pixelSize, double lineHeight,
                            bool justify) {
    const Layout::Page page{width, height, family, pixelSize, lineHeight, justify};
    if (page == m_page)
        return;
    m_page = page;
    // Waits for a resize or a run of key presses to settle before laying out
    // the whole book again.
    m_pageTimer.start();
}

void Backend::countPages() {
    if (m_pageCancel)
        *m_pageCancel = true;
    const int generation = ++m_pageGeneration;
    // Another book: its pages are counted from nothing. The same book laid
    // out anew keeps showing its last count until the new one is in, rather
    // than flashing "Counting pages…" at each resize.
    const bool sameBook = m_book && m_pagesPath == m_book->path;
    if (!sameBook && !m_pages.isEmpty()) {
        m_pages.clear();
        m_pagesBefore.clear();
    }
    m_pagesPath = m_book ? m_book->path : QString();
    m_countingPages = m_book && !m_book->paged() && m_page.width > 0 && m_page.height > 0;
    emit pagesChanged();
    if (!m_countingPages)
        return;
    m_pageCancel = std::make_shared<std::atomic_bool>(false);
    auto *watcher = new QFutureWatcher<QList<Layout::Pages>>(this);
    connect(watcher, &QFutureWatcher<QList<Layout::Pages>>::finished, this, [this, watcher, generation] {
        watcher->deleteLater();
        if (generation != m_pageGeneration)
            return;
        m_pages = watcher->result();
        m_countingPages = false;
        m_pagesBefore.clear();
        int before = 0;
        for (const auto &section : std::as_const(m_pages)) {
            m_pagesBefore << before;
            before += int(section.tops.size());
        }
        emit pagesChanged();
    });
    watcher->setFuture(QtConcurrent::run([book = m_book, page = m_page, cancel = m_pageCancel] {
        return Layout::paginate(*book, page, cancel.get());
    }));
}

int Backend::pageCount() const {
    int count = 0;
    for (const auto &section : m_pages)
        count += int(section.tops.size());
    return count;
}

QVariantMap Backend::pagePreview(int page) const {
    if (!m_book)
        return {};
    int section = page - 1, index = 0;
    double position = 0;
    const bool counted = !m_book->paged() && pageCount() > 0;
    if (counted) {
        page = std::clamp(page, 1, pageCount());
        section = int(std::upper_bound(m_pagesBefore.begin(), m_pagesBefore.end(), page - 1) - m_pagesBefore.begin()) - 1;
        index = page - 1 - m_pagesBefore.value(section);
        const Layout::Pages &pages = m_pages[section];
        const double scroll = pages.height - m_page.height;
        position = scroll > 0 ? std::clamp(pages.tops.value(index) / scroll, 0.0, 1.0) : 0;
    }
    section = std::clamp(section, 0, m_book->sectionCount() - 1);
    QString text;
    int from = -1, named = -1;
    if (!m_book->paged()) {
        const QString all = m_book->plainText(section);
        from = counted ? m_pages[section].characters.value(index) : 0;
        // Named as the footer names it: for a chapter that begins on it.
        named = counted && index + 1 < m_pages[section].characters.size() ? m_pages[section].characters[index + 1] - 1
                                                                           : counted ? int(all.size()) : from;
        text = all.mid(from, 360);
        for (QChar &c : text)
            if (c == QChar::ParagraphSeparator || c == QChar::LineSeparator || c == '\n')
                c = ' ';
        text = text.simplified();
    }
    return {{"section", section}, {"position", position}, {"chapter", chapterLabelFor(section, named)}, {"text", text}};
}

void Backend::goToPage(int page) {
    const QVariantMap preview = pagePreview(page);
    if (preview.isEmpty())
        return;
    markPlace();
    goTo(preview.value("section").toInt(), preview.value("position").toDouble());
}

QVariantList Backend::pageStarts(QQuickTextDocument *document, double viewHeight) const {
    QVariantList starts;
    if (!document || !document->textDocument() || viewHeight <= 0)
        return {0.0};
    for (const double top : Layout::split(*document->textDocument(), viewHeight).tops)
        starts << top;
    return starts;
}

int Backend::pageAt(int section, double contentY) const {
    if (section < 0 || section >= m_pages.size() || m_pages[section].tops.isEmpty())
        return 0;
    const QList<double> &starts = m_pages[section].tops;
    // The last page that starts at or above the top of the view.
    const auto it = std::upper_bound(starts.begin(), starts.end(), contentY + 1);
    return m_pagesBefore.value(section) + std::max(1, int(it - starts.begin()));
}
