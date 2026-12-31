#include "book.h"
#include "stylesheet.h"

#include <QBuffer>
#include <QCollator>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMutex>
#include <QReadWriteLock>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QStringDecoder>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QThread>
#include <QUrl>
#include <QXmlStreamReader>
#include <QtConcurrent>

#include <poppler-qt6.h>

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <tuple>
#include <cctype>
#include <functional>
#include <numeric>

namespace {

// Large enough for any real book or comic, small enough that a hostile
// archive can't take all the memory.
constexpr qint64 maxEntrySize = 512ll * 1024 * 1024;
constexpr qint64 maxArchiveSize = 2048ll * 1024 * 1024;
// Plain text is cut into sections about this long, so the window lays out a
// chapter's worth of text at a time rather than a whole novel.
constexpr int textSectionLength = 20000;

struct Entry {
    QString name;
    QByteArray data;
};

// Every regular file in a ZIP, RAR, 7z or tar archive, in archive order; or
// only those wanted, the rest passed over unread.
bool readArchive(const QString &path, QList<Entry> *entries, Book::Error *error,
                 const std::function<bool(const QString &)> &wanted = {}) {
    archive *a = archive_read_new();
    archive_read_support_filter_all(a);
    archive_read_support_format_all(a);
    if (archive_read_open_filename(a, QFile::encodeName(path).constData(), 1 << 16) != ARCHIVE_OK) {
        archive_read_free(a);
        *error = Book::Error::Unreadable;
        return false;
    }
    qint64 total = 0;
    archive_entry *entry = nullptr;
    int status = ARCHIVE_OK;
    while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
        if (archive_entry_filetype(entry) != AE_IFREG)
            continue;
        const la_int64_t size = archive_entry_size(entry);
        if (size > maxEntrySize || (total += size) > maxArchiveSize) {
            status = ARCHIVE_FATAL;
            break;
        }
        const char *utf8 = archive_entry_pathname_utf8(entry);
        Entry file{utf8 ? QString::fromUtf8(utf8) : QString::fromLocal8Bit(archive_entry_pathname(entry)), {}};
        if (wanted && !wanted(file.name))
            continue;
        if (size > 0)
            file.data.reserve(size);
        char buffer[1 << 16];
        la_ssize_t read = 0;
        while ((read = archive_read_data(a, buffer, sizeof buffer)) > 0) {
            if (file.data.size() + read > maxEntrySize)
                break;
            file.data.append(buffer, read);
        }
        if (read < 0) {
            status = ARCHIVE_FATAL;
            break;
        }
        entries->append(std::move(file));
    }
    archive_read_free(a);
    if (status != ARCHIVE_EOF) {
        *error = Book::Error::Unreadable;
        return false;
    }
    return true;
}

// HTML's named entities aren't XML's, and an EPUB's XHTML uses them anyway.
// QXmlStreamReader stops at the first one it doesn't know, so name them by
// number first: the common ones from the table below, and the rest of HTML's
// (ntilde, pound, frac12...) as Qt's own HTML reader knows them. A name that
// is no entity at all stays as it was written, rather than ending the parse.
QByteArray namedEntity(const QByteArray &name, const QHash<QByteArray, QByteArray> &common) {
    if (const auto it = common.constFind(name); it != common.constEnd())
        return *it;
    static QMutex mutex;
    static QHash<QByteArray, QByteArray> known;
    QMutexLocker lock(&mutex);
    if (const auto it = known.constFind(name); it != known.constEnd())
        return *it;
    const QString written = '&' + QString::fromLatin1(name) + ';';
    const QString read = QTextDocumentFragment::fromHtml(written).toPlainText();
    QByteArray numbered;
    if (!read.isEmpty() && read != written && read.size() <= 2)
        for (const char32_t point : read.toUcs4())
            numbered += "&#" + QByteArray::number(uint(point)) + ';';
    else
        numbered = "&amp;" + name + ';';
    known.insert(name, numbered);
    return numbered;
}

QByteArray xmlEntities(QByteArray xml) {
    static const QHash<QByteArray, QByteArray> named = {
        {"nbsp", "&#160;"},   {"mdash", "&#8212;"}, {"ndash", "&#8211;"}, {"hellip", "&#8230;"},
        {"lsquo", "&#8216;"}, {"rsquo", "&#8217;"}, {"ldquo", "&#8220;"}, {"rdquo", "&#8221;"},
        {"laquo", "&#171;"},  {"raquo", "&#187;"},  {"copy", "&#169;"},   {"reg", "&#174;"},
        {"trade", "&#8482;"}, {"shy", "&#173;"},    {"middot", "&#183;"}, {"bull", "&#8226;"},
        {"eacute", "&#233;"}, {"egrave", "&#232;"}, {"agrave", "&#224;"}, {"ccedil", "&#231;"},
        {"ouml", "&#246;"},   {"uuml", "&#252;"},   {"auml", "&#228;"},   {"szlig", "&#223;"},
        {"aring", "&#229;"},  {"oslash", "&#248;"}, {"aelig", "&#230;"},  {"thinsp", "&#8201;"},
        {"ensp", "&#8194;"},  {"emsp", "&#8195;"},  {"zwnj", "&#8204;"},  {"zwj", "&#8205;"},
    };
    static const QByteArrayList builtin = {"amp", "lt", "gt", "quot", "apos"};
    QByteArray out;
    out.reserve(xml.size());
    qsizetype i = 0;
    while (i < xml.size()) {
        const qsizetype amp = xml.indexOf('&', i);
        if (amp < 0) {
            out.append(xml.mid(i));
            break;
        }
        out.append(xml.mid(i, amp - i));
        qsizetype end = amp + 1;
        while (end < xml.size() && end - amp < 12 && std::isalnum(static_cast<unsigned char>(xml[end])))
            ++end;
        const QByteArray name = xml.mid(amp + 1, end - amp - 1);
        if (end < xml.size() && xml[end] == ';' && !name.isEmpty() && !builtin.contains(name)) {
            out.append(namedEntity(name, named));
            i = end + 1;
        } else {
            out.append('&');
            i = amp + 1;
        }
    }
    return out;
}

// A path inside the archive, from an href relative to the file at from.
QString resolve(const QString &from, const QString &href) {
    const QUrl url(href);
    if (!url.scheme().isEmpty())
        return {};
    const QString path = url.path(QUrl::FullyDecoded);
    if (path.isEmpty())
        return from;
    const QString folder = QFileInfo(from).path();
    QString resolved = QDir::cleanPath(folder == "." || path.startsWith('/') ? path : folder + '/' + path);
    while (resolved.startsWith('/'))
        resolved.remove(0, 1);
    return resolved;
}

QString attribute(const QString &tag, const QString &name) {
    // A plain scan rather than a pattern made for each name: this is asked of
    // every link and image in a book.
    qsizetype at = 0;
    while ((at = tag.indexOf(name, at, Qt::CaseInsensitive)) >= 0) {
        const qsizetype end = at + name.size();
        const bool starts = at == 0 || !(tag[at - 1].isLetterOrNumber() || tag[at - 1] == '-' || tag[at - 1] == ':');
        qsizetype i = end;
        while (i < tag.size() && tag[i].isSpace())
            ++i;
        if (starts && i < tag.size() && tag[i] == '=') {
            ++i;
            while (i < tag.size() && tag[i].isSpace())
                ++i;
            if (i < tag.size() && (tag[i] == '"' || tag[i] == '\'')) {
                const QChar quote = tag[i];
                const qsizetype close = tag.indexOf(quote, i + 1);
                if (close > i)
                    return tag.mid(i + 1, close - i - 1);
            }
        }
        at = end;
    }
    return {};
}

QString decodeHtml(const QString &text) {
    return QString(text).replace("&quot;", "\"").replace("&apos;", "'").replace("&lt;", "<").replace("&gt;", ">").replace(
        "&amp;", "&");
}

QString escapeAttribute(const QString &text) {
    return text.toHtmlEscaped();
}

// The parts of an inline style that shape text rather than paint it. Colors,
// fonts and sizes are the reader's to choose, so the theme and the text size
// apply to every book alike.
QString keptStyle(const QString &style) {
    static const QStringList kept = {"font-style", "font-weight", "text-align", "text-decoration", "font-variant",
                                     "vertical-align"};
    QStringList out;
    for (const QString &declaration : style.split(';', Qt::SkipEmptyParts)) {
        const QString property = declaration.section(':', 0, 0).trimmed().toLower();
        if (kept.contains(property))
            out << declaration.trimmed();
    }
    return out.join("; ");
}

// A drawing rather than a picture: its size is read from its first tag, as
// drawing one to measure it can take as long as its author cares to make it.
bool isSvg(QImageReader &reader) { return reader.format().startsWith("svg"); }

QSize svgSize(const QByteArray &data) {
    QXmlStreamReader xml(data);
    while (!xml.atEnd())
        if (xml.readNext() == QXmlStreamReader::StartElement) {
            if (xml.name() != QLatin1String("svg"))
                break;
            auto pixels = [](QStringView value) {
                qsizetype digits = 0;
                while (digits < value.size() && (value[digits].isDigit() || value[digits] == '.'))
                    ++digits;
                const QStringView unit = value.mid(digits).trimmed();
                return unit.isEmpty() || unit == QLatin1String("px") ? qRound(value.left(digits).toDouble()) : 0;
            };
            QSize size(pixels(xml.attributes().value("width")), pixels(xml.attributes().value("height")));
            const auto box = xml.attributes().value("viewBox").toString().simplified().replace(',', ' ').split(' ', Qt::SkipEmptyParts);
            if (size.isEmpty() && box.size() == 4)
                size = QSize(qRound(box[2].toDouble()), qRound(box[3].toDouble()));
            return size.isEmpty() ? QSize() : size;
        }
    return {};
}

// HTML without its <script>, <style> and <head> blocks, found by scanning: a
// pattern would try every unclosed tag against all that follows it. One never
// closed takes the rest with it.
QString withoutBlocks(const QString &html) {
    QString out;
    qsizetype from = 0;
    while (from < html.size()) {
        qsizetype open = -1;
        QLatin1String tag;
        for (const QLatin1String name : {QLatin1String("script"), QLatin1String("style"), QLatin1String("head")}) {
            qsizetype at = from;
            while ((at = html.indexOf('<' + name, at, Qt::CaseInsensitive)) >= 0) {
                const QChar next = at + 1 + name.size() < html.size() ? html[at + 1 + name.size()] : QChar(' ');
                if (!next.isLetterOrNumber() && next != '-' && next != '_')
                    break;
                ++at;
            }
            if (at >= 0 && (open < 0 || at < open)) {
                open = at;
                tag = name;
            }
        }
        if (open < 0)
            break;
        out += QStringView(html).mid(from, open - from);
        const qsizetype close = html.indexOf("</" + tag, open, Qt::CaseInsensitive);
        const qsizetype end = close < 0 ? -1 : html.indexOf('>', close);
        if (end < 0)
            return out;
        from = end + 1;
    }
    out += QStringView(html).mid(from);
    return out;
}

QSize imageSize(const QByteArray &data) {
    QByteArray copy = data;
    QBuffer buffer(&copy);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    if (isSvg(reader))
        return svgSize(data);
    return reader.size();
}

// An image no bigger than 128 px, enough to tell what kind of image it is.
// A drawing is drawn for it only when plain: one that uses its own parts
// over again can be made to take minutes, and is taken as it comes.
QImage smallImage(const QByteArray &data) {
    QByteArray copy = data;
    QBuffer buffer(&copy);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    if (isSvg(reader) && (data.size() > 512 * 1024 || data.contains("<use") || data.contains(":use")))
        return {};
    if (isSvg(reader)) {
        const QSize drawn = svgSize(data);
        reader.setScaledSize(drawn.isEmpty() ? QSize(128, 128) : drawn.scaled(128, 128, Qt::KeepAspectRatio));
        return reader.read();
    }
    const QSize size = reader.size();
    if (size.isValid() && (size.width() > 128 || size.height() > 128))
        reader.setScaledSize(size.scaled(128, 128, Qt::KeepAspectRatio));
    return reader.read();
}

// A comic's page is a picture: a drawing named as one is no page.
bool isPicture(const QByteArray &data) {
    QByteArray copy = data;
    QBuffer buffer(&copy);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    return !isSvg(reader);
}

bool isImageName(const QString &name) {
    static const QStringList extensions = {"jpg", "jpeg", "png", "webp", "gif", "bmp", "avif", "jxl", "tif", "tiff"};
    return extensions.contains(QFileInfo(name).suffix().toLower());
}

QString decodeText(const QByteArray &bytes) {
    QStringDecoder utf8(QStringDecoder::Utf8);
    const QString text = utf8.decode(bytes);
    // Not UTF-8: older text files are mostly Latin-1, which can't fail.
    return utf8.hasError() ? QString::fromLatin1(bytes) : text;
}

} // namespace

Book::~Book() = default;

std::shared_ptr<Book> Book::load(const QString &path, int id, Error *error, const QString &password) {
    *error = Error::None;
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        *error = Error::Missing;
        return nullptr;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = Error::Unreadable;
        return nullptr;
    }
    const QByteArray head = file.read(4096);
    file.close();

    std::shared_ptr<Book> book(new Book);
    book->id = id;
    book->path = info.absoluteFilePath();
    book->title = titleFromFileName(path);

    const QString suffix = info.suffix().toLower();
    const bool zip = head.startsWith("PK\x03\x04");
    if (head.startsWith("%PDF") || suffix == "pdf")
        book->kind = Kind::Pdf;
    else if (suffix == "epub" || (zip && head.mid(30, 28) == "mimetypeapplication/epub+zip"))
        book->kind = Kind::Epub;
    else if (QStringList{"cbz", "cbr", "cb7", "cbt"}.contains(suffix) || zip)
        book->kind = Kind::Comic;
    else if (suffix == "md" || suffix == "markdown")
        book->kind = Kind::Markdown;
    else if (suffix == "json" && isJsonBook(info.absoluteFilePath()))
        book->kind = Kind::Json;
    else if (!head.contains('\0'))
        book->kind = Kind::Text;
    else {
        *error = Error::Unsupported;
        return nullptr;
    }

    bool loaded = false;
    switch (book->kind) {
    case Kind::Pdf: loaded = book->loadPdf(error, password); break;
    case Kind::Epub: loaded = book->loadEpub(error); break;
    case Kind::Comic: loaded = book->loadComic(error); break;
    case Kind::Markdown: loaded = book->loadMarkdown(error); break;
    case Kind::Text: loaded = book->loadText(error); break;
    case Kind::Json:
        loaded = book->loadJson(error);
        if (!loaded && *error == Error::Unsupported) {
            *error = Error::None;
            book->kind = Kind::Text;
            loaded = book->loadText(error);
        }
        break;
    }
    if (!loaded)
        return nullptr;
    if (book->sectionCount() == 0) {
        *error = Error::Empty;
        return nullptr;
    }
    if (book->paged()) {
        QList<double> shapes = book->aspects;
        shapes.removeIf([](double aspect) { return aspect <= 0; });
        if (!shapes.isEmpty()) {
            std::sort(shapes.begin(), shapes.end());
            book->usualAspect = shapes[shapes.size() / 2];
        }
    } else {
        // Words are runs of letters and digits, outside the markup's tags,
        // counted a chapter to a core.
        const bool markup = book->isRichText();
        book->words = QtConcurrent::blockingMapped(book->sections, [markup](const QString &section) {
            int count = 0;
            bool inTag = false, inWord = false;
            for (const QChar c : section) {
                if (markup && c == '<') {
                    inTag = true;
                    inWord = false;
                } else if (inTag) {
                    if (c == '>')
                        inTag = false;
                } else if (c.isLetterOrNumber()) {
                    if (!inWord)
                        ++count;
                    inWord = true;
                } else if (!(inWord && (c == '\'' || c == QChar(0x2019) || c == '-' || c.isMark()))) {
                    inWord = false;
                }
            }
            return count;
        });
        while (book->reading.size() < book->words.size())
            book->reading << true;
        // A book that is all title pages still has something to read.
        if (!book->reading.contains(true))
            book->reading.fill(true);
    }
    return book;
}

void Book::prepareTocOffsets() const {
    {
        QMutexLocker lock(&m_tocMutex);
        if (m_tocOffsetsReady)
            return;
    }
    QList<int> all(toc.size());
    std::iota(all.begin(), all.end(), 0);
    const QList<int> offsets = QtConcurrent::blockingMapped(all, [this](int index) {
        return std::max(0, fragmentOffset(toc[index].section, toc[index].fragment));
    });
    QMutexLocker lock(&m_tocMutex);
    m_tocOffsets = offsets;
    m_tocOffsetsReady = true;
}

bool Book::tocOffsetsReady() const {
    QMutexLocker lock(&m_tocMutex);
    return m_tocOffsetsReady;
}

int Book::tocOffset(int index) const {
    QMutexLocker lock(&m_tocMutex);
    return m_tocOffsets.value(index, 0);
}

int Book::tocIndexAt(int section, int character) const {
    QMutexLocker lock(&m_tocMutex);
    int found = -1, first = -1;
    for (int i = 0; i < toc.size() && toc[i].section <= section; ++i) {
        if (toc[i].section == section && first < 0)
            first = i;
        if (toc[i].section < section || m_tocOffsets.value(i, 0) <= std::max(0, character))
            found = i;
    }
    // A place not known is in what the section begins with, not in the
    // chapter before it.
    if (character < 0 && first >= 0 && (found < 0 || toc[found].section != section))
        found = first;
    return found;
}

QString Book::chapterLabel(int section, int character) const {
    const int index = tocIndexAt(section, character);
    if (index < 0)
        return {};
    // The entry and the ones it sits under, nearest first.
    QStringList chain;
    int depth = toc[index].depth + 1;
    for (int i = index; i >= 0 && depth > 0; --i) {
        const TocEntry &entry = toc[i];
        if (entry.depth >= depth)
            continue;
        depth = entry.depth;
        if (entry.title.compare(title, Qt::CaseInsensitive) != 0)
            chain.prepend(entry.title);
    }
    while (chain.size() > 2)
        chain.removeFirst();
    return chain.join(QStringLiteral("  ·  "));
}

double Book::placeOf(const Highlight &highlight) const {
    return paged() ? highlight.area.y() : highlight.start;
}

double Book::placeOf(const Bookmark &bookmark) const {
    // A page's top, ahead of anything marked on it; in a flowing book, about
    // as far into the section's words as the page is down it.
    return paged() ? -1 : bookmark.position * plainText(bookmark.section).size();
}

QString Book::notesMarkdown(const QList<Highlight> &highlights, const QList<Bookmark> &bookmarks) const {
    prepareTocOffsets();
    QString out = "# " + title + '\n';
    if (!author.isEmpty())
        out += '\n' + author + '\n';
    // Highlights and bookmarks together, in reading order.
    struct Mark {
        int section;
        double place;
        const Highlight *highlight;
        const Bookmark *bookmark;
    };
    QList<Mark> marks;
    for (const Highlight &h : highlights)
        marks << Mark{h.section, placeOf(h), &h, nullptr};
    for (const Bookmark &b : bookmarks)
        marks << Mark{b.section, placeOf(b), nullptr, &b};
    // A bookmark marks where a page starts, so it goes ahead of what's at the same place.
    std::stable_sort(marks.begin(), marks.end(), [](const Mark &x, const Mark &y) {
        return std::tuple(x.section, x.place, !x.bookmark) < std::tuple(y.section, y.place, !y.bookmark);
    });
    QString chapter = QStringLiteral("\x01");
    for (const Mark &mark : std::as_const(marks)) {
        const QString label = chapterLabel(mark.section, int(mark.place)).replace(QStringLiteral("  ·  "), QStringLiteral(" · "));
        if (label != chapter) {
            chapter = label;
            if (!label.isEmpty())
                out += "\n## " + label + '\n';
        }
        if (mark.bookmark) {
            QString words = mark.bookmark->text.simplified();
            if (words.size() > 100)
                words = words.left(100).trimmed() + QStringLiteral("…");
            out += "\n*Bookmark*" + (words.isEmpty() ? QString() : ": " + words) + '\n';
            continue;
        }
        const Highlight &highlight = *mark.highlight;
        // A quotation, line by line, and the note under it.
        QString quote;
        for (const QString &line : highlight.text.split(QRegularExpression("[\\n\\x{2029}\\x{2028}]+"), Qt::SkipEmptyParts))
            quote += "> " + line.simplified() + '\n';
        out += '\n' + quote;
        if (!highlight.note.trimmed().isEmpty())
            out += '\n' + highlight.note.trimmed() + '\n';
    }
    return out;
}

QRectF Book::contentBox(int page) const {
    if (!paged() || page < 0 || page >= aspects.size())
        return QRectF(0, 0, 1, 1);
    return contentBox(renderPage(page, QSize(400, 400)));
}

QRectF Book::contentBox(const QImage &source) {
    const QRectF whole(0, 0, 1, 1);
    if (source.isNull())
        return whole;
    const QImage image = source.convertToFormat(QImage::Format_Grayscale8);
    int left = image.width(), top = image.height(), right = -1, bottom = -1;
    for (int y = 0; y < image.height(); ++y) {
        const uchar *line = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x)
            if (line[x] < 235) {
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
    }
    if (right < left || bottom < top)
        return whole;
    // A little room around the words, as a page's own margin would leave.
    const double pad = 0.02;
    QRectF box(double(left) / image.width() - pad, double(top) / image.height() - pad,
               double(right - left + 1) / image.width() + 2 * pad, double(bottom - top + 1) / image.height() + 2 * pad);
    box = box.intersected(whole);
    // Hardly any margin: nothing worth trimming.
    return box.width() * box.height() > 0.94 ? whole : box;
}

QList<QRectF> Book::panels(int page, bool rightToLeft) const {
    if (!paged() || page < 0 || page >= aspects.size())
        return {};
    return findPanels(renderPage(page, QSize(4000, 900)), rightToLeft);
}

// The page is cut where a whole row, then a whole column, is the gutters'
// color, again inside each piece, a few levels down: how comic pages are
// laid out, in strips of panels.
QList<QRectF> Book::findPanels(const QImage &source, bool rightToLeft) {
    if (source.isNull() || source.width() < 40 || source.height() < 40)
        return {};
    // Compared by color, not brightness alone: a pale yellow or sky-blue panel
    // is nearly as bright as a white gutter, and would be read as empty. A
    // scanned page's speckled gutters stay well within the margin.
    const QImage image = source.convertToFormat(QImage::Format_RGB32);
    const int width = image.width(), height = image.height();
    auto pixel = [&](int x, int y) { return reinterpret_cast<const QRgb *>(image.constScanLine(y))[x]; };
    // The gutters' color: what most of the page's edge is, channel by channel.
    QList<int> reds, greens, blues;
    auto sample = [&](int x, int y) {
        const QRgb c = pixel(x, y);
        reds << qRed(c);
        greens << qGreen(c);
        blues << qBlue(c);
    };
    for (int x = 0; x < width; x += 2) {
        sample(x, 1);
        sample(x, height - 2);
    }
    for (int y = 0; y < height; y += 2) {
        sample(1, y);
        sample(width - 2, y);
    }
    auto median = [](QList<int> &values) {
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    // Cut the page with one color taken as the gutters', and return the boxes found.
    struct Box {
        int left, top, right, bottom;    // right and bottom exclusive
    };
    auto detect = [&](int groundRed, int groundGreen, int groundBlue) {
        auto ink = [&](int x, int y) {
            const QRgb c = pixel(x, y);
            return std::max({std::abs(qRed(c) - groundRed), std::abs(qGreen(c) - groundGreen),
                             std::abs(qBlue(c) - groundBlue)}) > 32;
        };

        // Gutters as thin as a scanned page's: two thirds of a percent of its height.
        const int gap = std::max(3, height / 150);
        // The stretches along one axis of a box that have ink, split where a run of
        // empty lines at least gap long lies between them.
        auto stretches = [&](const Box &box, bool rows) {
            const int from = rows ? box.top : box.left, to = rows ? box.bottom : box.right;
            const int across = rows ? box.right - box.left : box.bottom - box.top;
            const int allowed = std::max(1, across / 160);
            QList<std::pair<int, int>> out;
            int start = -1, empty = 0;
            for (int i = from; i < to; ++i) {
                int count = 0;
                for (int j = rows ? box.left : box.top; j < (rows ? box.right : box.bottom) && count <= allowed; ++j)
                    count += rows ? ink(j, i) : ink(i, j);
                if (count > allowed) {
                    if (start < 0)
                        start = i;
                    else if (empty >= gap) {
                        out << std::pair{start, i - empty};
                        start = i;
                    }
                    empty = 0;
                } else if (start >= 0) {
                    ++empty;
                }
            }
            if (start >= 0)
                out << std::pair{start, to - empty};
            return out;
        };
        QList<Box> found;
        std::function<void(const Box &, int)> cut = [&](const Box &box, int depth) {
            const auto rows = stretches(box, true);
            if (depth < 4 && rows.size() > 1) {
                for (const auto &[top, bottom] : rows)
                    cut({box.left, top, box.right, bottom}, depth + 1);
                return;
            }
            auto columns = stretches(box, false);
            if (depth < 4 && columns.size() > 1) {
                if (rightToLeft)
                    std::reverse(columns.begin(), columns.end());
                for (const auto &[left, right] : columns)
                    cut({left, box.top, right, box.bottom}, depth + 1);
                return;
            }
            const Box inked{columns.isEmpty() ? box.left : columns.first().first, rows.isEmpty() ? box.top : rows.first().first,
                            columns.isEmpty() ? box.right : columns.last().second, rows.isEmpty() ? box.bottom : rows.last().second};
            if (inked.right > inked.left && inked.bottom > inked.top)
                found << inked;
        };
        cut({0, 0, width, height}, 0);
        // Specks between panels aren't panels.
        found.removeIf([&](const Box &b) { return (b.right - b.left) * (b.bottom - b.top) < width * height / 60; });
        // Nor are a title's words, standing on bare paper with room between
        // them. A panel is filled with its drawing, or, where the drawing is
        // mostly paper, framed: at least half of it inked, or of its sides.
        auto panel = [&](const Box &b) {
            const int wide = b.right - b.left, tall = b.bottom - b.top;
            qint64 inked = 0;
            for (int y = b.top; y < b.bottom; ++y)
                for (int x = b.left; x < b.right; ++x)
                    inked += ink(x, y);
            if (inked * 2 >= qint64(wide) * tall)
                return true;
            // A frame's line is the most inked of the few just inside a side.
            const int deep = std::min({std::max(2, height / 300), wide, tall});
            auto side = [&](bool row, int from, int direction) {
                int most = 0;
                for (int i = 0; i < deep; ++i) {
                    int count = 0;
                    for (int j = row ? b.left : b.top; j < (row ? b.right : b.bottom); ++j)
                        count += row ? ink(j, from + i * direction) : ink(from + i * direction, j);
                    most = std::max(most, count);
                }
                return double(most) / (row ? wide : tall);
            };
            return side(true, b.top, 1) + side(true, b.bottom - 1, -1) + side(false, b.left, 1) + side(false, b.right - 1, -1) >= 2;
        };
        if (std::count_if(found.cbegin(), found.cend(), panel) < 2)
            found.clear();
        return found;
    };
    // The gutters are usually the color the page's edge mostly is; where the
    // art runs to the edge instead, as on many scanned pages, they're paper.
    QList<Box> found = detect(median(reds), median(greens), median(blues));
    if (found.size() < 2)
        found = detect(255, 255, 255);
    if (found.size() < 2)
        return {};
    QList<QRectF> panels;
    for (const Box &b : std::as_const(found))
        panels << QRectF(double(b.left) / width, double(b.top) / height, double(b.right - b.left) / width,
                         double(b.bottom - b.top) / height);
    return panels;
}

QImage Book::cover(int height) const {
    if (encrypted)
        return {};
    QImage image;
    switch (kind) {
    case Kind::Epub:
    case Kind::Json: image = resource(m_coverPath); break;
    case Kind::Pdf:
    case Kind::Comic: image = renderPage(0, QSize(height * 2, height)); break;
    default: break;
    }
    if (!image.isNull() && image.height() > height)
        image = image.scaledToHeight(height, Qt::SmoothTransformation);
    return image;
}

QString Book::titleFromFileName(const QString &path) {
    QString name = QFileInfo(path).completeBaseName();
    name.replace('_', ' ').replace(QRegularExpression("(?<=\\S)-(?=\\S)"), " ");
    name = name.simplified();
    // All in lower case, as file names often are: each word capitalized.
    if (name == name.toLower()) {
        QStringList words = name.split(' ');
        for (QString &word : words)
            if (!word.isEmpty())
                word[0] = word[0].toUpper();
        name = words.join(' ');
    }
    return name.isEmpty() ? QFileInfo(path).fileName() : name;
}

qint64 Book::wordsBefore(int section, double position) const {
    qint64 before = 0;
    for (int i = 0; i < std::min<int>(section, int(words.size())); ++i)
        if (reading.value(i, true))
            before += words[i];
    if (section >= 0 && section < words.size() && reading.value(section, true))
        before += qint64(std::clamp(position, 0.0, 1.0) * words[section]);
    return before;
}

qint64 Book::totalWords() const {
    qint64 total = 0;
    for (int i = 0; i < words.size(); ++i)
        if (reading.value(i, true))
            total += words[i];
    return total;
}

namespace {

// Poppler calls are serialized across documents. A draw or turn takes
// the write lock so it goes ahead of a scan asking for its next page.
// Only one scan at a time may hold the read lock, even across searches.
QReadWriteLock pdfLock;
QMutex pdfScanMutex;
struct PdfScanPage {
    QMutexLocker<QMutex> scan{&pdfScanMutex};
    QReadLocker page{&pdfLock};
};

// A fresh document for every use, as Signed does: poppler 26.08 hangs or
// aborts when one document draws a page again after drawing another, and
// loading only parses the cross-reference table, a millisecond or two.
std::unique_ptr<Poppler::Document> openPdf(const QString &path, const QByteArray &password) {
    std::unique_ptr<Poppler::Document> document = Poppler::Document::load(path, password, password);
    if (!document || document->isLocked())
        return nullptr;
    document->setRenderHint(Poppler::Document::Antialiasing);
    document->setRenderHint(Poppler::Document::TextAntialiasing);
    document->setRenderHint(Poppler::Document::TextHinting);
    return document;
}

} // namespace

bool Book::loadPdf(Error *error, const QString &password) {
    QWriteLocker lock(&pdfLock);
    m_password = password.toUtf8();
    std::unique_ptr<Poppler::Document> document = Poppler::Document::load(path, m_password, m_password);
    if (!document) {
        *error = Error::Unreadable;
        return false;
    }
    if (document->isLocked()) {
        *error = password.isEmpty() ? Error::Locked : Error::WrongPassword;
        return false;
    }
    encrypted = document->isEncrypted();
    const QString metaTitle = document->info("Title").simplified();
    if (!metaTitle.isEmpty())
        title = metaTitle;
    author = document->info("Author").simplified();
    const int count = document->numPages();
    lock.unlock();
    for (int index = 0; index < count; ++index) {
        PdfScanPage guard;
        const std::unique_ptr<Poppler::Page> page = document->page(index);
        const QSizeF size = page ? page->pageSizeF() : QSizeF();
        aspects << (size.height() > 0 ? size.width() / size.height() : 1.0 / 1.4142);
    }

    std::function<void(const QVector<Poppler::OutlineItem> &, int)> walk = [&](const QVector<Poppler::OutlineItem> &items,
                                                                              int depth) {
        for (const Poppler::OutlineItem &item : items) {
            const auto destination = item.destination();
            const int page = destination ? destination->pageNumber() - 1 : -1;
            if (page >= 0 && page < aspects.size() && !item.name().trimmed().isEmpty())
                toc << TocEntry{item.name().simplified(), page, depth, {}};
            walk(item.children(), depth + 1);
        }
    };
    lock.relock();
    walk(document->outline(), 0);
    return true;
}

// The series an EPUB's package names it a volume of, and which: EPUB 3's
// collection of type "series" (a "set" is a list it's on, as "100 best
// novels", not a series), or Calibre's own. Its place may be a fraction.
void Book::readSeries(const QByteArray &opf, QString *series, double *index) {
    QHash<QString, QString> names, types, positions;
    QString calibreSeries, calibreIndex;
    QXmlStreamReader xml(xmlEntities(opf));
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement || xml.name() != u"meta")
            continue;
        const auto attributes = xml.attributes();
        const QString property = attributes.value("property").toString();
        const QString name = attributes.value("name").toString();
        if (name == u"calibre:series")
            calibreSeries = attributes.value("content").toString().simplified();
        else if (name == u"calibre:series_index")
            calibreIndex = attributes.value("content").toString();
        else if (property == u"belongs-to-collection")
            names.insert(attributes.value("id").toString(),
                         xml.readElementText(QXmlStreamReader::IncludeChildElements).simplified());
        else if (property == u"collection-type" || property == u"group-position") {
            const QString refines = attributes.value("refines").toString().mid(1);
            (property == u"collection-type" ? types : positions)
                .insert(refines, xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed());
        }
    }
    // The first named a series, in the package's own order.
    QXmlStreamReader order(xmlEntities(opf));
    while (!order.atEnd()) {
        if (order.readNext() != QXmlStreamReader::StartElement || order.name() != u"meta"
            || order.attributes().value("property") != u"belongs-to-collection")
            continue;
        const QString id = order.attributes().value("id").toString();
        if (types.value(id) == u"series" && !names.value(id).isEmpty()) {
            *series = names.value(id);
            *index = positions.value(id).toDouble();
            return;
        }
    }
    if (!calibreSeries.isEmpty()) {
        *series = calibreSeries;
        *index = calibreIndex.toDouble();
    }
}

bool Book::readSeries(const QString &path, QString *series, double *index) {
    QList<Entry> entries;
    Error error = Error::None;
    if (!readArchive(path, &entries, &error, [](const QString &name) {
            return name == u"META-INF/container.xml" || name.endsWith(u".opf", Qt::CaseInsensitive);
        }))
        return false;
    QHash<QString, QByteArray> files;
    for (Entry &entry : entries)
        files.insert(entry.name, std::move(entry.data));
    QXmlStreamReader container(files.value("META-INF/container.xml"));
    while (!container.atEnd())
        if (container.readNext() == QXmlStreamReader::StartElement && container.name() == u"rootfile") {
            const QByteArray opf = files.value(container.attributes().value("full-path").toString());
            if (opf.isEmpty())
                return false;
            readSeries(opf, series, index);
            return true;
        }
    return false;
}

bool Book::loadEpub(Error *error) {
    QList<Entry> entries;
    if (!readArchive(path, &entries, error))
        return false;
    QHash<QString, QByteArray> files;
    for (Entry &entry : entries)
        files.insert(entry.name, std::move(entry.data));

    QXmlStreamReader container(files.value("META-INF/container.xml"));
    QString opfPath;
    while (!container.atEnd() && opfPath.isEmpty())
        if (container.readNext() == QXmlStreamReader::StartElement && container.name() == u"rootfile")
            opfPath = container.attributes().value("full-path").toString();
    if (opfPath.isEmpty() || !files.contains(opfPath)) {
        *error = Error::Unreadable;
        return false;
    }

    struct Item {
        QString path, type, properties;
    };
    // A book sold with copy protection lists its enciphered files here. Fonts
    // are listed too when only scrambled, which leaves the book readable, so
    // it is the chapters named that tell.
    bool enciphered = false;
    QXmlStreamReader encryption(files.value("META-INF/encryption.xml"));
    while (!encryption.atEnd() && !enciphered)
        if (encryption.readNext() == QXmlStreamReader::StartElement && encryption.name() == u"CipherReference") {
            const QString uri = encryption.attributes().value("URI").toString().toLower();
            enciphered = uri.endsWith(".xhtml") || uri.endsWith(".html") || uri.endsWith(".htm") || uri.endsWith(".xml");
        }
    if (enciphered) {
        *error = Error::Protected;
        return false;
    }
    QHash<QString, Item> manifest;
    QStringList spine;
    QString ncxId, coverId;
    readSeries(files.value(opfPath), &series, &seriesIndex);
    QXmlStreamReader opf(xmlEntities(files.value(opfPath)));
    while (!opf.atEnd()) {
        if (opf.readNext() != QXmlStreamReader::StartElement)
            continue;
        const auto name = opf.name();
        const auto attributes = opf.attributes();
        if (name == u"title" && opf.namespaceUri().contains(u"purl.org/dc")) {
            const QString text = opf.readElementText(QXmlStreamReader::IncludeChildElements).simplified();
            if (!text.isEmpty() && title == titleFromFileName(path))
                title = text;
        } else if (name == u"meta" && attributes.value("name") == u"cover") {
            coverId = attributes.value("content").toString();
        } else if (name == u"creator" && author.isEmpty()) {
            author = opf.readElementText(QXmlStreamReader::IncludeChildElements).simplified();
        } else if (name == u"item") {
            manifest.insert(attributes.value("id").toString(),
                            {resolve(opfPath, attributes.value("href").toString()),
                             attributes.value("media-type").toString(), attributes.value("properties").toString()});
        } else if (name == u"spine") {
            ncxId = attributes.value("toc").toString();
            rightToLeft = attributes.value("page-progression-direction") == u"rtl";
        } else if (name == u"itemref") {
            const Item item = manifest.value(attributes.value("idref").toString());
            if (!item.path.isEmpty() && files.contains(item.path))
                spine << item.path;
        }
    }
    // The cover: EPUB 3 marks it, EPUB 2 names it in a meta, and some books
    // only call the file so.
    for (auto it = manifest.cbegin(); it != manifest.cend() && m_coverPath.isEmpty(); ++it)
        if (it->properties.split(' ').contains("cover-image") && files.contains(it->path))
            m_coverPath = it->path;
    if (m_coverPath.isEmpty() && manifest.contains(coverId) && files.contains(manifest.value(coverId).path))
        m_coverPath = manifest.value(coverId).path;
    for (auto it = manifest.cbegin(); it != manifest.cend() && m_coverPath.isEmpty(); ++it)
        if (it->type.startsWith("image/") && QFileInfo(it->path).completeBaseName().toLower().contains("cover")
            && files.contains(it->path))
            m_coverPath = it->path;

    // The images chapters show stay in the book, drawn by the provider on demand.
    QHash<QString, QSize> imageSizes;
    QSet<QString> inkImages;
    for (const Item &item : std::as_const(manifest)) {
        if (item.type.startsWith("image/") && files.contains(item.path)) {
            m_resources.insert(item.path, files.value(item.path));
            imageSizes.insert(item.path, imageSize(files.value(item.path)));
            // A photograph has no transparent ground, so only the formats
            // that can are looked at, and only at a small size.
            if (item.type != "image/jpeg" && isInk(smallImage(files.value(item.path))))
                inkImages.insert(item.path);
        }
    }

    auto image = [&](const QString &chapter, const QString &src, const QString &alt) {
        const QString resource = resolve(chapter, decodeHtml(src));
        if (!m_resources.contains(resource))
            return alt.isEmpty() ? QString() : "<i>" + escapeAttribute(alt) + "</i>";
        const QSize size = imageSizes.value(resource);
        QString tag = "<img src=\"" + (inkImages.contains(resource) ? inkUrl(id, resource) : resourceUrl(id, resource)) + "\"";
        if (size.isValid())
            tag += QString(" width=\"%1\" height=\"%2\"").arg(size.width()).arg(size.height());
        return tag + " />";
    };

    static const QRegularExpression bodyPattern("<body[^>]*>(.*)</body>", QRegularExpression::DotMatchesEverythingOption
                                                                              | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression dropPattern("<\\?xml.*?\\?>|<!--.*?-->",
                                                QRegularExpression::DotMatchesEverythingOption
                                                    | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression svgPattern("<svg\\b.*?</svg\\s*>", QRegularExpression::DotMatchesEverythingOption
                                                                           | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression svgImagePattern("<image\\b[^>]*>", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression imgPattern("<img\\b[^>]*>", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression linkPattern("<a\\b[^>]*>", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression stylePattern("\\sstyle\\s*=\\s*(\"[^\"]*\"|'[^']*')",
                                                 QRegularExpression::CaseInsensitiveOption);

    auto replaceAll = [](const QString &text, const QRegularExpression &pattern,
                         const std::function<QString(const QRegularExpressionMatch &)> &with) {
        QString out;
        qsizetype last = 0;
        for (auto it = pattern.globalMatch(text); it.hasNext();) {
            const auto match = it.next();
            out += text.mid(last, match.capturedStart() - last) + with(match);
            last = match.capturedEnd();
        }
        return out + text.mid(last);
    };

    // Each stylesheet is read once, however many chapters link to it, and
    // each set of them made ready once, however many chapters share it.
    QHash<QString, std::shared_ptr<Styling::Sheet>> sheets;
    QHash<QString, std::shared_ptr<const Styling::Rules>> compiled;
    auto sheet = [&](const QString &path) {
        auto &cached = sheets[path];
        if (!cached)
            cached = std::make_shared<Styling::Sheet>(Styling::Sheet::parse(decodeText(files.value(path))));
        return cached;
    };

    // Each chapter's sheets, made ready one after another, since those are
    // shared between chapters; then the chapters themselves, all at once.
    struct Prepared {
        QByteArray xhtml;
        std::shared_ptr<const Styling::Rules> rules;
        QList<std::shared_ptr<Styling::Sheet>> held;
    };
    QList<Prepared> prepared;
    for (int index = 0; index < spine.size(); ++index) {
        const QString &chapter = spine[index];
        // The book's own styling, resolved onto each element. A chapter that
        // isn't well-formed XML is read as plain HTML, with only its inline styles.
        const QByteArray xhtml = xmlEntities(files.value(chapter));
        QStringList hrefs, inlineCss;
        Styling::linkedSheets(xhtml, &hrefs, &inlineCss);
        QList<std::shared_ptr<Styling::Sheet>> held;
        for (const QString &href : std::as_const(hrefs))
            if (const QString path = resolve(chapter, href); files.contains(path))
                held << sheet(path);
        for (const QString &css : std::as_const(inlineCss))
            held << std::make_shared<Styling::Sheet>(Styling::Sheet::parse(css));
        QList<const Styling::Sheet *> cascade;
        for (const auto &s : std::as_const(held))
            cascade << s.get();
        std::shared_ptr<const Styling::Rules> rules;
        if (inlineCss.isEmpty()) {
            const QString key = hrefs.join('\n') + '|' + QFileInfo(chapter).path();
            auto &known = compiled[key];
            if (!known)
                known = Styling::compile(cascade);
            rules = known;
        } else {
            rules = Styling::compile(cascade);
        }
        prepared << Prepared{xhtml, rules, held};
    }
    QHash<QString, int> spineIndex;
    for (int index = 0; index < spine.size(); ++index)
        spineIndex.insert(spine[index], index);

    struct Done {
        QString html;
        QHash<QString, QString> notes;
        bool read = true;
    };
    QList<int> order(spine.size());
    std::iota(order.begin(), order.end(), 0);
    const QList<Done> done = QtConcurrent::blockingMapped(order, [&](int index) {
        const QString &chapter = spine[index];
        const QByteArray &xhtml = prepared[index].xhtml;
        const Styling::Rules &rules = *prepared[index].rules;
        Done result;
        // Title pages, the imprint, the contents and the notes are there to
        // look at or look up, not to read through, as EPUB 3 marks them.
        {
            static const QRegularExpression marked("<(?:body|section)\\b[^>]*\\bepub:type\\s*=\\s*\"([^\"]*)\"");
            static const QStringList aside = {"titlepage", "halftitlepage", "imprint", "copyright-page", "colophon",
                                              "uncopyright", "toc", "landmarks", "loi", "lot", "endnotes", "footnotes",
                                              "rearnotes", "cover", "index"};
            bool read = true;
            int checked = 0;
            for (auto it = marked.globalMatch(QString::fromUtf8(xhtml)); it.hasNext() && checked < 2; ++checked)
                for (const QString &kind : it.next().captured(1).split(' ', Qt::SkipEmptyParts))
                    if (aside.contains(kind))
                        read = false;
            result.read = read;
        }
        QHash<QString, QString> chapterNotes;
        QString html = Styling::apply(xhtml, rules, &chapterNotes);
        const bool styled = !html.isNull();
        if (!styled) {
            html = decodeText(files.value(chapter));
            const auto body = bodyPattern.match(html);
            if (body.hasMatch())
                html = body.captured(1);
            html = withoutBlocks(html).remove(dropPattern);
        }
        // Images, SVG covers and links, the same in the chapter and its notes.
        auto finish = [&](QString text) {
            // Images first, so the ones the SVG pass makes aren't rewritten again.
            text = replaceAll(text, imgPattern, [&](const QRegularExpressionMatch &match) {
                return image(chapter, attribute(match.captured(), "src"), decodeHtml(attribute(match.captured(), "alt")));
            });
            // A cover is often an SVG wrapping one image: keep only the image.
            text = replaceAll(text, svgPattern, [&](const QRegularExpressionMatch &svg) {
                QString images;
                for (auto it = svgImagePattern.globalMatch(svg.captured()); it.hasNext();) {
                    const QString tag = it.next().captured();
                    QString href = attribute(tag, "xlink:href");
                    if (href.isEmpty())
                        href = attribute(tag, "href");
                    images += image(chapter, href, {});
                }
                return images;
            });
            // Links to other chapters are followed inside the reader; the rest
            // open in the browser. An anchor keeps its id, which a link or the
            // contents may point at, and its style, as a footnote's raised number has.
            text = replaceAll(text, linkPattern, [&](const QRegularExpressionMatch &match) {
                const QString tag = match.captured();
                QString kept;
                for (const QString name : {"id", "name", "style"})
                    if (const QString value = attribute(tag, name); !value.isEmpty())
                        kept += ' ' + name + "=\"" + value + '"';
                const QString href = decodeHtml(attribute(tag, "href"));
                if (href.isEmpty())
                    return "<a" + kept + ">";
                if (!QUrl(href).scheme().isEmpty())
                    return "<a href=\"" + escapeAttribute(href) + "\"" + kept + ">";
                const int target = spineIndex.value(resolve(chapter, href), -1);
                const QString fragment = QUrl(href).fragment(QUrl::FullyDecoded);
                return target < 0 ? "<a" + kept + ">"
                                  : QString("<a href=\"omaread:%1%2\"%3>")
                                        .arg(target)
                                        .arg(fragment.isEmpty() ? QString() : "#" + escapeAttribute(fragment), kept);
            });
            if (!styled)
                text = replaceAll(text, stylePattern, [&](const QRegularExpressionMatch &match) {
                    const QString style = keptStyle(decodeHtml(match.captured(1).mid(1, match.captured(1).size() - 2)));
                    return style.isEmpty() ? QString() : " style=\"" + escapeAttribute(style) + "\"";
                });
            return text;
        };
        result.html = finish(html).trimmed();
        for (auto it = chapterNotes.cbegin(); it != chapterNotes.cend(); ++it)
            result.notes.insert(QString("%1#%2").arg(index).arg(it.key()), finish(it.value()));
        return result;
    });
    for (const Done &chapter : done) {
        sections << chapter.html;
        aspects << 0;
        reading << chapter.read;
        notes.insert(chapter.notes);
    }

    // The table of contents: EPUB 3's nav document, or EPUB 2's NCX.
    QString navPath, ncxPath = manifest.value(ncxId).path;
    for (const Item &item : std::as_const(manifest)) {
        if (item.properties.split(' ').contains("nav"))
            navPath = item.path;
        if (ncxPath.isEmpty() && item.type == "application/x-dtbncx+xml")
            ncxPath = item.path;
    }
    auto addEntry = [&](const QString &from, const QString &entryTitle, const QString &href, int depth) {
        const int section = int(spine.indexOf(resolve(from, href)));
        if (section >= 0 && !entryTitle.isEmpty())
            toc << TocEntry{entryTitle, section, std::max(0, depth), QUrl(href).fragment(QUrl::FullyDecoded)};
    };
    if (!navPath.isEmpty()) {
        QXmlStreamReader nav(xmlEntities(files.value(navPath)));
        int navDepth = 0, listDepth = 0;
        bool inToc = false;
        while (!nav.atEnd()) {
            const auto token = nav.readNext();
            if (token == QXmlStreamReader::StartElement) {
                if (nav.name() == u"nav") {
                    ++navDepth;
                    const QString type = nav.attributes().value("http://www.idpf.org/2007/ops", "type").toString();
                    inToc = type.split(' ').contains("toc");
                } else if (inToc && nav.name() == u"ol") {
                    ++listDepth;
                } else if (inToc && nav.name() == u"a") {
                    const QString href = nav.attributes().value("href").toString();
                    addEntry(navPath, nav.readElementText(QXmlStreamReader::IncludeChildElements).simplified(), href,
                             listDepth - 1);
                }
            } else if (token == QXmlStreamReader::EndElement) {
                if (nav.name() == u"nav" && --navDepth == 0)
                    inToc = false;
                else if (inToc && nav.name() == u"ol")
                    --listDepth;
            }
        }
    }
    if (toc.isEmpty() && !ncxPath.isEmpty()) {
        QXmlStreamReader ncx(xmlEntities(files.value(ncxPath)));
        int depth = -1;
        QString label;
        while (!ncx.atEnd()) {
            const auto token = ncx.readNext();
            if (token == QXmlStreamReader::StartElement) {
                if (ncx.name() == u"navPoint")
                    ++depth;
                else if (ncx.name() == u"text" && depth >= 0)
                    label = ncx.readElementText().simplified();
                else if (ncx.name() == u"content" && depth >= 0)
                    addEntry(ncxPath, label, ncx.attributes().value("src").toString(), depth);
            } else if (token == QXmlStreamReader::EndElement && ncx.name() == u"navPoint") {
                --depth;
            }
        }
    }
    return true;
}

bool Book::loadComic(Error *error) {
    QList<Entry> entries;
    if (!readArchive(path, &entries, error))
        return false;
    // ComicInfo.xml, as comic readers and taggers write it: the series and
    // number, the writer, and whether it's a manga read right to left.
    for (const Entry &entry : std::as_const(entries)) {
        if (QFileInfo(entry.name).fileName().compare("ComicInfo.xml", Qt::CaseInsensitive) != 0)
            continue;
        QXmlStreamReader xml(entry.data);
        QString series, number, name;
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement)
                continue;
            const auto element = xml.name();
            if (element == u"Series")
                series = xml.readElementText().simplified();
            else if (element == u"Number")
                number = xml.readElementText().simplified();
            else if (element == u"Title")
                name = xml.readElementText().simplified();
            else if (element == u"Writer" && author.isEmpty())
                author = xml.readElementText().simplified();
            else if (element == u"Manga")
                rightToLeft = xml.readElementText().simplified() == u"YesAndRightToLeft";
        }
        if (!series.isEmpty())
            title = series + (number.isEmpty() ? QString() : " " + number) + (name.isEmpty() ? QString() : ": " + name);
        else if (!name.isEmpty())
            title = name;
        break;
    }
    entries.removeIf([](const Entry &entry) {
        const QString name = QFileInfo(entry.name).fileName();
        return !isImageName(entry.name) || name.startsWith('.') || entry.name.startsWith("__MACOSX/");
    });
    // The C locale ignores numeric mode. Keep the same page order across
    // language changes so a bookmark always refers to the same picture.
    QCollator collator(QLocale::English);
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(entries.begin(), entries.end(),
              [&](const Entry &a, const Entry &b) { return collator.compare(a.name, b.name) < 0; });
    for (Entry &entry : entries) {
        const QSize size = imageSize(entry.data);
        if (size.isEmpty() || !isPicture(entry.data))
            continue;
        aspects << double(size.width()) / size.height();
        m_pages << std::move(entry.data);
    }
    return true;
}

bool Book::loadMarkdown(Error *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = Error::Unreadable;
        return false;
    }
    const QString text = decodeText(file.readAll());
    if (text.trimmed().isEmpty()) {
        *error = Error::Empty;
        return false;
    }
    static const QRegularExpression heading("^(#{1,2})[ \\t]+(.+?)[ \\t#]*$");
    static const QRegularExpression fence("^\\s*(```|~~~)");
    // A chapter starts at every first- and second-level heading outside code.
    // Headings with nothing under them yet, such as a book's `# Title` right
    // before its first `## Chapter`, stay with the chapter that follows rather
    // than making a page of their own with only a heading on it.
    QString current;
    bool inFence = false, titled = false, hasBody = false;
    for (const QString &line : text.split('\n')) {
        if (fence.match(line).hasMatch())
            inFence = !inFence;
        const auto match = inFence ? QRegularExpressionMatch() : heading.match(line);
        if (match.hasMatch()) {
            if (hasBody) {
                sections << current;
                aspects << 0;
                current.clear();
                hasBody = false;
            }
            toc << TocEntry{match.captured(2).trimmed(), int(sections.size()), int(match.captured(1).size()) - 1, {}};
            if (!titled && match.captured(1) == "#") {
                title = match.captured(2).trimmed();
                titled = true;
            }
        } else if (!line.trimmed().isEmpty()) {
            hasBody = true;
        }
        current += line + '\n';
    }
    if (!current.trimmed().isEmpty() || sections.isEmpty()) {
        sections << current;
        aspects << 0;
    }
    // A heading at the very end, with nothing under it, has no section.
    toc.removeIf([&](const TocEntry &entry) { return entry.section >= sections.size(); });
    return true;
}

bool Book::loadText(Error *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = Error::Unreadable;
        return false;
    }
    const QString text = decodeText(file.readAll()).replace("\r\n", "\n").replace('\r', '\n');
    if (text.trimmed().isEmpty()) {
        *error = Error::Empty;
        return false;
    }
    // Cut at paragraph breaks, never inside one; a paragraph longer than a
    // section, as when a text has no blank lines at all, is cut between lines.
    static const QRegularExpression blankLine("\n[ \t]*\n");
    QString current;
    auto add = [&](const QString &piece, const QString &joint) {
        if (!current.isEmpty() && current.size() + piece.size() > textSectionLength) {
            sections << current;
            aspects << 0;
            current.clear();
        }
        current += (current.isEmpty() ? QString() : joint) + piece;
    };
    for (const QString &paragraph : text.split(blankLine)) {
        if (paragraph.size() <= textSectionLength) {
            add(paragraph, "\n\n");
            continue;
        }
        bool first = true;
        for (const QString &line : paragraph.split('\n')) {
            add(line, first ? "\n\n" : "\n");
            first = false;
        }
    }
    if (!current.isEmpty()) {
        sections << current;
        aspects << 0;
    }
    return true;
}

QString Book::kindName() const {
    switch (kind) {
    case Kind::Pdf: return "pdf";
    case Kind::Epub: return "epub";
    case Kind::Comic: return "comic";
    case Kind::Markdown: return "markdown";
    case Kind::Text: return "text";
    case Kind::Json: return "json";
    }
    return "text";
}

int Book::sectionForLink(const QString &link, QString *fragment) const {
    if (!link.startsWith("omaread:"))
        return -1;
    const QString target = link.mid(8);
    bool ok = false;
    const int section = target.section('#', 0, 0).toInt(&ok);
    if (fragment)
        *fragment = target.contains('#') ? decodeHtml(target.section('#', 1)) : QString();
    return ok && section >= 0 && section < sectionCount() ? section : -1;
}

int Book::fragmentOffset(int section, const QString &fragment) const {
    if (fragment.isEmpty() || paged() || section < 0 || section >= sections.size() || !isRichText())
        return -1;
    const QString &html = sections[section];
    const QRegularExpression target("<(\\w+)[^>]*\\b(id|name)\\s*=\\s*([\"'])" + QRegularExpression::escape(fragment) + "\\3",
                                    QRegularExpression::CaseInsensitiveOption);
    const auto match = target.match(html);
    if (!match.hasMatch())
        return -1;
    // The text before the element is what the window lays out before it, and
    // an element that starts a block of its own comes after one more break.
    static const QStringList blocks = {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "section", "article", "li",
                                       "blockquote", "pre", "table", "tr", "ul", "ol", "header", "aside", "figure"};
    QTextDocument document;
    document.setHtml(html.left(match.capturedStart()));
    const int before = int(document.toPlainText().size());
    return before + (before > 0 && blocks.contains(match.captured(1).toLower()) ? 1 : 0);
}

void Book::preparePlainText() const {
    {
        QMutexLocker lock(&m_plainMutex);
        if (!m_plain.isEmpty() || paged())
            return;
    }
    // Made without holding the lock, so a section asked for meanwhile, as the
    // window's skimming asks, isn't kept waiting for the whole book.
    QList<int> all(sections.size());
    std::iota(all.begin(), all.end(), 0);
    const Kind kind = this->kind;
    const QStringList plain = QtConcurrent::blockingMapped(all, [this, kind](int section) {
        if (kind == Kind::Text)
            return sections[section];
        QTextDocument document;
        if (kind == Kind::Markdown)
            document.setMarkdown(sections[section]);
        else
            document.setHtml(sections[section]);
        return document.toPlainText();
    });
    QMutexLocker lock(&m_plainMutex);
    if (m_plain.isEmpty())
        m_plain = plain;
}

QString Book::plainText(int section) const {
    if (section < 0 || section >= sectionCount())
        return {};
    {
        QMutexLocker lock(&m_plainMutex);
        if (section < m_plain.size())
            return m_plain[section];
    }
    switch (kind) {
    case Kind::Pdf: {
        QWriteLocker lock(&pdfLock);
        const auto document = openPdf(path, m_password);
        const auto page = document ? document->page(section) : nullptr;
        return page ? page->text(QRectF()) : QString();
    }
    case Kind::Comic: return {};
    case Kind::Epub:
    case Kind::Json: {
        QTextDocument document;
        document.setHtml(sections[section]);
        return document.toPlainText();
    }
    case Kind::Markdown: {
        QTextDocument document;
        document.setMarkdown(sections[section]);
        return document.toPlainText();
    }
    case Kind::Text: return sections[section];
    }
    return {};
}

QString Book::pageText(int index, const QRectF &area) const {
    if (kind != Kind::Pdf || index < 0 || index >= aspects.size())
        return {};
    QWriteLocker lock(&pdfLock);
    const auto document = openPdf(path, m_password);
    const auto page = document ? document->page(index) : nullptr;
    if (!page)
        return {};
    const QSizeF size = page->pageSizeF();
    return page->text(QRectF(area.x() * size.width(), area.y() * size.height(), area.width() * size.width(),
                             area.height() * size.height()))
        .trimmed();
}

QList<PageLink> Book::pageLinks(int index) const {
    QList<PageLink> links;
    if (kind != Kind::Pdf || index < 0 || index >= aspects.size())
        return links;
    QWriteLocker lock(&pdfLock);
    const auto document = openPdf(path, m_password);
    const auto page = document ? document->page(index) : nullptr;
    if (!page)
        return links;
    for (const auto &link : page->links()) {
        PageLink found{link->linkArea().normalized(), -1, {}};
        if (link->linkType() == Poppler::Link::Goto) {
            const auto *go = static_cast<const Poppler::LinkGoto *>(link.get());
            if (!go->isExternal())
                found.page = go->destination().pageNumber() - 1;
        } else if (link->linkType() == Poppler::Link::Browse) {
            found.url = static_cast<const Poppler::LinkBrowse *>(link.get())->url();
        }
        if ((found.page >= 0 && found.page < aspects.size()) || !found.url.isEmpty())
            links << found;
    }
    return links;
}

QList<SearchHit> Book::search(const QString &words, const std::atomic_bool *cancel) const {
    QList<SearchHit> hits;
    const QString needle = words.simplified();
    if (needle.isEmpty())
        return hits;
    if (kind == Kind::Pdf) {
        // Open the document once, but give the reader a turn between
        // pages. Only Poppler's calls need the lock, not the snippets.
        QWriteLocker lock(&pdfLock);
        const auto document = openPdf(path, m_password);
        const int count = document ? document->numPages() : 0;
        lock.unlock();
        const auto beforeClose = qScopeGuard([&lock] { lock.relock(); });
        for (int index = 0; index < count; ++index) {
            if (cancel && *cancel)
                break;
            QSizeF size;
            QList<QRectF> matches;
            QList<std::pair<QRectF, QString>> boxes;
            {
                PdfScanPage guard;
                const auto page = document->page(index);
                if (!page)
                    continue;
                matches = page->search(needle, Poppler::Page::IgnoreCase | Poppler::Page::IgnoreDiacritics);
                if (matches.isEmpty() || (cancel && *cancel))
                    continue;
                size = page->pageSizeF();
                // Asking Poppler for each match's line lays the whole
                // page out again. Take its words just once.
                for (const auto &box : page->textList())
                    boxes.append({box->boundingBox(), box->text()});
            }
            int occurrence = 0;
            auto lineAt = [&](const QRectF &rect) {
                QList<std::pair<double, QString>> words;
                for (const auto &[bounds, text] : std::as_const(boxes)) {
                    if (bounds.center().y() >= rect.top() && bounds.center().y() <= rect.bottom())
                        words.append({bounds.x(), text});
                }
                std::stable_sort(words.begin(), words.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
                QStringList line;
                for (const auto &word : words)
                    line << word.second;
                return line.join(' ').simplified();
            };
            for (const QRectF &rect : std::as_const(matches)) {
                if (cancel && *cancel)
                    return hits;
                SearchHit hit{index, occurrence++,
                              QRectF(rect.x() / size.width(), rect.y() / size.height(), rect.width() / size.width(),
                                     rect.height() / size.height()),
                              -1, {}, 0};
                // The words around it: the line it's on, across the page.
                const QString line = lineAt(rect);
                const qsizetype at = line.indexOf(needle, 0, Qt::CaseInsensitive);
                if (at >= 0) {
                    qsizetype from = std::max<qsizetype>(0, at - 60), to = std::min(line.size(), at + needle.size() + 90);
                    if (from > 0)
                        if (const qsizetype space = line.indexOf(' ', from); space >= 0 && space < at)
                            from = space + 1;
                    hit.context = (from > 0 ? QStringLiteral("…") : QString()) + line.mid(from, to - from)
                                  + (to < line.size() ? QStringLiteral("…") : QString());
                    hit.contextAt = int(at - from) + (from > 0 ? 1 : 0);
                }
                hits << hit;
            }
        }
        return hits;
    }
    preparePlainText();
    for (int section = 0; section < sections.size(); ++section) {
        if (cancel && *cancel)
            break;
        // The window lays text out with paragraph separators where this has
        // line breaks; both are one character, so the counts line up.
        const QString text = plainText(section);
        int occurrence = 0;
        for (qsizetype at = text.indexOf(needle, 0, Qt::CaseInsensitive); at >= 0;
             at = text.indexOf(needle, at + needle.size(), Qt::CaseInsensitive)) {
            // Words that begin with what was asked for, as a reader means it:
            // "lamp" finds "lamps", but "axe" never finds "waxed".
            if (at > 0 && (text[at - 1].isLetterOrNumber() || text[at - 1] == '\''
                           || text[at - 1] == QChar(0x2019)) && needle[0].isLetterOrNumber())
                continue;
            SearchHit hit{section, occurrence++, {}, int(at), {}, 0};
            // The words around it, cut at spaces, on one line.
            qsizetype from = std::max<qsizetype>(0, at - 60), to = std::min(text.size(), at + needle.size() + 90);
            if (from > 0)
                if (const qsizetype space = text.indexOf(' ', from); space >= 0 && space < at)
                    from = space + 1;
            if (to < text.size())
                if (const qsizetype space = text.lastIndexOf(' ', to); space > at + needle.size())
                    to = space;
            QString context = text.mid(from, to - from);
            for (QChar &c : context)
                if (c == '\n' || c == QChar::ParagraphSeparator || c == QChar::LineSeparator || c == '\t')
                    c = ' ';
            hit.context = (from > 0 ? QStringLiteral("…") : QString()) + context + (to < text.size() ? QStringLiteral("…") : QString());
            hit.contextAt = int(at - from) + (from > 0 ? 1 : 0);
            hits << hit;
        }
    }
    return hits;
}

QImage Book::renderPage(int page, const QSize &requested, const QColor &background, const QColor &foreground) const {
    if (page < 0 || page >= aspects.size())
        return {};
    const double aspect = aspects[page];
    QSize size = requested;
    if (!size.isValid() || size.isEmpty())
        size = QSize(1200, int(1200 / aspect));
    else
        size = QSizeF(aspect, 1).scaled(QSizeF(size), Qt::KeepAspectRatio).toSize();
    // Only rounded otherwise: the size asked for, as a pixel off would be stretched, and blur.
    if (std::abs(size.width() - requested.width()) <= 1 && std::abs(size.height() - requested.height()) <= 1)
        size = requested;
    size = size.boundedTo(QSize(8000, 8000)).expandedTo(QSize(1, 1));

    QImage image;
    if (kind == Kind::Pdf) {
        QWriteLocker lock(&pdfLock);
        const auto document = openPdf(path, m_password);
        const auto pdfPage = document ? document->page(page) : nullptr;
        if (pdfPage) {
            const QSizeF points = pdfPage->pageSizeF();
            image = pdfPage->renderToImage(72.0 * size.width() / points.width(), 72.0 * size.height() / points.height(),
                                           0, 0, size.width(), size.height()).convertToFormat(QImage::Format_RGB32);
        }
    } else if (page < m_pages.size()) {
        image = QImage::fromData(m_pages[page]);
        if (!image.isNull())
            image = image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    }
    if (image.isNull() || !background.isValid() || !foreground.isValid())
        return image;

    // A document's photographs would be negatives in a dark theme. They are
    // looked for once a page, in a drawing large enough to tell from words.
    if (kind == Kind::Pdf) {
        QList<QRectF> pictures;
        bool known = false;
        {
            QMutexLocker lock(&m_pictureMutex);
            known = m_pictures.contains(page);
            pictures = m_pictures.value(page);
        }
        if (!known) {
            const double shape = page < aspects.size() && aspects[page] > 0 ? aspects[page] : 0.7071;
            pictures = findPictures(image.width() >= 700 ? image : renderPage(page, QSize(900, qRound(900 / shape))));
            QMutexLocker lock(&m_pictureMutex);
            m_pictures.insert(page, pictures);
        }
        return themed(image, background, foreground, pictures);
    }

    // A tint keeps the page's lightness and swaps its colors for the theme's:
    // white paper becomes the background and black ink the foreground.
    QRgb ramp[256];
    for (int level = 0; level < 256; ++level) {
        const double t = level / 255.0;
        ramp[level] = qRgb(int(foreground.red() + (background.red() - foreground.red()) * t),
                           int(foreground.green() + (background.green() - foreground.green()) * t),
                           int(foreground.blue() + (background.blue() - foreground.blue()) * t));
    }
    for (int y = 0; y < image.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x)
            line[x] = ramp[qGray(line[x])];
    }
    return image;
}

QList<QRectF> Book::findPictures(const QImage &page) {
    if (page.width() < 80 || page.height() < 80)
        return {};
    const QImage image = page.convertToFormat(QImage::Format_Grayscale8);
    const int width = image.width(), height = image.height();
    // The page in tiles about a word's height, each with the shade of what
    // its marks are on: between a text's letters there is always some paper.
    const int tile = std::max(6, width / 80);
    const int columns = (width + tile - 1) / tile, rows = (height + tile - 1) / tile, count = columns * rows;
    QList<int> ground(count);
    QList<bool> marked(count);
    for (int at = 0; at < count; ++at) {
        const int left = at % columns * tile, top = at / columns * tile;
        const int right = std::min(width, left + tile), bottom = std::min(height, top + tile);
        int shades[256] = {}, darkest = 255;
        for (int y = top; y < bottom; ++y) {
            const uchar *line = image.constScanLine(y);
            for (int x = left; x < right; ++x) {
                ++shades[line[x]];
                darkest = std::min(darkest, int(line[x]));
            }
        }
        int above = (right - left) * (bottom - top) * 15 / 100, shade = 255;
        while (shade > 0 && (above -= shades[shade]) >= 0)
            --shade;
        ground[at] = shade;
        marked[at] = shade - darkest > 60;
    }
    // Every tile reached from one through neighbors that `joined` allows.
    const auto reachFrom = [&](int start, QList<bool> &seen, const auto &joined) {
        QList<int> reach{start};
        seen[start] = true;
        for (qsizetype i = 0; i < reach.size(); ++i) {
            const int at = reach[i], column = at % columns;
            const auto visit = [&](bool inside, int next) {
                if (!inside || seen[next] || !joined(at, next))
                    return;
                seen[next] = true;
                reach << next;
            };
            visit(column > 0, at - 1);
            visit(column + 1 < columns, at + 1);
            visit(at >= columns, at - columns);
            visit(at + columns < count, at + columns);
        }
        return reach;
    };
    const auto median = [&](const QList<int> &tiles) {
        QList<int> shades;
        shades.reserve(tiles.size());
        for (const int at : tiles)
            shades << ground[at];
        std::nth_element(shades.begin(), shades.begin() + shades.size() / 2, shades.end());
        return shades[shades.size() / 2];
    };

    // The paper is a light sheet that reaches the page's edge and changes
    // shade only slowly, as a scan does toward its spine. A sky does too: the
    // paper is white, or most of the page's edge, or has words on it.
    QList<bool> paper(count, false), seen(count, false);
    const int edge = 2 * (columns + rows) - 4;
    for (int start = 0; start < count; ++start) {
        if (seen[start])
            continue;
        const QList<int> sheet = reachFrom(start, seen, [&](int from, int to) { return std::abs(ground[from] - ground[to]) <= 8; });
        int onEdge = 0, words = 0;
        for (const int at : sheet) {
            const int column = at % columns, row = at / columns;
            onEdge += column == 0 || row == 0 || column == columns - 1 || row == rows - 1;
            words += marked[at];
        }
        const int shade = onEdge > 0 ? median(sheet) : 0;
        if (shade >= 235 || (shade >= 100 && (onEdge * 10 >= edge * 6 || (onEdge * 4 >= edge && words * 10 >= sheet.size()))))
            for (const int at : sheet)
                paper[at] = true;
    }

    QList<QRectF> pictures;
    seen = paper;
    for (int start = 0; start < count; ++start) {
        if (seen[start])
            continue;
        // Everything touching it that isn't paper, and the box around that.
        const QList<int> reach = reachFrom(start, seen, [](int, int) { return true; });
        QRect box(start % columns, start / columns, 1, 1);
        for (const int at : reach)
            box |= QRect(at % columns, at / columns, 1, 1);
        // Both against the width: a page can be any number of screens long.
        if (box.width() * tile < width * 0.05 || box.height() * tile < width * 0.05
            || reach.size() < box.width() * box.height() * 0.6)
            continue;
        // To the picture's own edge, which a tile only comes near: where it is
        // unlike the paper on that side, as a scan's sides can differ.
        // Tile by tile, and where there is none beside it, the side's usual.
        const auto paperIn = [&](const QRect &strip) {
            QList<int> sheet, tiles;
            for (int row = strip.top(); row <= strip.bottom(); ++row)
                for (int column = strip.left(); column <= strip.right(); ++column) {
                    const int at = row * columns + column;
                    const bool found = row >= 0 && column >= 0 && row < rows && column < columns && paper[at];
                    sheet << (found ? ground[at] : -1);
                    if (found)
                        tiles << at;
                }
            const int usual = tiles.isEmpty() ? -256 : median(tiles);
            std::replace(sheet.begin(), sheet.end(), -1, usual);
            return sheet;
        };
        const auto unlike = [](int shade, int sheet) { return std::abs(shade - sheet) > 12; };
        const QList<int> paperLeft = paperIn(QRect(box.left() - 1, box.top(), 1, box.height()));
        const QList<int> paperRight = paperIn(QRect(box.right() + 1, box.top(), 1, box.height()));
        const QList<int> paperTop = paperIn(QRect(box.left(), box.top() - 1, box.width(), 1));
        const QList<int> paperBottom = paperIn(QRect(box.left(), box.bottom() + 1, box.width(), 1));
        int left = box.left() * tile, top = box.top() * tile;
        int right = std::min(width, (box.right() + 1) * tile), bottom = std::min(height, (box.bottom() + 1) * tile);
        const auto columnFull = [&](int x, const QList<int> &sheet) {
            int other = 0;
            for (int y = top; y < bottom; ++y)
                other += unlike(image.constScanLine(y)[x], sheet[std::clamp(y / tile - box.top(), 0, box.height() - 1)]);
            return other * 3 > (bottom - top) * 2;
        };
        const auto rowFull = [&](int y, const QList<int> &sheet) {
            const uchar *line = image.constScanLine(y);
            int other = 0;
            for (int x = left; x < right; ++x)
                other += unlike(line[x], sheet[std::clamp(x / tile - box.left(), 0, box.width() - 1)]);
            return other * 3 > (right - left) * 2;
        };
        bool rectangular = reach.size() >= box.width() * box.height() * 0.88;
        if (rectangular) {
            for (int i = 0; i < tile && left > 0 && columnFull(left - 1, paperLeft); ++i) --left;
            for (int i = 0; i < tile && right < width && columnFull(right, paperRight); ++i) ++right;
            for (int i = 0; i < tile && top > 0 && rowFull(top - 1, paperTop); ++i) --top;
            for (int i = 0; i < tile && bottom < height && rowFull(bottom, paperBottom); ++i) ++bottom;
            // Back past any words close enough to be taken with it.
            for (int i = 0; i < tile * 3 && !columnFull(left, paperLeft); ++i) ++left;
            for (int i = 0; i < tile * 3 && !columnFull(right - 1, paperRight); ++i) --right;
            for (int i = 0; i < tile * 3 && !rowFull(top, paperTop); ++i) ++top;
            for (int i = 0; i < tile * 3 && !rowFull(bottom - 1, paperBottom); ++i) --bottom;
            // A small round one fills its tiles too, but not its corners.
            const auto cornerEmpty = [&](int x, int y, const QList<int> &sheet) {
                const int size = std::max(3, tile / 3);
                for (int down = 0; down < size; ++down)
                    for (int across = 0; across < size; ++across) {
                        const int atX = x == left ? left + across : right - 1 - across;
                        const int atY = y == top ? top + down : bottom - 1 - down;
                        if (unlike(image.constScanLine(atY)[atX], sheet[std::clamp(atX / tile - box.left(), 0, box.width() - 1)]))
                            return false;
                    }
                return true;
            };
            if (right - left > tile && bottom - top > tile)
                rectangular = !cornerEmpty(left, top, paperTop) && !cornerEmpty(right, top, paperTop)
                    && !cornerEmpty(left, bottom, paperBottom) && !cornerEmpty(right, bottom, paperBottom);
        }
        // A photograph has many tones, or, dark all over, many shades of a few.
        // A panel behind words has one or two, or is light and even all over.
        // Hatching is light too, but changes from every pixel to the next. Only
        // the inside counts: a flat shape's soft edge has every tone.
        qint64 shades[256] = {}, tones[16] = {}, changes = 0, all = 0;
        const auto taken = [&](int column, int row) {
            return column < 0 || row < 0 || column >= columns || row >= rows || !paper[row * columns + column];
        };
        for (const bool inside : {true, false}) {
            for (const int at : reach) {
                const int column = at % columns, row = at / columns;
                if (inside && !(taken(column - 1, row) && taken(column + 1, row) && taken(column, row - 1) && taken(column, row + 1)))
                    continue;
                const int toX = std::min(width, (column + 1) * tile), toY = std::min(height, (row + 1) * tile);
                for (int y = row * tile; y < toY; ++y) {
                    const uchar *line = image.constScanLine(y);
                    for (int x = column * tile; x < toX; ++x, ++all) {
                        ++shades[line[x]];
                        changes += x > 0 ? std::abs(line[x] - line[x - 1]) : 0;
                    }
                }
            }
            if (all > 0)
                break;
        }
        for (int shade = 0; shade < 256; ++shade)
            tones[shade / 16] += shades[shade];
        const auto fine = std::count_if(std::begin(shades), std::end(shades), [&](qint64 n) { return n * 200 >= all; });
        int many = 0;
        bool mostlyLight = false;
        for (int tone = 0; tone < 16; ++tone) {
            many += tones[tone] * 50 >= all;
            mostlyLight = mostlyLight || (tone >= 10 && (tones[tone] + (tone < 15 ? tones[tone + 1] : 0)) * 2 >= all);
        }
        if (many < 6 && fine < 16)
            continue;
        if (mostlyLight) {
            int pairs = 0, uneven = 0;
            for (const int at : reach)
                for (const int next : {at % columns + 1 < columns ? at + 1 : -1, at + columns < count ? at + columns : -1})
                    if (next >= 0 && !paper[next]) {
                        ++pairs;
                        uneven += std::abs(ground[at] - ground[next]) > 8;
                    }
            if (uneven * 10 < pairs || changes > all * 12)
                continue;
        }
        const auto keep = [&](int x, int y, int toX, int toY) {
            pictures << QRectF(QPointF(double(x) / width, double(y) / height), QPointF(double(toX) / width, double(toY) / height));
        };
        if (rectangular) {
            keep(left, top, right, bottom);
            continue;
        }
        // A round or turned one, or several that touch, line by line, so
        // the paper and words in the box's corners are the page's.
        QList<QPair<int, int>> spans(box.height(), {columns, -1});
        for (const int at : reach) {
            auto &span = spans[at / columns - box.top()];
            span = {std::min(span.first, at % columns), std::max(span.second, at % columns)};
        }
        // Outward from its tiles while there is picture, for the part of its
        // edge that is mostly paper, and inward past any paper.
        const auto keepLine = [&](int y) {
            const int row = std::clamp(y / tile - box.top(), 0, box.height() - 1);
            const auto &span = spans[row];
            const uchar *line = image.constScanLine(y);
            int from = span.first * tile, to = std::min(width, (span.second + 1) * tile);
            const int farLeft = std::max(0, from - tile), farRight = std::min(width, to + tile);
            while (from > farLeft && unlike(line[from - 1], paperLeft[row])) --from;
            while (to < farRight && unlike(line[to], paperRight[row])) ++to;
            while (from < to && !unlike(line[from], paperLeft[row])) ++from;
            while (to > from && !unlike(line[to - 1], paperRight[row])) --to;
            if (from < to)
                keep(from, y, to, y + 1);
            return from < to;
        };
        const int first = box.top() * tile, last = std::min(height, (box.bottom() + 1) * tile);
        for (int y = first; y < last; ++y)
            keepLine(y);
        for (int y = first - 1; y >= std::max(0, first - tile) && keepLine(y); --y) {}
        for (int y = last; y < std::min(height, last + tile) && keepLine(y); ++y) {}
    }
    return pictures;
}

QImage Book::themed(const QImage &page, const QColor &background, const QColor &foreground,
                    const QList<QRectF> &pictures) {
    QImage image = page.convertToFormat(QImage::Format_RGB32);
    int red[256], green[256], blue[256];
    for (int level = 0; level < 256; ++level) {
        const double t = level / 255.0;
        red[level] = int(foreground.red() + (background.red() - foreground.red()) * t);
        green[level] = int(foreground.green() + (background.green() - foreground.green()) * t);
        blue[level] = int(foreground.blue() + (background.blue() - foreground.blue()) * t);
    }
    // Most of a page is one white and one black, looked up at once.
    QRgb plain[256];
    for (int level = 0; level < 256; ++level)
        plain[level] = qRgb(red[level], green[level], blue[level]);
    QList<QRect> kept;
    for (const QRectF &picture : pictures)
        kept << QRect(QPoint(qRound(picture.left() * image.width()), qRound(picture.top() * image.height())),
                      QPoint(qRound(picture.right() * image.width()) - 1, qRound(picture.bottom() * image.height()) - 1));
    for (int y = 0; y < image.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        // Up to the next picture on this line, then on from its far side.
        const auto pictureFrom = [&](int x) {
            QPair<int, int> next(image.width(), image.width());
            for (const QRect &r : std::as_const(kept))
                if (y >= r.top() && y <= r.bottom() && r.right() >= x && r.left() < next.first)
                    next = {std::max(x, r.left()), r.right() + 1};
            return next;
        };
        auto next = pictureFrom(0);
        for (int x = 0; x < image.width(); ++x) {
            while (x >= next.first && x < image.width()) {
                x = next.second;
                next = pictureFrom(x);
            }
            if (x >= image.width())
                break;
            const int r = qRed(line[x]), g = qGreen(line[x]), b = qBlue(line[x]), grey = qGray(line[x]);
            if (r == g && g == b) {
                line[x] = plain[grey];
                continue;
            }
            // The lightness is the theme's; a color that is one, and not the
            // yellow of old paper or a letter's soft edge, is laid over it.
            const int strength = std::clamp(std::max({r, g, b}) - std::min({r, g, b}) - 24, 0, 48);
            line[x] = qRgb(std::clamp(red[grey] + (r - grey) * strength / 48, 0, 255),
                           std::clamp(green[grey] + (g - grey) * strength / 48, 0, 255),
                           std::clamp(blue[grey] + (b - grey) * strength / 48, 0, 255));
        }
    }
    return image;
}

QImage Book::resource(const QString &resourcePath) const {
    const auto it = m_resources.constFind(resourcePath);
    return it == m_resources.cend() ? QImage() : QImage::fromData(*it);
}

QString Book::resourceUrl(int bookId, const QString &resourcePath) {
    return QString("image://omaread/res/%1/%2").arg(bookId).arg(QString::fromLatin1(resourcePath.toUtf8().toHex()));
}

QString Book::inkUrl(int bookId, const QString &resourcePath) {
    return QString("image://omaread/ink/%1/%2").arg(bookId).arg(QString::fromLatin1(resourcePath.toUtf8().toHex()));
}

QString Book::withInk(const QString &html, const QColor &ink) {
    if (!ink.isValid())
        return html;
    static const QRegularExpression url("(image://omaread/ink/\\d+/[0-9a-f]+)\"");
    QString out = html;
    return out.replace(url, "\\1/" + ink.name().mid(1) + "\"");
}

bool Book::isInk(const QImage &source) {
    if (source.isNull() || !source.hasAlphaChannel())
        return false;
    const QImage image = source.convertToFormat(QImage::Format_ARGB32);
    qsizetype clear = 0, dark = 0, light = 0;
    for (int y = 0; y < image.height(); ++y) {
        const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const QRgb pixel = line[x];
            if (qAlpha(pixel) < 16) {
                ++clear;
                continue;
            }
            const int high = std::max({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            const int low = std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            // Grey only: a drawing in color stays as it is.
            if (high - low > 40)
                return false;
            ++(high < 128 ? dark : light);
        }
    }
    // Mostly ground, and drawn mostly in dark strokes. A light edge around
    // them, as Standard Ebooks' lettering has, fades out when inked.
    return dark > 0 && dark >= light && clear >= qsizetype(image.width()) * image.height() / 4;
}

QImage Book::inked(const QImage &source, const QColor &ink) {
    QImage image = source.convertToFormat(QImage::Format_ARGB32);
    const QRgb color = ink.rgb();
    for (int y = 0; y < image.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            // Darker strokes stay stronger: grey anti-aliasing fades out.
            const int darkness = 255 - qGray(line[x]);
            line[x] = qRgba(qRed(color), qGreen(color), qBlue(color), qAlpha(line[x]) * darkness / 255);
        }
    }
    return image;
}

QString Book::fitImages(const QString &html, int width) {
    static const QRegularExpression sized("<img src=\"([^\"]*)\" width=\"(\\d+)\" height=\"(\\d+)\"");
    QString out;
    qsizetype last = 0;
    if (width > 0) {
        for (auto it = sized.globalMatch(html); it.hasNext();) {
            const auto match = it.next();
            const int w = match.captured(2).toInt(), h = match.captured(3).toInt();
            out += html.mid(last, match.capturedStart() - last);
            if (w > width && w > 0)
                out += QString("<img src=\"%1\" width=\"%2\" height=\"%3\"").arg(match.captured(1)).arg(width).arg(
                    qMax(1, int(double(h) * width / w)));
            else
                out += match.captured();
            last = match.capturedEnd();
        }
    }
    out += html.mid(last);
    // A centered block holding only an image (see Styling): the left margin
    // that centers the image in the column.
    static const QRegularExpression centered(
        "margin-left: centered(\"[^>]*>\\s*<img src=\"[^\"]*\" width=\"(\\d+)\")");
    QString result;
    last = 0;
    for (auto it = centered.globalMatch(out); it.hasNext();) {
        const auto match = it.next();
        const int margin = width > 0 ? std::max(0, (width - match.captured(2).toInt()) / 2) : 0;
        result += out.mid(last, match.capturedStart() - last) + QString("margin-left: %1px").arg(margin)
                  + match.captured(1);
        last = match.capturedEnd();
    }
    result += out.mid(last);
    return result.replace("margin-left: centered", "margin-left: 0px");
}
