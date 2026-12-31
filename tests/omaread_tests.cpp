#include <QDir>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJSValue>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMimeData>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QtConcurrent>
#include <QtTest>

#include <QAbstractTextDocumentLayout>
#include <QAccessible>
#include <QBuffer>
#include <QPainter>
#include <QPdfWriter>
#include <QClipboard>
#include <QGuiApplication>
#include <QProcess>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QThread>

#include <archive.h>
#include <archive_entry.h>

#include "backend.h"
#include "book.h"
#include "calibre.h"
#include "onewindow.h"
#include "filepicker.h"
#include "pageprovider.h"
#include "stylesheet.h"
#include "textflow.h"
#include "theme.h"
#include "themefade.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A wheel event as Qt on Wayland sends it on a seat with a touchpad: from a
// device called a touchpad, the mouse's wheel included. A swipe comes in
// phases with a few pixels a step; a mouse's notch has no phase.
void sendScroll(QQuickWindow *window, QPointF at, int pixels, int angle, Qt::ScrollPhase phase) {
    static QPointingDevice touchpad("touchpad", 4242, QInputDevice::DeviceType::TouchPad,
                                    QPointingDevice::PointerType::Finger,
                                    QInputDevice::Capability::Position | QInputDevice::Capability::Scroll
                                        | QInputDevice::Capability::PixelScroll,
                                    1, 0);
    QWheelEvent event(at, window->mapToGlobal(at), QPoint(0, pixels), QPoint(0, angle), Qt::NoButton, Qt::NoModifier,
                      phase, false, Qt::MouseEventNotSynthesized, &touchpad);
    QCoreApplication::sendEvent(window, &event);
}

// A two-finger swipe: begun, so many steps of so many pixels, and ended.
void swipe(QQuickWindow *window, QPointF at, int steps, int pixels) {
    sendScroll(window, at, 0, 0, Qt::ScrollBegin);
    for (int i = 0; i < steps; ++i) {
        sendScroll(window, at, pixels, pixels * 12, Qt::ScrollUpdate);
        QTest::qWait(8);
    }
    sendScroll(window, at, 0, 0, Qt::ScrollEnd);
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}


// A ZIP with these files, in this order, as EPUBs and comics are.
bool writeZip(const QString &path, const QList<QPair<QString, QByteArray>> &files) {
    archive *a = archive_write_new();
    archive_write_set_format_zip(a);
    if (archive_write_open_filename(a, QFile::encodeName(path).constData()) != ARCHIVE_OK) {
        archive_write_free(a);
        return false;
    }
    for (const auto &[name, data] : files) {
        archive_entry *entry = archive_entry_new();
        archive_entry_set_pathname(entry, name.toUtf8().constData());
        archive_entry_set_size(entry, data.size());
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, 0644);
        archive_write_header(a, entry);
        archive_write_data(a, data.constData(), data.size());
        archive_entry_free(entry);
    }
    archive_write_close(a);
    archive_write_free(a);
    return true;
}

QByteArray png(int width, int height, QColor color = Qt::red) {
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

// A three-chapter EPUB: a cover that is an SVG around an image, a chapter
// with an image, a link and inline styles, and a last chapter. EPUB 3 books
// carry a nav document; with ncx set, it is an EPUB 2 book with an NCX instead.
QString writeEpub(const QString &folder, bool ncx = false) {
    const QString path = folder + (ncx ? "/old.epub" : "/book.epub");
    const QByteArray container = R"(<?xml version="1.0"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>)";
    const QByteArray opf = QByteArray(R"(<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:title>A Small &amp; Quiet Book</dc:title>
    <dc:creator>Ada Writer</dc:creator>
  </metadata>
  <manifest>
    <item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>
    <item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
    <item id="cover" href="text/cover.xhtml" media-type="application/xhtml+xml"/>
    <item id="one" href="text/one.xhtml" media-type="application/xhtml+xml"/>
    <item id="two" href="text/two%20b.xhtml" media-type="application/xhtml+xml"/>
    <item id="pic" href="images/pic.png" media-type="image/png"/>
    <item id="wide" href="images/wide.png" media-type="image/png"/>
  </manifest>
  <spine toc="ncx"><itemref idref="cover"/><itemref idref="one"/><itemref idref="two"/></spine>
</package>)");
    const QByteArray nav = R"(<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops"><body>
<nav epub:type="landmarks"><ol><li><a href="text/cover.xhtml">Cover</a></li></ol></nav>
<nav epub:type="toc"><ol>
  <li><a href="text/one.xhtml">One&nbsp;Begins</a>
    <ol><li><a href="text/two%20b.xhtml#later">Two, <em>Later</em></a></li></ol></li>
</ol></nav></body></html>)";
    const QByteArray toc = R"(<?xml version="1.0" encoding="utf-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1"><navMap>
  <navPoint id="a"><navLabel><text>First</text></navLabel><content src="text/one.xhtml"/>
    <navPoint id="b"><navLabel><text>Second</text></navLabel><content src="text/two%20b.xhtml"/></navPoint>
  </navPoint>
</navMap></ncx>)";
    const QByteArray cover = R"(<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Cover</title><style>p { color: red }</style></head>
<body><svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" viewBox="0 0 40 60">
<image width="40" height="60" xlink:href="../images/pic.png"/></svg></body></html>)";
    const QByteArray one = R"(<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml"><head><title>One</title></head>
<body><h1>One</h1><p style="color: red; font-style: italic">It began&nbsp;quietly.</p>
<p><img src="../images/wide.png" alt="A wide picture"/></p>
<p><a href="two%20b.xhtml#later">Skip ahead</a> or <a href="https://example.com/">read more</a>.</p>
<script>alert(1)</script></body></html>)";
    const QByteArray two = R"(<html xmlns="http://www.w3.org/1999/xhtml"><body><h1>Two</h1><p>Before.</p><p id="later">The end.</p></body></html>)";
    QList<QPair<QString, QByteArray>> files = {{"mimetype", "application/epub+zip"},
                                               {"META-INF/container.xml", container},
                                               {"OEBPS/content.opf", ncx ? QByteArray(opf).replace(" properties=\"nav\"", "") : opf},
                                               {"OEBPS/toc.ncx", toc},
                                               {"OEBPS/text/cover.xhtml", cover},
                                               {"OEBPS/text/one.xhtml", one},
                                               {"OEBPS/text/two b.xhtml", two},
                                               {"OEBPS/images/pic.png", png(40, 60)},
                                               {"OEBPS/images/wide.png", png(2000, 500)}};
    if (!ncx)
        files.insert(3, {"OEBPS/nav.xhtml", nav});
    return writeZip(path, files) ? path : QString();
}

// A poem in one file, as Standard Ebooks sets The Divine Comedy: a part
// and three cantos, each at its own place in the file.
QString writeCantoEpub(const QString &folder) {
    const QString path = folder + "/cantos.epub";
    const QByteArray container = R"(<?xml version="1.0"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>)";
    const QByteArray opf = R"(<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>The Poem</dc:title></metadata>
  <manifest>
    <item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>
    <item id="front" href="front.xhtml" media-type="application/xhtml+xml"/>
    <item id="part" href="part.xhtml" media-type="application/xhtml+xml"/>
  </manifest>
  <spine><itemref idref="front"/><itemref idref="part"/></spine>
</package>)";
    const QByteArray nav = R"(<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops"><body>
<nav epub:type="toc"><ol>
  <li><a href="front.xhtml">Foreword</a></li>
  <li><a href="part.xhtml">Inferno</a><ol>
    <li><a href="part.xhtml#canto-1">Canto I</a></li>
    <li><a href="part.xhtml#canto-2">Canto II</a></li>
    <li><a href="part.xhtml#canto-3">Canto III</a></li></ol></li>
</ol></nav></body></html>)";
    QByteArray part = "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body><h2>Inferno</h2>";
    for (int canto = 1; canto <= 3; ++canto) {
        part += "<section id=\"canto-" + QByteArray::number(canto) + "\"><h3>Canto " + QByteArray::number(canto) + "</h3>";
        for (int line = 0; line < 60; ++line)
            part += "<p>Canto " + QByteArray::number(canto) + " has a line here, and it is line " + QByteArray::number(line)
                    + " of sixty.</p>";
        part += "</section>";
    }
    part += "</body></html>";
    const QByteArray front = "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body><h2>Foreword</h2><p>A word.</p></body></html>";
    return writeZip(path, {{"mimetype", "application/epub+zip"}, {"META-INF/container.xml", container},
                           {"content.opf", opf}, {"nav.xhtml", nav}, {"front.xhtml", front}, {"part.xhtml", part}})
               ? path : QString();
}

// A PDF of A5 pages, each saying its number.
QString writePdf(const QString &folder, int pages) {
    const QString path = folder + "/paper.pdf";
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A5));
    writer.setTitle("Paper");
    writer.setAuthor("Ada Writer");
    QPainter painter(&writer);
    for (int page = 0; page < pages; ++page) {
        if (page > 0)
            writer.newPage();
        painter.setFont(QFont("sans", 40));
        painter.drawText(QRect(0, 0, writer.width(), writer.height() / 2), Qt::AlignCenter, QString::number(page + 1));
    }
    painter.end();
    return path;
}

// A two-chapter EPUB in Standard Ebooks' shape: a chapter that refers to an
// endnote, and the endnotes, each with a link back.
QString writeNotedEpub(const QString &folder) {
    const QString path = folder + "/noted.epub";
    const QByteArray chapter = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>One</title></head>"
        "<body><section id=\"one\" epub:type=\"chapter\"><p>The serfs were freed"
        "<a href=\"endnotes.xhtml#note-1\" id=\"noteref-1\" epub:type=\"noteref\">1</a> that year.</p></section></body></html>";
    const QByteArray endnotes = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>Notes</title></head>"
        "<body><section id=\"endnotes\" epub:type=\"endnotes\"><ol>"
        "<li id=\"note-1\" epub:type=\"endnote footnote\"><p>The emancipation of 1861 is <i>meant</i>. "
        "<a href=\"one.xhtml#noteref-1\" role=\"doc-backlink\" epub:type=\"backlink\">back</a></p></li>"
        "</ol></section></body></html>";
    const QByteArray opf = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<dc:title>Noted</dc:title></metadata><manifest>"
        "<item id=\"one\" href=\"one.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"notes\" href=\"endnotes.xhtml\" media-type=\"application/xhtml+xml\"/></manifest>"
        "<spine><itemref idref=\"one\"/><itemref idref=\"notes\"/></spine></package>";
    const QByteArray container = "<?xml version=\"1.0\"?><container version=\"1.0\" "
        "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles>"
        "<rootfile full-path=\"content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>";
    return writeZip(path, {{"mimetype", "application/epub+zip"}, {"META-INF/container.xml", container},
                           {"content.opf", opf}, {"one.xhtml", chapter}, {"endnotes.xhtml", endnotes}})
        ? path : QString();
}

// A one-chapter EPUB with the body, stylesheet and title given, and any other
// files put in beside them.
QString writeChapterEpub(const QString &path, const QByteArray &body, const QByteArray &css = {},
                         const QByteArray &title = "Fixture", const QList<QPair<QString, QByteArray>> &more = {},
                         const QByteArray &manifest = {}, const QByteArray &direction = "default") {
    const QByteArray chapter = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>One</title>"
        "<link rel=\"stylesheet\" href=\"style.css\"/></head><body>" + body + "</body></html>";
    const QByteArray opf = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<dc:title>" + title + "</dc:title></metadata><manifest>"
        "<item id=\"one\" href=\"one.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>" + manifest + "</manifest>"
        "<spine page-progression-direction=\"" + direction + "\"><itemref idref=\"one\"/></spine></package>";
    const QByteArray container = "<?xml version=\"1.0\"?><container version=\"1.0\" "
        "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles>"
        "<rootfile full-path=\"content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>";
    QList<QPair<QString, QByteArray>> files{{"mimetype", "application/epub+zip"}, {"META-INF/container.xml", container},
                                            {"content.opf", opf}, {"one.xhtml", chapter}, {"style.css", css}};
    return writeZip(path, files + more) ? path : QString();
}

// Two chapters followed by a colophon that doesn't count toward progress.
QString writeEndingEpub(const QString &path, int paragraphs) {
    const QByteArray container = R"(<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
        <rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)";
    const QByteArray opf = R"(<package xmlns="http://www.idpf.org/2007/opf" version="3.0">
        <manifest>
          <item id="one" href="one.xhtml" media-type="application/xhtml+xml"/>
          <item id="two" href="two.xhtml" media-type="application/xhtml+xml"/>
          <item id="end" href="end.xhtml" media-type="application/xhtml+xml"/>
        </manifest>
        <spine><itemref idref="one"/><itemref idref="two"/><itemref idref="end"/></spine></package>)";
    const QByteArray html = R"(<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">)";
    const QByteArray last = html + "<body>" + QByteArray("<p>The last chapter.</p>").repeated(paragraphs) + "</body></html>";
    return writeZip(path, {{"mimetype", "application/epub+zip"}, {"META-INF/container.xml", container},
                           {"content.opf", opf}, {"one.xhtml", html + "<body><p>Once upon a time.</p></body></html>"},
                           {"two.xhtml", last}, {"end.xhtml", html + R"(<body epub:type="colophon"><p>Set in type.</p></body></html>)"}})
               ? path : QString();
}

// A drawing that takes minutes to draw: ten levels, each using the one below ten times.
QByteArray slowDrawing() {
    QByteArray svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
                     "width=\"300\" height=\"200\"><defs><g id=\"a0\"><rect width=\"1\" height=\"1\"/></g>";
    for (int level = 1; level <= 10; ++level) {
        svg += "<g id=\"a" + QByteArray::number(level) + "\">";
        for (int i = 0; i < 10; ++i)
            svg += "<use xlink:href=\"#a" + QByteArray::number(level - 1) + "\"/>";
        svg += "</g>";
    }
    return svg + "</defs><use xlink:href=\"#a10\"/></svg>";
}

// A comic page laid out in panels: a wide one on top, two side by side below,
// on white with gutters between, as a comic page is drawn.
QImage panelPage() {
    QImage page(600, 900, QImage::Format_RGB32);
    page.fill(Qt::white);
    QPainter painter(&page);
    painter.setPen(QPen(Qt::black, 6));
    painter.setBrush(QColor("#e98a5a"));
    painter.drawRect(30, 30, 540, 400);
    painter.setBrush(QColor("#9bc4a8"));
    painter.drawRect(30, 470, 255, 400);
    painter.setBrush(QColor("#c7a6e0"));
    painter.drawRect(315, 470, 255, 400);
    return page;
}
QByteArray pngOf(const QImage &image) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

QString writeText(const QString &path, const QByteArray &text) {
    return write(path, text) ? path : QString();
}

// A copy of a PDF locked with a password, made with qpdf.
QString lockPdf(const QString &source, const QString &password) {
    const QString locked = QFileInfo(source).absolutePath() + "/locked.pdf";
    QProcess qpdf;
    qpdf.start("qpdf", {"--encrypt", password, "owner", "256", "--", source, locked});
    return qpdf.waitForFinished() && qpdf.exitCode() == 0 ? locked : QString();
}

// Runs the omaread binary as a script would, with no display at all.
struct Run {
    int code = -1;
    QByteArray out, err;
};
Run omaread(const QStringList &arguments) {
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    // The commands must not need a display even where the desktop asks for Wayland.
    environment.insert("QT_QPA_PLATFORM", "wayland");
    environment.remove("WAYLAND_DISPLAY");
    environment.remove("DISPLAY");
    process.setProcessEnvironment(environment);
    process.start(OMAREAD_BINARY, arguments);
    process.waitForFinished(30000);
    return {process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1, process.readAllStandardOutput(),
            process.readAllStandardError()};
}

// Types text into whatever has the window's keyboard.
void typeInto(QWindow *window, const QString &text) {
    for (const QChar c : text)
        QTest::keyClick(window, c.toLatin1());
}

// Counts the times the window asks for a file, in place of the portal.
class FakePicker : public FilePicker {
public:
    int asked = 0, directoriesAsked = 0;
    void openDocument() override { ++asked; }
    void openDirectory() override { ++directoriesAsked; }
};

// Runs statements on a calibre library's database, as calibre would.
bool calibreRuns(const QString &folder, const QStringList &statements) {
    bool done = false;
    {
        QSqlDatabase database = QSqlDatabase::addDatabase("QSQLITE", "calibre-test");
        database.setDatabaseName(folder + "/metadata.db");
        done = database.open();
        QSqlQuery query(database);
        for (const QString &statement : statements)
            done = done && query.exec(statement);
    }
    QSqlDatabase::removeDatabase("calibre-test");
    return done;
}

// A calibre library, with the tables Omaread reads: a book as Markdown and
// text by two authors, two volumes of a series, and one only as MOBI.
bool writeCalibre(const QString &folder) {
    QImage cover(200, 300, QImage::Format_RGB32);
    cover.fill(QColor("#884422"));
    for (const char *book : {"Ann Lee/River (1)", "Bo/Second (2)", "Bo/First (3)", "Unknown/Kindle (4)"})
        if (!QDir(folder).mkpath(book))
            return false;
    return write(folder + "/Ann Lee/River (1)/River - Ann Lee.md", "# Untitled draft\nText of the river.\n")
        && write(folder + "/Ann Lee/River (1)/River - Ann Lee.txt", "Text of the river.\n")
        && cover.save(folder + "/Ann Lee/River (1)/cover.jpg")
        && write(folder + "/Bo/Second (2)/Second - Bo.txt", "The second.\n")
        && write(folder + "/Bo/First (3)/First - Bo.txt", "The first.\n")
        && write(folder + "/Unknown/Kindle (4)/Kindle - Unknown.mobi", "x")
        && calibreRuns(folder, {
            "CREATE TABLE books (id INTEGER PRIMARY KEY, title TEXT, timestamp TIMESTAMP, series_index REAL, path TEXT, uuid TEXT, has_cover BOOL)",
            "CREATE TABLE data (id INTEGER PRIMARY KEY, book INTEGER, format TEXT, uncompressed_size INTEGER, name TEXT)",
            "CREATE TABLE authors (id INTEGER PRIMARY KEY, name TEXT)",
            "CREATE TABLE books_authors_link (id INTEGER PRIMARY KEY, book INTEGER, author INTEGER)",
            "CREATE TABLE series (id INTEGER PRIMARY KEY, name TEXT)",
            "CREATE TABLE books_series_link (id INTEGER PRIMARY KEY, book INTEGER, series INTEGER)",
            "INSERT INTO books VALUES (1, 'The River', '2025-11-17 01:16:51.303048+00:00', 1, 'Ann Lee/River (1)', 'u1', 1),"
            " (2, 'Second', '2024-01-01 00:00:00+00:00', 2, 'Bo/Second (2)', 'u2', 0),"
            " (3, 'First', '2023-01-01 00:00:00+00:00', 1, 'Bo/First (3)', 'u3', 0),"
            " (4, 'Kindle', '2022-01-01 00:00:00+00:00', 1, 'Unknown/Kindle (4)', 'u4', 0)",
            "INSERT INTO data (book, format, name) VALUES (1, 'TXT', 'River - Ann Lee'), (1, 'MD', 'River - Ann Lee'),"
            " (2, 'TXT', 'Second - Bo'), (3, 'TXT', 'First - Bo'), (4, 'MOBI', 'Kindle - Unknown')",
            "INSERT INTO authors VALUES (1, 'Zed| Jr.'), (2, 'Ann Lee'), (3, 'Bo'), (4, 'Unknown')",
            "INSERT INTO books_authors_link (book, author) VALUES (1, 2), (1, 1), (2, 3), (3, 3), (4, 4)",
            "INSERT INTO series VALUES (1, 'The Set')",
            "INSERT INTO books_series_link (book, series) VALUES (2, 1), (3, 1)"});
}

// A book in a list as the library gives it, by its title.
QVariantMap titled(const QVariantList &books, const QString &title) {
    for (const QVariant &book : books)
        if (book.toMap().value("title").toString() == title)
            return book.toMap();
    return {};
}

QQuickWindow *readerWindow(QQmlApplicationEngine &engine, Translator &translator, Theme &theme, Backend &backend) {
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.addImageProvider("omaread", backend.createPageProvider());
    engine.load(QUrl("qrc:/Main.qml"));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    if (!window || !QTest::qWaitForWindowExposed(window))
        return nullptr;
    window->requestActivate();
    return QTest::qWaitForWindowActive(window) ? window : nullptr;
}

} // namespace

class OmareadTests : public QObject {
    Q_OBJECT

private slots:
    void panelsInPaleColorsAreFound() {
        // Six flat panels on white, one of them a pale yellow about as bright
        // as the gutters: each is a panel.
        QImage page(600, 900, QImage::Format_RGB32);
        page.fill(Qt::white);
        QPainter painter(&page);
        const QList<QColor> colors{QColor("#2b4f86"), QColor("#f1cf63"), QColor("#c0392b"),
                                   QColor("#3d7a5a"), QColor("#cfe8f5"), QColor("#d98b3a")};
        for (int i = 0; i < 6; ++i)
            painter.fillRect(24 + (i % 2) * 282, 24 + (i / 2) * 288, 270, 270, colors[i]);
        painter.end();
        QCOMPARE(Book::findPanels(page, false).size(), 6);
    }

    void panelsWithThinGuttersAreFound() {
        // Gutters of 7 pixels on a 900-pixel page, as a digital comic's are
        // once drawn small enough to look for them.
        QImage page(600, 900, QImage::Format_RGB32);
        page.fill(Qt::white);
        QPainter painter(&page);
        for (int i = 0; i < 6; ++i)
            painter.fillRect(10 + (i % 2) * 297, 10 + (i / 2) * 297, 290, 290, QColor(i % 2 ? "#2b4f86" : "#c0392b"));
        painter.end();
        QCOMPARE(Book::findPanels(page, false).size(), 6);
    }

    void panelsWhoseArtRunsToTheEdgeAreFound() {
        // Four panels filling the page to its edges, white gutters between:
        // the edge is mostly art, so the gutters can't be told from it.
        QImage page(600, 900, QImage::Format_RGB32);
        page.fill(Qt::white);
        QPainter painter(&page);
        painter.fillRect(0, 0, 600, 440, QColor("#3d7a5a"));
        painter.fillRect(0, 460, 290, 440, QColor("#d98b3a"));
        painter.fillRect(310, 460, 290, 440, QColor("#2b4f86"));
        painter.end();
        QCOMPARE(Book::findPanels(page, false).size(), 3);
    }

    void initTestCase(){ QQuickStyle::setStyle("Material"); }

    void epubReadsEveryNamedEntity() {
        // HTML's names for letters aren't XML's, and older books are full of them.
        QTemporaryDir dir;
        Book::Error error;
        const auto book = Book::load(writeChapterEpub(dir.filePath("entities.epub"),
            "<p>El ni&ntilde;o Garc&iacute;a pag&oacute; &pound;5; caf&eacute; na&iuml;ve &frac12; &deg;C &times; &Eacute;mile &bogus; &amp; so.</p>",
            {}, "Garc&iacute;a M&aacute;rquez"), 1, &error);
        QVERIFY(book);
        QCOMPARE(book->title, QString("García Márquez"));
        QCOMPARE(book->plainText(0).simplified(), QString("El niño García pagó £5; café naïve ½ °C × Émile &bogus; & so."));
    }

    void epubSurvivesStylesAndNestingMadeToBreakIt() {
        QTemporaryDir dir;
        Book::Error error;
        QElapsedTimer timer;
        timer.start();
        // A selector of nothing but a combinator, alone and in a list.
        auto book = Book::load(writeChapterEpub(dir.filePath("combinator.epub"), "<p>Still here.</p>",
                                                "> { margin: 0 } p, ~ { margin: 0 }"), 1, &error);
        QVERIFY(book);
        QVERIFY(book->plainText(0).contains("Still here."));
        // Ten thousand tags inside one another.
        book = Book::load(writeChapterEpub(dir.filePath("nested.epub"),
                                           "<p>" + QByteArray("<i>").repeated(10000) + "Deep down." + QByteArray("</i>").repeated(10000) + "</p>"),
                          1, &error);
        QVERIFY(book);
        QVERIFY(book->plainText(0).contains("Deep down."));
        // A long chain of descendants that matches nothing, against deep nesting.
        book = Book::load(writeChapterEpub(dir.filePath("chain.epub"),
                                           QByteArray("<div>").repeated(45) + "<span>Inside.</span>" + QByteArray("</div>").repeated(45),
                                           "q " + QByteArray("div ").repeated(22) + "span { margin: 0 }"), 1, &error);
        QVERIFY(book);
        QVERIFY(book->plainText(0).contains("Inside."));
        // Rules nested in @supports and :not() past any use.
        book = Book::load(writeChapterEpub(dir.filePath("supports.epub"), "<p>Styled.</p>",
                                           QByteArray("@supports (x:y) {").repeated(4000) + "p{margin:0}" + QByteArray("}").repeated(4000)
                                               + " p" + QByteArray(":not(").repeated(4000) + "b" + QByteArray(")").repeated(4000) + "{margin:0}"),
                          1, &error);
        QVERIFY(book);
        // A <script> never closed, in a chapter that isn't well-formed.
        book = Book::load(writeChapterEpub(dir.filePath("script.epub"),
                                           "<p>Before.<br><script>alert(1)</script> After." + QByteArray("<script ").repeated(100000)),
                          1, &error);
        QVERIFY(book);
        QVERIFY(book->plainText(0).contains("Before."));
        QVERIFY(!book->plainText(0).contains("alert"));
        QVERIFY2(timer.elapsed() < 20000, "these books should open at once");
    }

    void drawingsAreMeasuredWithoutBeingDrawn() {
        QTemporaryDir dir;
        Book::Error error;
        QElapsedTimer timer;
        timer.start();
        // In a book, whatever the manifest calls it.
        const auto book = Book::load(writeChapterEpub(dir.filePath("drawing.epub"), "<p>Seen.</p><img src=\"slow.png\" alt=\"\"/>", {},
                                                      "Fixture", {{"slow.png", slowDrawing()}},
                                                      "<item id=\"slow\" href=\"slow.png\" media-type=\"image/png\"/>"), 1, &error);
        QVERIFY(book);
        // A plain drawing in black on nothing is still taken for ink, to follow the theme.
        const QByteArray lettering = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"300\" height=\"100\">"
                                     "<rect x=\"20\" y=\"20\" width=\"200\" height=\"40\" fill=\"#000\"/></svg>";
        const auto inked = Book::load(writeChapterEpub(dir.filePath("ink.epub"), "<p>Seen.</p><img src=\"title.svg\" alt=\"\"/>", {},
                                                       "Fixture", {{"title.svg", lettering}},
                                                       "<item id=\"title\" href=\"title.svg\" media-type=\"image/svg+xml\"/>"), 1, &error);
        QVERIFY(inked);
        QVERIFY2(inked->sections[0].contains("/ink/"), qPrintable(inked->sections[0]));
        // In a comic it is no page, beside the picture that is one.
        const QString comic = dir.filePath("drawing.cbz");
        QVERIFY(writeZip(comic, {{"page1.png", png(30, 20)}, {"page2.png", slowDrawing()}}));
        const auto pages = Book::load(comic, 2, &error);
        QVERIFY(pages);
        QCOMPARE(pages->sectionCount(), 1);
        QVERIFY2(timer.elapsed() < 10000, "a drawing should be measured, not drawn");
    }

    void epubLeavesOldMarkupsColorsAndBackgroundsOut() {
        // Old markup's own colors go like a stylesheet's, and a background
        // picture named on the web is never asked for.
        QTemporaryDir dir;
        Book::Error error;
        const auto book = Book::load(writeChapterEpub(dir.filePath("old.epub"),
            "<table background=\"http://example.com/bg.png\"><tr><td bgcolor=\"#ff0000\">"
            "<font color=\"red\" face=\"Comic Sans MS\">Cell.</font></td></tr></table>"), 1, &error);
        QVERIFY(book);
        QVERIFY(book->plainText(0).contains("Cell."));
        for (const char *gone : {"example.com", "bgcolor", "Comic Sans", "color=\"red\""})
            QVERIFY2(!book->sections[0].contains(gone), gone);
    }

    void aSecondWindowHandsItsBookToTheFirst() {
        // Two windows on one library would each write all of it and undo
        // each other, so the second gives its file to the first and leaves.
        QTemporaryDir dir;
        const QString library = dir.filePath("library.json");
        auto handOver = [library](const QString &file) {
            bool taken = false;
            QThread *asking = QThread::create([&] { taken = OneWindow(library).handOver(file, "token"); });
            asking->start();
            while (!asking->wait(10))
                QCoreApplication::processEvents();
            delete asking;
            return taken;
        };
        // With no window there, nothing takes it, and this one opens.
        QVERIFY(!handOver("file:///a.epub"));
        OneWindow first(library);
        QSignalSpy handed(&first, &OneWindow::handed);
        QVERIFY(first.listen());
        QVERIFY(handOver("file:///b with space.epub"));
        QCOMPARE(handed.size(), 1);
        QCOMPARE(handed[0][0].toString(), QString("file:///b with space.epub"));
        QCOMPARE(handed[0][1].toByteArray(), QByteArray("token"));
        // With no file, it only comes forward.
        QVERIFY(handOver(QString()));
        QCOMPARE(handed[1][0].toString(), QString());
        // A second can't take the first's place, and another library is its own.
        OneWindow second(library);
        QVERIFY(!second.listen());
        OneWindow other(dir.filePath("other/library.json"));
        QVERIFY(other.listen());
        QCOMPARE(handed.size(), 2);
    }

    void epubSaysWhenItIsCopyProtected() {
        QTemporaryDir dir;
        Book::Error error = Book::Error::None;
        const QByteArray enciphered = "<encryption xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\" xmlns:enc=\"http://www.w3.org/2001/04/xmlenc#\">"
            "<enc:EncryptedData><enc:CipherData><enc:CipherReference URI=\"%1\"/></enc:CipherData></enc:EncryptedData></encryption>";
        QVERIFY(!Book::load(writeChapterEpub(dir.filePath("sold.epub"), "<p>x</p>", {}, "Sold",
                                             {{"META-INF/encryption.xml", QByteArray(enciphered).replace("%1", "one.xhtml")}}), 1, &error));
        QCOMPARE(error, Book::Error::Protected);
        // Scrambled fonts alone leave a book readable.
        QVERIFY(Book::load(writeChapterEpub(dir.filePath("fonts.epub"), "<p>x</p>", {}, "Fonts",
                                            {{"META-INF/encryption.xml", QByteArray(enciphered).replace("%1", "fonts/serif.otf")}}), 1, &error));
    }

    void textWithoutBlankLinesIsStillCutIntoSections() {
        QTemporaryDir dir;
        Book::Error error = Book::Error::None;
        // One line to a paragraph, as many plain-text novels come.
        QByteArray lines;
        for (int i = 0; i < 3000; ++i)
            lines += "Line " + QByteArray::number(i) + " of a story told a line at a time.\n";
        auto book = Book::load(writeText(dir.filePath("lines.txt"), lines), 1, &error);
        QVERIFY(book);
        QVERIFY(book->sectionCount() > 3);
        QVERIFY(book->plainText(0).startsWith("Line 0 of"));
        // Old Mac line endings, and "blank" lines holding a space.
        book = Book::load(writeText(dir.filePath("spaced.txt"), QByteArray("A paragraph of a fair length, to fill a section in time.\r \r").repeated(2000)), 1, &error);
        QVERIFY(book);
        QVERIFY(book->sectionCount() > 3);
        // Nothing at all is nothing to read.
        QVERIFY(!Book::load(writeText(dir.filePath("empty.txt"), " \n"), 1, &error));
        QCOMPARE(error, Book::Error::Empty);
        QVERIFY(!Book::load(writeText(dir.filePath("empty.md"), ""), 1, &error));
        QCOMPARE(error, Book::Error::Empty);
    }

    void epubReadsChaptersAndContents() {
        QTemporaryDir dir;
        Book::Error error;
        const auto book = Book::load(writeEpub(dir.path()), 7, &error);
        QVERIFY(book);
        QCOMPARE(book->kind, Book::Kind::Epub);
        QCOMPARE(book->title, QString("A Small & Quiet Book"));
        QCOMPARE(book->author, QString("Ada Writer"));
        QCOMPARE(book->sectionCount(), 3);
        QVERIFY(!book->paged());

        // Only the nav document's toc counts, nested as it is.
        QCOMPARE(book->toc.size(), 2);
        QCOMPARE(book->toc[0].title, QString("One Begins"));
        QCOMPARE(book->toc[0].section, 1);
        QCOMPARE(book->toc[0].depth, 0);
        QCOMPARE(book->toc[1].title, QString("Two, Later"));
        QCOMPARE(book->toc[1].section, 2);
        QCOMPARE(book->toc[1].depth, 1);

        // The cover's SVG becomes its image.
        QVERIFY(book->sections[0].contains(Book::resourceUrl(7, "OEBPS/images/pic.png")));
        QVERIFY(!book->sections[0].contains("svg"));
        QVERIFY(!book->sections[0].contains("color"));

        const QString one = book->sections[1];
        QVERIFY(one.contains("It began"));
        QVERIFY(!one.contains("alert"));
        QVERIFY(!one.contains("color"));
        QVERIFY(one.contains("font-style: italic"));
        QVERIFY(one.contains(Book::resourceUrl(7, "OEBPS/images/wide.png") + "\" width=\"2000\" height=\"500\""));
        QVERIFY(one.contains("href=\"https://example.com/\""));
        QCOMPARE(book->sectionForLink("omaread:2"), 2);
        QCOMPARE(book->sectionForLink("omaread:9"), -1);
        // Links and contents entries carry the place inside the chapter.
        QVERIFY(one.contains("href=\"omaread:2#later\""));
        QString fragment;
        QCOMPARE(book->sectionForLink("omaread:2#later", &fragment), 2);
        QCOMPARE(fragment, QString("later"));
        QCOMPARE(book->toc[1].fragment, QString("later"));
        QCOMPARE(book->fragmentOffset(2, "later"), int(QString("Two\nBefore.\n").size()));
        QCOMPARE(book->fragmentOffset(2, "nowhere"), -1);

        // Search counts matches per chapter, in the text the window lays out.
        const QList<SearchHit> hits = book->search("THE END");
        QCOMPARE(hits.size(), 1);
        QCOMPARE(hits[0].section, 2);
        // Words that begin with what's asked for: a word's start, never its middle.
        QCOMPARE(book->search("beg").size(), 1);
        QCOMPARE(book->search("egan").size(), 0);
        const QList<SearchHit> began = book->search("began");
        QVERIFY(began[0].context.contains("It began"));
        QCOMPARE(began[0].context.mid(began[0].contextAt, 5), QString("began"));
        QCOMPARE(book->plainText(began[0].section).mid(began[0].offset, 5), QString("began"));
        QVERIFY(book->plainText(1).contains(QRegularExpression("It began\\squietly")));
        QVERIFY(!book->resource("OEBPS/images/pic.png").isNull());

        // Images never come out wider than the text.
        QVERIFY(Book::fitImages(one, 500).contains("width=\"500\" height=\"125\""));
    }

    void headingsKeepTheirTextClose() {
        // Standard Ebooks gives a chapter's heading three lines beneath it,
        // which left it floating at the top of the page: at most one and a
        // half are kept, however the margin reaches the heading's last line.
        const auto sheet = Styling::Sheet::parse("hgroup { margin: 3em 0; text-align: center; }\n"
                                                 "h3 { margin: 2em 0 4em; }\n"
                                                 "p { margin: 0; }\n");
        const QByteArray xhtml = "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body>"
                                 "<hgroup><h2>I</h2><p>Loomings</p></hgroup><p>Call me Ishmael.</p>"
                                 "<h3>A part</h3><p>More.</p></body></html>";
        const QString html = Styling::apply(xhtml, {&sheet});
        QVERIFY2(html.contains("margin-bottom: 1.5qe\">Loomings</p>"), qPrintable(html));
        QVERIFY2(html.contains("margin-top: 3qe"), qPrintable(html));
        QVERIFY2(html.contains("margin-top: 2qe; margin-bottom: 1.5qe\">A part</h3>"), qPrintable(html));
        QVERIFY(!html.contains("margin-bottom: 3qe"));
        QVERIFY(!html.contains("margin-bottom: 4qe"));
    }

    void booksKeepTheirOwnStyling() {
        const auto sheet = Styling::Sheet::parse("\n"
            "            @charset \"utf-8\";\n"
            "            @namespace epub \"http://www.idpf.org/2007/ops\";\n"
            "            /* A comment { with braces } */\n"
            "            p { margin-top: 0; margin-bottom: 0; text-indent: 1em; color: red; line-height: 3; }\n"
            "            h2 + p, hr + p { text-indent: 0; }\n"
            "            h2 { font-variant: small-caps; text-align: center; font-size: 1.5em; margin: 2em 0 1em; }\n"
            "            .sc { font-variant: all-small-caps; }\n"
            "            [epub|type~=\"z3998:poem\"] p > span { display: block; padding-left: 1em; text-indent: -1em; }\n"
            "            [epub|type~=\"z3998:poem\"] .i1 { padding-left: 2em; }\n"
            "            .offscreen { position: absolute; left: -999em; }\n"
            "            .gone { display: none; }\n"
            "            hr { width: 25%; }\n"
            "            p:first-child { font-style: italic; }\n"
            "            blockquote p:not(.plain) { font-weight: bold; }\n"
            "            p::first-letter { font-size: 3em; }\n"
            "            @media (prefers-color-scheme: dark) { p { font-weight: bold; } }\n"
            "            @supports (font-variant-numeric: oldstyle-nums) { .old { text-transform: uppercase; } }\n"
            "        ");
        const QByteArray xhtml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\">\n"
            "<head><title>T</title><link rel=\"stylesheet\" href=\"../css/core.css\"/></head>\n"
            "<body><section epub:type=\"chapter\">\n"
            "<h2 class=\"offscreen\">Hidden</h2>\n"
            "<h2>Chapter</h2>\n"
            "<p>First <span class=\"sc\">Words</span> here.</p>\n"
            "<p>Second.</p>\n"
            "<hr/>\n"
            "<p class=\"old\">After the break.</p>\n"
            "<blockquote epub:type=\"z3998:poem\"><p><span>One line,</span><br/><span class=\"i1\">and an indented one.</span></p></blockquote>\n"
            "<blockquote><p class=\"plain\">Plain.</p></blockquote>\n"
            "<p class=\"gone\">Never shown.</p>\n"
            "<p style=\"text-align: right; color: blue\">Signed.</p>\n"
            "</section></body></html>";

        QStringList hrefs, inlineCss;
        Styling::linkedSheets(xhtml, &hrefs, &inlineCss);
        QCOMPARE(hrefs, QStringList({"../css/core.css"}));
        const QString html = Styling::apply(xhtml, {&sheet});
        QVERIFY(!html.isNull());
        // Hidden and undisplayed elements are gone; colors and line height never come.
        QVERIFY(!html.contains("Hidden"));
        QVERIFY(!html.contains("Never shown"));
        QVERIFY(!html.contains("color"));
        QVERIFY(!html.contains("line-height"));
        // A sectioning element becomes a block Qt knows.
        QVERIFY(html.startsWith("<div epub:type=\"chapter\">"));
        // The heading: small caps, centered, larger, with its margins in that size.
        QVERIFY(html.contains("<h2 style=\"font-size: 1.5qe; text-align: center; margin-right: 0qe; margin-left: 0qe; "
                              "font-variant: small-caps; margin-top: 3qe; margin-bottom: 1.5qe\">Chapter</h2>"));
        // The paragraph after the heading isn't indented, the next one is; the first
        // child is italic; ::first-letter and @media never apply.
        QVERIFY(html.contains("<p style=\"text-indent: 0qe; margin-top: 0qe; margin-bottom: 0qe\">First "));
        QVERIFY(html.contains("<p style=\"text-indent: 1qe; margin-top: 0qe; margin-bottom: 0qe\">Second.</p>"));
        QVERIFY(html.contains("<span style=\"font-variant: small-caps\">Words</span>"));
        QVERIFY(html.contains("<hr width=\"25%\" />"));
        // @supports rules apply.
        QVERIFY(html.contains("text-transform: uppercase; margin-top: 0qe; margin-bottom: 0qe\">After the break."));
        // A poem's lines become blocks with hanging indents, as the book sets them.
        // The paragraph's own margins move to its first and last lines, since Qt
        // drops a block's bottom margin when it holds other blocks.
        QVERIFY(html.contains("<p style=\"text-indent: 1qe; font-style: italic; font-weight: bold\">"
                              "<div style=\"text-indent: -1qe; margin-left: 1qe; margin-top: 0qe\">One line,</div>"));
        QVERIFY(html.contains("<div style=\"text-indent: -1qe; margin-left: 2qe; margin-bottom: 0qe\">and an indented one.</div>"));
        // :not() leaves the plain paragraph alone.
        QVERIFY(!html.contains("font-weight: bold\">Plain."));
        // The element's own style wins.
        QVERIFY(html.contains("text-align: right"));

        // Lengths follow the reading text size.
        QCOMPARE(Styling::sized("<p style=\"text-indent: 1.5qe; margin-left: -2qe\">1qe</p>", 20),
                 QString("<p style=\"text-indent: 30px; margin-left: -40px\">1qe</p>"));
        // A chapter that isn't XML is left for the reader to read another way.
        QVERIFY(Styling::apply("<html><body><p>Unclosed</body></html>", {&sheet}).isNull());
    }

    void inkImagesTakeTheThemeColor() {
        // Black lettering on a transparent ground, as Standard Ebooks' title pages are.
        QImage lettering(40, 20, QImage::Format_ARGB32);
        lettering.fill(Qt::transparent);
        for (int x = 5; x < 35; ++x)
            lettering.setPixel(x, 10, qRgba(0, 0, 0, 255));
        QVERIFY(Book::isInk(lettering));

        // A photograph, a colored drawing, and an empty image are left as they are.
        QImage photo(40, 20, QImage::Format_RGB32);
        photo.fill(Qt::black);
        QVERIFY(!Book::isInk(photo));
        QImage drawing = lettering;
        drawing.setPixel(6, 10, qRgba(200, 30, 30, 255));
        QVERIFY(!Book::isInk(drawing));
        QImage blank(40, 20, QImage::Format_ARGB32);
        blank.fill(Qt::transparent);
        QVERIFY(!Book::isInk(blank));

        const QImage light = Book::inked(lettering, QColor("#eeeeee"));
        QCOMPARE(QColor::fromRgba(light.pixel(10, 10)), QColor("#eeeeee"));
        QCOMPARE(qAlpha(light.pixel(10, 5)), 0);

        // The window's color goes on ink URLs only.
        const QString html = "<img src=\"" + Book::inkUrl(3, "a.png") + "\" /><img src=\""
                             + Book::resourceUrl(3, "b.png") + "\" />";
        const QString colored = Book::withInk(html, QColor("#123456"));
        QVERIFY(colored.contains(Book::inkUrl(3, "a.png") + "/123456\""));
        QVERIFY(colored.contains(Book::resourceUrl(3, "b.png") + "\""));
        QCOMPARE(Book::withInk(html, QColor()), html);
    }

    void epubFallsBackToTheNcx() {
        QTemporaryDir dir;
        Book::Error error;
        const auto book = Book::load(writeEpub(dir.path(), true), 1, &error);
        QVERIFY(book);
        QCOMPARE(book->toc.size(), 2);
        QCOMPARE(book->toc[0].title, QString("First"));
        QCOMPARE(book->toc[1].section, 2);
        QCOMPARE(book->toc[1].depth, 1);
    }

    // A series is its own collection type; the "100 best" lists a book is on
    // are sets, listed first here, and not its series. Calibre's is read too.
    void epubKnowsItsSeries() {
        const QByteArray head = "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\"><metadata>";
        const QByteArray tail = "</metadata></package>";
        QString series;
        double index = 0;
        Book::readSeries(head + "<meta property=\"group-position\" refines=\"#c2\">5</meta>"
                         "<meta id=\"c1\" property=\"belongs-to-collection\">The Hundred Best Novels</meta>"
                         "<meta property=\"collection-type\" refines=\"#c1\">set</meta>"
                         "<meta property=\"group-position\" refines=\"#c1\">44</meta>"
                         "<meta id=\"c2\" property=\"belongs-to-collection\">Sherlock Holmes</meta>"
                         "<meta property=\"collection-type\" refines=\"#c2\">series</meta>" + tail,
                         &series, &index);
        QCOMPARE(series, QString("Sherlock Holmes"));
        QCOMPARE(index, 5.0);

        series.clear(), index = 0;
        Book::readSeries(head + "<meta name=\"calibre:series\" content=\"Oz\"/>"
                         "<meta name=\"calibre:series_index\" content=\"2.5\"/>" + tail, &series, &index);
        QCOMPARE(series, QString("Oz"));
        QCOMPARE(index, 2.5);

        series.clear(), index = 0;
        Book::readSeries(head + "<meta id=\"c1\" property=\"belongs-to-collection\">A List</meta>"
                         "<meta property=\"collection-type\" refines=\"#c1\">set</meta>" + tail, &series, &index);
        QVERIFY(series.isEmpty());

        // From the file, reading only its package.
        QTemporaryDir dir;
        QString none = "unset";
        QVERIFY(Book::readSeries(writeEpub(dir.path()), &none, &index));
        QCOMPARE(none, QString("unset"));
    }

    void pdfDrawsItsPages() {
        QTemporaryDir dir;
        Book::Error error;
        const auto book = Book::load(writePdf(dir.path(), 3), 3, &error);
        QVERIFY(book);
        QCOMPARE(book->kind, Book::Kind::Pdf);
        QCOMPARE(book->title, QString("Paper"));
        QCOMPARE(book->sectionCount(), 3);
        QVERIFY(book->paged());
        QVERIFY(qAbs(book->aspects[0] - 148.0 / 210.0) < 0.01);

        const QImage page = book->renderPage(1, QSize(300, 600));
        QCOMPARE(page.width(), 300);
        QCOMPARE(QColor(page.pixel(2, 2)), QColor(Qt::white));
        // Tinted, the paper takes the theme's background.
        const QImage tinted = book->renderPage(1, QSize(300, 600), QColor("#101010"), QColor("#eeeeee"));
        QCOMPARE(QColor(tinted.pixel(2, 2)), QColor("#101010"));

        // Each page says its number, and search finds it on its own page.
        QCOMPARE(book->plainText(2).trimmed(), QString("3"));
        const QList<SearchHit> hits = book->search("2");
        QCOMPARE(hits.size(), 1);
        QCOMPARE(hits[0].section, 1);
        QVERIFY(hits[0].rect.y() > 0 && hits[0].rect.bottom() < 0.5);
        QCOMPARE(book->pageText(1, QRectF(0, 0, 1, 0.5)), QString("2"));
        QVERIFY(book->pageText(1, QRectF(0, 0.6, 1, 0.4)).isEmpty());
        QVERIFY(book->pageLinks(1).isEmpty());
    }

    void photographsKeepTheirColorsInTheTheme() {
        // A page of words, a colored line, a flat panel with words on it, and
        // a photograph: only that is a picture.
        QImage page(900, 1200, QImage::Format_RGB32);
        page.fill(Qt::white);
        {
            QPainter painter(&page);
            QFont font("Noto Serif");
            font.setPixelSize(16);
            painter.setFont(font);
            painter.setPen(Qt::black);
            for (int y = 60; y < 500; y += 22)
                painter.drawText(60, y, "The quick brown fox jumps over the lazy dog, and then does it all again in the rain.");
            painter.fillRect(60, 900, 700, 6, QColor("#0000ff"));
            painter.fillRect(60, 940, 700, 200, QColor("#d0e0ff"));
            painter.drawText(90, 1000, "Words on a panel");
        }
        for (int y = 540; y < 840; ++y)
            for (int x = 200; x < 700; ++x)
                page.setPixel(x, y, qRgb((x - 200) / 2, (y - 540) * 5 / 6, 128 + 60 * ((x / 25 + y / 25) % 2)));
        const QList<QRectF> pictures = Book::findPictures(page);
        QCOMPARE(pictures.size(), 1);
        QVERIFY(std::abs(pictures[0].left() * 900 - 200) < 4 && std::abs(pictures[0].right() * 900 - 700) < 4);
        QVERIFY(std::abs(pictures[0].top() * 1200 - 540) < 4 && std::abs(pictures[0].bottom() * 1200 - 840) < 4);
        const QImage dark = Book::themed(page, QColor("#101418"), QColor("#e0e0e0"), pictures);
        QCOMPARE(dark.pixelColor(5, 5), QColor("#101418"));
        QCOMPARE(dark.pixel(450, 700), page.pixel(450, 700));
        // The line stays blue, and the panel is dark for its words to read on.
        const QColor line = dark.pixelColor(400, 902), panel = dark.pixelColor(700, 1100);
        QVERIFY(line.blue() > line.red() + 30);
        QVERIFY(panel.lightness() < 90);

        // So does a photograph dark all over, but not a black panel with words.
        QImage night = page;
        for (int y = 540; y < 840; ++y)
            for (int x = 200; x < 700; ++x) {
                const int shade = 4 + (x - 200) / 16 + (x * 7 + y * 13) % 9;
                night.setPixel(x, y, qRgb(shade, shade, shade + 4));
            }
        QCOMPARE(Book::findPictures(night).size(), 1);
        {
            QPainter painter(&night);
            QFont font("Noto Serif");
            font.setPixelSize(16);
            painter.setFont(font);
            painter.fillRect(200, 540, 500, 300, Qt::black);
            painter.setPen(Qt::white);
            for (int y = 570; y < 830; y += 22)
                painter.drawText(215, y, "White words on a black panel, line after line of them.");
        }
        QCOMPARE(Book::findPictures(night).size(), 0);

        // A scan is all one picture to its file, but it's paper with words on it.
        QImage scan = page.copy(0, 0, 900, 530).scaled(900, 1200);
        for (int y = 0; y < scan.height(); ++y)
            for (int x = 0; x < scan.width(); ++x)
                scan.setPixel(x, y, qRgb(qRed(scan.pixel(x, y)) * 200 / 255, qGreen(scan.pixel(x, y)) * 195 / 255,
                                         qBlue(scan.pixel(x, y)) * 180 / 255));
        QCOMPARE(Book::findPictures(scan).size(), 0);
        QVERIFY(Book::themed(scan, QColor("#101418"), QColor("#e0e0e0"), {}).pixelColor(5, 5).lightness() < 110);

        // And in a PDF, drawn small or large.
        QTemporaryDir dir;
        const QString path = dir.filePath("photo.pdf");
        {
            QPdfWriter writer(path);
            writer.setPageSize(QPageSize(QPageSize::A4));
            QPainter painter(&writer);
            painter.drawImage(QRect(writer.width() / 4, writer.height() / 3, writer.width() / 2, writer.height() / 4),
                              page.copy(200, 540, 500, 300));
        }
        Book::Error error;
        const auto book = Book::load(path, 1, &error);
        QVERIFY(book);
        for (const QSize &size : {QSize(300, 424), QSize(1000, 1414)}) {
            const QImage plain = book->renderPage(0, size);
            const QImage themed = book->renderPage(0, size, QColor("#101418"), QColor("#e0e0e0"));
            QCOMPARE(themed.pixelColor(3, 3), QColor("#101418"));
            const QPoint middle(plain.width() / 2, plain.height() * 0.46);
            QCOMPARE(themed.pixel(middle), plain.pixel(middle));
        }
    }

    void photographsAreFoundOnAnyPaper() {
        // Paper with words on it, lit as a function of the place.
        const auto sheet = [](int width, int height, const std::function<double(int, int)> &light) {
            QImage page(width, height, QImage::Format_RGB32);
            page.fill(Qt::white);
            {
                QPainter painter(&page);
                QFont font("Noto Serif");
                font.setPixelSize(16);
                painter.setFont(font);
                for (int y = 60; y < height - 40; y += 22)
                    painter.drawText(QRect(60, y - 16, width - 120, 22), Qt::AlignLeft | Qt::TextSingleLine,
                                     "The quick brown fox jumps over the lazy dog, and then does it all again in the rain, and the snow.");
            }
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x) {
                    const int shade = int(qGray(page.pixel(x, y)) * light(x, y));
                    page.setPixel(x, y, qRgb(shade, shade, shade));
                }
            return page;
        };
        // Soft shapes of many sizes, as a photograph has, between two shades.
        const auto photograph = [](QImage &page, const QRect &at, int low, int high, bool round = false) {
            const QPointF middle = QRectF(at).center();
            for (int y = at.top(); y <= at.bottom(); ++y)
                for (int x = at.left(); x <= at.right(); ++x) {
                    if (round && std::hypot(x - middle.x(), y - middle.y()) > at.width() / 2.0)
                        continue;
                    const double wave = 0.5 + 0.25 * std::sin(x / 17.0 + std::sin(y / 23.0) * 2) + 0.25 * std::sin(y / 11.0 + x / 41.0);
                    const int shade = int(low + (high - low) * wave);
                    page.setPixel(x, y, qRgb(shade, shade, shade));
                }
        };
        const auto covers = [](const QList<QRectF> &pictures, double x, double y) {
            return std::any_of(pictures.begin(), pictures.end(), [&](const QRectF &r) { return r.contains(x, y); });
        };
        const auto isBox = [](const QList<QRectF> &pictures, const QImage &page, const QRect &box) {
            return pictures.size() == 1 && std::abs(pictures[0].left() * page.width() - box.left()) < 6
                && std::abs(pictures[0].right() * page.width() - box.right()) < 6
                && std::abs(pictures[0].top() * page.height() - box.top()) < 6
                && std::abs(pictures[0].bottom() * page.height() - box.bottom()) < 6;
        };
        const auto white = [](int, int) { return 1.0; };
        const QRect box(200, 400, 500, 350);

        // A page lit unevenly, dark toward the spine, is still paper.
        const auto spine = [](int x, int) { return (130 + 95 * std::min(1.0, x / 600.0)) / 255; };
        QImage page = sheet(900, 1200, spine);
        QVERIFY(Book::findPictures(page).isEmpty());
        // And a photograph on it is found.
        photograph(page, box, 10, 150);
        QVERIFY(isBox(Book::findPictures(page), page, box));
        // On evenly grey paper.
        page = sheet(900, 1200, [](int, int) { return 200 / 255.0; });
        photograph(page, box, 10, 240);
        QVERIFY(isBox(Book::findPictures(page), page, box));
        // Across the top of a grey page, to its edges.
        page = sheet(900, 1200, [](int, int) { return 200 / 255.0; });
        photograph(page, QRect(0, 0, 900, 600), 10, 240);
        QVERIFY(isBox(Book::findPictures(page), page, QRect(0, 0, 900, 600)));
        // A bright one, as of snow.
        page = sheet(900, 1200, white);
        photograph(page, box, 150, 230);
        QVERIFY(isBox(Book::findPictures(page), page, box));
        // One the size of the page is kept whole.
        photograph(page, page.rect(), 20, 230);
        QVERIFY(isBox(Book::findPictures(page), page, page.rect()));
        // On a very long page, and one as small as an author's portrait.
        page = sheet(900, 9000, white);
        photograph(page, QRect(180, 4000, 540, 216), 10, 220);
        QVERIFY(isBox(Book::findPictures(page), page, QRect(180, 4000, 540, 216)));
        page = sheet(900, 1200, white);
        photograph(page, QRect(100, 400, 64, 80), 10, 220);
        QVERIFY(isBox(Book::findPictures(page), page, QRect(100, 400, 64, 80)));
        // A round one leaves its corners to the page.
        page = QImage(900, 1200, QImage::Format_RGB32);
        page.fill(Qt::white);
        photograph(page, QRect(300, 400, 300, 300), 10, 220, true);
        const QList<QRectF> round = Book::findPictures(page);
        QVERIFY(covers(round, 450 / 900.0, 550 / 1200.0) && covers(round, 310 / 900.0, 550 / 1200.0));
        QVERIFY(!covers(round, 310 / 900.0, 410 / 1200.0) && !covers(round, 590 / 900.0, 690 / 1200.0));
        const QImage dark = Book::themed(page, QColor("#101418"), QColor("#e0e0e0"), round);
        int bright = 0;
        for (int y = 390; y < 710; ++y)
            for (int x = 290; x < 610; ++x)
                bright += qGray(dark.pixel(x, y)) > 235;
        QVERIFY(bright < 30);
    }

    void backendKeepsTheThemeForPdfsAndComicsApart() {
        QTemporaryDir state, files;
        FakePicker picker;
        const QString comic = files.filePath("comic.cbz"), pdf = files.filePath("paper.pdf");
        {
            QImage image(200, 300, QImage::Format_RGB32);
            image.fill(Qt::white);
            QBuffer png;
            png.open(QIODevice::WriteOnly);
            image.save(&png, "PNG");
            archive *zip = archive_write_new();
            archive_write_set_format_zip(zip);
            archive_write_open_filename(zip, comic.toUtf8());
            archive_entry *entry = archive_entry_new();
            archive_entry_set_pathname(entry, "1.png");
            archive_entry_set_size(entry, png.data().size());
            archive_entry_set_filetype(entry, AE_IFREG);
            archive_entry_set_perm(entry, 0644);
            archive_write_header(zip, entry);
            archive_write_data(zip, png.data().constData(), size_t(png.data().size()));
            archive_entry_free(entry);
            archive_write_close(zip);
            archive_write_free(zip);
            QPdfWriter writer(pdf);
            QPainter painter(&writer);
            painter.drawText(500, 500, "Paper");
        }
        {
            Backend backend(state.path(), &picker);
            backend.openFile(pdf);
            QTRY_COMPARE(backend.kind(), QString("pdf"));
            backend.setTintPages(true);
            QSignalSpy changed(&backend, &Backend::tintChanged);
            backend.openFile(comic);
            QTRY_COMPARE(backend.kind(), QString("comic"));
            QVERIFY(changed.count() > 0);
            QVERIFY(!backend.tintPages());
            backend.save();
        }
        Backend again(state.path(), &picker);
        again.openFile(pdf);
        QTRY_COMPARE(again.kind(), QString("pdf"));
        QVERIFY(again.tintPages());
        // A library from before they were kept apart had one choice for both.
        again.save();
        QFile file(state.filePath("library.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject saved = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        QCOMPARE(saved.value("tintComics"), QJsonValue(false));
        saved.remove("tintComics");
        QTemporaryDir older;
        QVERIFY(write(older.filePath("library.json"), QJsonDocument(saved).toJson()));
        Backend before(older.path(), &picker);
        before.openFile(comic);
        QTRY_COMPARE(before.kind(), QString("comic"));
        QVERIFY(before.tintPages());
    }

    void pdfSearchWhileTurningPages() {
        QTemporaryDir files;
        Book::Error error;
        const auto book = Book::load(writePdf(files.path(), 30), 1, &error);
        QVERIFY(book);
        auto search = QtConcurrent::run([book] { return book->search("1"); });
        for (int page : {1, 11, 21}) {
            QVERIFY(!book->renderPage(page, QSize(300, 600)).isNull());
            QCOMPARE(book->plainText(page).trimmed(), QString::number(page + 1));
        }
        // Pages 1, 10 through 19 and 21 match, with two hits on 11.
        const auto hits = search.result();
        QCOMPARE(hits.size(), 13);
        QCOMPARE(hits.last().section, 20);
        QCOMPARE(hits.last().context, QString("21"));
    }

    void lockedPdfsNeedTheirPassword() {
        QTemporaryDir dir;
        const QString locked = lockPdf(writePdf(dir.path(), 2), "sesame");
        QVERIFY2(!locked.isEmpty(), "qpdf couldn't lock the PDF");
        Book::Error error;
        QVERIFY(!Book::load(locked, 1, &error));
        QCOMPARE(error, Book::Error::Locked);
        QVERIFY(!Book::load(locked, 1, &error, "wrong"));
        QCOMPARE(error, Book::Error::WrongPassword);
        const auto book = Book::load(locked, 1, &error, "sesame");
        QVERIFY(book);
        QCOMPARE(book->sectionCount(), 2);
        QVERIFY(book->cover(480).isNull());
        QVERIFY(!book->renderPage(0, QSize(100, 140)).isNull());
        QCOMPARE(book->plainText(1).trimmed(), QString("2"));
    }

    void comicOrdersPagesByNumber() {
        const QLocale previous;
        const auto restore = qScopeGuard([previous] { QLocale::setDefault(previous); });
        QLocale::setDefault(QLocale::c());
        QTemporaryDir dir;
        const QString path = dir.filePath("comic.cbz");
        QVERIFY(writeZip(path, {{"page10.png", png(30, 20)},
                                {"page2.png", png(20, 20)},
                                {"notes.txt", "not a page"},
                                {"__MACOSX/page1.png", "junk"},
                                {"page1.png", png(10, 20)}}));
        Book::Error error;
        const auto book = Book::load(path, 1, &error);
        QVERIFY(book);
        QCOMPARE(book->kind, Book::Kind::Comic);
        QCOMPARE(book->aspects, QList<double>({0.5, 1.0, 1.5}));
        QCOMPARE(book->renderPage(2, QSize(300, 200)).size(), QSize(300, 200));
    }

    void markdownBreaksAtHeadings() {
        QTemporaryDir dir;
        const QString path = writeText(dir.filePath("notes.md"),
                                       "# Field Notes\nIntro.\n\n## One\nText.\n```\n# not a heading\n```\n## Two ##\nMore.\n");
        Book::Error error;
        const auto book = Book::load(path, 1, &error);
        QVERIFY(book);
        QCOMPARE(book->kind, Book::Kind::Markdown);
        QCOMPARE(book->title, QString("Field Notes"));
        QCOMPARE(book->sectionCount(), 3);
        QVERIFY(book->sections[1].contains("# not a heading"));
        QCOMPARE(book->toc.size(), 3);
        QCOMPARE(book->toc[2].title, QString("Two"));
        QCOMPARE(book->toc[2].section, 2);
        QCOMPARE(book->toc[2].depth, 1);
    }

    void markdownTitleStaysWithFirstChapter() {
        QTemporaryDir dir;
        const QString path = writeText(dir.filePath("book.md"),
                                       "# The Lighthouse\n\n## One\nDusk.\n\n## Two\nMorning.\n");
        Book::Error error;
        const auto book = Book::load(path, 1, &error);
        QVERIFY(book);
        QCOMPARE(book->title, QString("The Lighthouse"));
        QCOMPARE(book->sectionCount(), 2);
        QVERIFY(book->sections[0].startsWith("# The Lighthouse"));
        QVERIFY(book->sections[0].contains("Dusk."));
        QCOMPARE(book->toc.size(), 3);
        QCOMPARE(book->toc[0].section, 0);
        QCOMPARE(book->toc[1].section, 0);
        QCOMPARE(book->toc[2].section, 1);
    }

    void textBreaksBetweenParagraphs() {
        QTemporaryDir dir;
        QStringList paragraphs;
        for (int i = 0; i < 3000; ++i)
            paragraphs << QString("Paragraph %1 of a long story.").arg(i);
        const QString text = paragraphs.join("\n\n");
        Book::Error error;
        const auto book = Book::load(writeText(dir.filePath("story.txt"), text.toUtf8()), 1, &error);
        QVERIFY(book);
        QCOMPARE(book->kind, Book::Kind::Text);
        QVERIFY(book->sectionCount() > 3);
        QCOMPARE(book->sections.join("\n\n"), text);
    }

    void unreadableFilesSayWhy() {
        QTemporaryDir dir;
        Book::Error error;
        QVERIFY(!Book::load(dir.filePath("nowhere.pdf"), 1, &error));
        QCOMPARE(error, Book::Error::Missing);
        QVERIFY(!Book::load(writeText(dir.filePath("blob.bin"), QByteArray("\x01\x00\x02", 3)), 1, &error));
        QCOMPARE(error, Book::Error::Unsupported);
        QVERIFY(!Book::load(writeText(dir.filePath("broken.epub"), "PK\x03\x04 not really"), 1, &error));
        QCOMPARE(error, Book::Error::Unreadable);
    }

    void providerDrawsOnlyTheOpenBook() {
        QTemporaryDir dir;
        Book::Error error;
        const auto book = Book::load(writePdf(dir.path(), 2), 5, &error);
        QVERIFY(book);
        QVERIFY(!PageProvider::image(*book, "page/5/1", QSize(200, 300)).isNull());
        QVERIFY(!PageProvider::image(*book, "page/5/0/101010/eeeeee", QSize(200, 300)).isNull());
        QVERIFY(PageProvider::image(*book, "page/4/1", QSize(200, 300)).isNull());
        // Through the engine, a stale request is answered blank, not failed.
        auto open = std::make_shared<OpenBook>();
        PageProvider provider(open);
        QSize size;
        QCOMPARE(provider.requestImage("page/5/1", &size, QSize(200, 300)).size(), QSize(1, 1));
        open->set(book);
        QVERIFY(provider.requestImage("page/5/1", &size, QSize(200, 300)).width() > 1);
        QVERIFY(PageProvider::image(*book, "page/5/9", QSize(200, 300)).isNull());
        // A page drawn is kept: with the file gone, only another size is blank.
        QVERIFY(QFile::remove(book->path));
        QVERIFY(provider.requestImage("page/5/1", &size, QSize(200, 300)).width() > 1);
        QCOMPARE(provider.requestImage("page/5/1", &size, QSize(400, 600)).size(), QSize(1, 1));
        // Closing the book lets go of its pages, and one still being drawn then isn't kept.
        QCOMPARE(open->drawn.size(), 1);
        open->set(nullptr);
        QCOMPARE(open->drawn.size(), 0);
        open->keep(book, "page/5/1@200x300", QImage(200, 300, QImage::Format_ARGB32));
        QCOMPARE(open->drawn.size(), 0);
    }

    void backendRemembersWhereReadingStopped() {
        QTemporaryDir state, files;
        const QString path = writeText(files.filePath("notes.md"), "# A\none\n# B\ntwo\n# C\nthree\n");
        {
            FakePicker picker;
            Backend backend(state.path(), &picker);
            backend.openFile(path);
            QTRY_VERIFY(backend.isOpen());
            QCOMPARE(backend.title(), QString("A"));
            QCOMPARE(backend.sectionCount(), 3);
            QCOMPARE(backend.textFormat(), int(Qt::MarkdownText));
            QVERIFY(backend.text().contains("one"));
            backend.goTo(2, 0.5);
            QVERIFY(backend.text().contains("three"));
            QCOMPARE(backend.tocIndex(), 2);
            QVERIFY(qAbs(backend.progress() - 2.5 / 3) < 1e-9);
        }
        FakePicker picker;
        Backend backend(state.path(), &picker);
        QCOMPARE(backend.library().size(), 1);
        const QVariantMap entry = backend.library().first().toMap();
        QCOMPARE(entry.value("title").toString(), QString("A"));
        QVERIFY(entry.value("exists").toBool());
        QVERIFY(qAbs(entry.value("progress").toDouble() - 2.5 / 3) < 1e-9);
        backend.openRecent(0);
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.section(), 2);
        QCOMPARE(backend.position(), 0.5);

        backend.close();
        QVERIFY(!backend.isOpen());
        backend.forget(0);
        QVERIFY(backend.library().isEmpty());
    }

    void backendRemembersHowPagesTurn() {
        QTemporaryDir state;
        FakePicker picker;
        {
            Backend backend(state.path(), &picker);
            QCOMPARE(backend.transition(), QString("none"));
            backend.setTransition("sideways");
            QCOMPARE(backend.transition(), QString("none"));
            backend.setTransition("cover");
            backend.save();
        }
        Backend again(state.path(), &picker);
        QCOMPARE(again.transition(), QString("cover"));
    }

    void backendCountsProgressByWords() {
        QTemporaryDir state, files;
        FakePicker picker;
        // A title page with no reading in it, a long chapter and a short one.
        QString markdown = "# Title\n\n## Long\n";
        for (int i = 0; i < 100; ++i)
            markdown += "one two three four five six seven eight nine ten\n\n";
        markdown += "## Short\nOne two three four five six seven eight nine ten.\n";
        {
            Backend backend(state.path(), &picker);
            backend.openFile(writeText(files.filePath("words.md"), markdown.toUtf8()));
            QTRY_VERIFY(backend.isOpen());
            QCOMPARE(backend.sectionCount(), 2);
            // A thousand words and more at 250 a minute.
            QCOMPARE(backend.wordsPerMinute(), 250.0);
            QCOMPARE(backend.minutesLeftInChapter(), 5);
            QCOMPARE(backend.minutesLeftInBook(), 5);
            // Halfway through the long chapter is nearly halfway through the
            // book: the short chapter weighs little, not half.
            backend.setPosition(0.5);
            QVERIFY(backend.progress() > 0.48 && backend.progress() < 0.5);
            QCOMPARE(backend.minutesLeftInChapter(), 3);
            // The reader's pace is learned a little at a time, and screens too
            // short or too long to say anything are left out.
            backend.noteReading(1, 0.2);
            backend.noteReading(1000, 0.2);
            QCOMPARE(backend.wordsPerMinute(), 250.0);
            // So is a screen leafed past: about 200 words in 12 seconds is no one's reading.
            backend.noteReading(12, 0.2);
            QCOMPARE(backend.wordsPerMinute(), 250.0);
            backend.noteReading(30, 0.2);    // about 200 words in 30 seconds: 400 a minute
            QVERIFY(backend.wordsPerMinute() > 260 && backend.wordsPerMinute() < 270);
            backend.setProgressShows("book");
            backend.setProgressShows("sideways");
            QCOMPARE(backend.progressShows(), QString("book"));
            backend.save();
        }
        // The pace, the choice, and the progress the library shows are kept.
        Backend again(state.path(), &picker);
        QVERIFY(again.wordsPerMinute() > 260);
        QCOMPARE(again.progressShows(), QString("book"));
        const QVariantMap entry = again.library().value(0).toMap();
        QVERIFY(entry.value("progress").toDouble() > 0.48 && entry.value("progress").toDouble() < 0.5);
    }

    // Chapters that share a file are told apart by the place in it: the
    // label, the entry being read, its page and the time left in it.
    void backendNamesAChapterWithinAFile() {
        QTemporaryDir state, files;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        backend.openFile(writeCantoEpub(files.path()));
        QTRY_VERIFY(backend.isOpen());
        Book::Error error;
        const auto book = Book::load(files.path() + "/cantos.epub", 1, &error);
        QVERIFY(book);
        book->prepareTocOffsets();
        QCOMPARE(book->toc.size(), 5);
        const int second = book->tocOffset(3), third = book->tocOffset(4);
        QVERIFY(book->tocOffset(2) > 0 && second > book->tocOffset(2) && third > second);
        QVERIFY(book->plainText(1).mid(second, 7) == QString("Canto 2"));
        // A place not known is in what the file begins with.
        QCOMPARE(book->tocIndexAt(1), 1);
        QCOMPARE(book->tocIndexAt(1, second - 1), 2);
        QCOMPARE(book->tocIndexAt(1, second), 3);
        QCOMPARE(book->chapterLabel(1, third + 5), QString("Inferno  \u00b7  Canto III"));
        // Before the first canto, in the part's own heading, it is the part.
        QCOMPARE(book->tocIndexAt(1, 0), 1);

        backend.goTo(1);
        QCOMPARE(backend.chapterLabel(), QString("Inferno"));
        // Once the cantos have been found in the file, on another thread.
        backend.setCharacter(second + 10);
        QTRY_COMPARE(backend.tocIndex(), 3);
        QCOMPARE(backend.chapterLabel(), QString("Inferno  \u00b7  Canto II"));
        // A page that ends in the next canto's first lines is named for it.
        backend.setCharacterEnd(third + 10);
        QCOMPARE(backend.tocIndex(), 4);
        backend.setCharacterEnd(third - 1);
        QCOMPARE(backend.tocIndex(), 3);
        // The time left is to the next canto, not to the file's end.
        const int inSecond = backend.minutesLeftInChapter();
        backend.setCharacter(third + 10);
        backend.setCharacterEnd(third + 20);
        const int inThird = backend.minutesLeftInChapter();
        QVERIFY(inSecond >= 2);
        QVERIFY(std::abs(inThird - inSecond) <= 1);
        backend.setCharacter((third + int(book->plainText(1).size())) / 2);
        QVERIFY(backend.minutesLeftInChapter() < inThird);
        // Each canto has its own page in the contents.
        backend.setPageLayout(400, 300, "Noto Serif", 16, 1.5, false);
        QTRY_VERIFY(backend.pageCount() > 3);
        QVERIFY(backend.pageOfEntry(2) < backend.pageOfEntry(3));
        QVERIFY(backend.pageOfEntry(3) < backend.pageOfEntry(4));
        QCOMPARE(backend.pageOfEntry(1), 2);
        // Another section is again a place not yet known.
        backend.goTo(0);
        QCOMPARE(backend.character(), -1);
        QCOMPARE(backend.chapterLabel(), QString("Foreword"));
    }

    void backendNamesThePartAndChapter() {
        QTemporaryDir state, files;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        backend.openFile(writeText(files.filePath("parts.md"),
                                   "# Novel\nIntro.\n## Part One\nText.\n## Part Two\nMore.\n"));
        QTRY_VERIFY(backend.isOpen());
        // The book's own title is never repeated as the chapter's.
        QCOMPARE(backend.chapterLabel(), QString());
        backend.goTo(2);
        QCOMPARE(backend.chapterLabel(), QString("Part Two"));
    }

    void backendKeepsBookmarks() {
        QTemporaryDir state, files;
        FakePicker picker;
        const QString path = writeText(files.filePath("marks.md"), "# Book\nOne.\n## Two\nTwo.\n## Three\nThree.\n");
        {
            Backend backend(state.path(), &picker);
            backend.openFile(path);
            QTRY_VERIFY(backend.isOpen());
            backend.goTo(1);
            // A picture's placeholder at the page's start isn't one of its words.
            QVERIFY(backend.toggleBookmark(0, 1, QString(QChar::ObjectReplacementCharacter) + "\nTwo.  "));
            backend.goTo(0);
            QVERIFY(backend.toggleBookmark(0.2, 0.5, "One."));
            // In reading order, with the first words there and the chapter.
            QCOMPARE(backend.bookmarks().size(), 2);
            QCOMPARE(backend.bookmarks()[0].toMap().value("text").toString(), QString("One."));
            QCOMPARE(backend.bookmarks()[1].toMap().value("chapter").toString(), QString("Two"));
            QCOMPARE(backend.bookmarks()[1].toMap().value("text").toString(), QString("Two."));
            // B on a marked page takes the mark away.
            QVERIFY(!backend.toggleBookmark(0.1, 0.4, ""));
            QCOMPARE(backend.bookmarks().size(), 1);
            // Going to one leaves a place to come back to.
            backend.goToBookmark(0);
            QCOMPARE(backend.section(), 1);
            QVERIFY(backend.goBack());
            QCOMPARE(backend.section(), 0);
            // Another book and back: they're still there.
            backend.close();
            QVERIFY(backend.bookmarks().isEmpty());
            backend.openFile(path);
            QTRY_VERIFY(backend.isOpen());
            QCOMPARE(backend.bookmarks().size(), 1);
            backend.save();
        }
        Backend again(state.path(), &picker);
        again.openFile(path);
        QTRY_VERIFY(again.isOpen());
        QCOMPARE(again.bookmarks().size(), 1);
        again.removeBookmark(0);
        QVERIFY(again.bookmarks().isEmpty());
    }

    void onlyVisiblePagesCountTowardsFinishing() {
        QTemporaryDir state, files;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        const QString path = files.filePath("wide.cbz");
        QVERIFY(writeZip(path, {{"1.png", png(20, 30)}, {"2.png", png(20, 30)},
                                {"3.png", png(50, 30)}, {"4.png", png(20, 30)}}));
        backend.setSpread(true);
        backend.openFile(path);
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.progress(), 0.5);
        backend.setPanelView(true);
        QCOMPARE(backend.progress(), 0.25);
        backend.setPanelView(false);
        QSignalSpy finished(&backend, &Backend::bookFinished);
        backend.goTo(2);
        QCOMPARE(backend.progress(), 0.75);
        QCOMPARE(finished.count(), 0);
        backend.goTo(3);
        QCOMPARE(finished.count(), 1);
    }

    void backendWatchesForTheFirstBooksFolder() {
        QTemporaryDir state, home;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        // Let the initial scan finish before the folder comes into existence.
        QCoreApplication::processEvents();
        backend.setFolders({home.filePath("Books")});
        QVERIFY(QDir(home.path()).mkdir("Books"));
        const QString path = writeText(home.filePath("Books/one.txt"), "The first one.");
        QTRY_COMPARE(backend.library().size(), 1);
        QCOMPARE(backend.library().first().toMap().value("path").toString(), path);
        QVERIFY(!backend.library().first().toMap().value("started").toBool());
    }

    void backendWatchesAFolder() {
        QTemporaryDir state, books;
        FakePicker picker;
        writeText(books.filePath("first-book.md"), "# First Book\nText.\n");
        QDir(books.path()).mkpath("shelf");
        writeText(books.filePath("shelf/second_book.txt"), "Plain text.\n");
        writeText(books.filePath("notes.doc"), "Not a book.\n");
        Backend backend(state.path(), &picker);
        QVERIFY(backend.library().isEmpty());
        backend.setFolders({books.path()});
        // The books there join the library, not yet started, under tidy titles.
        QCOMPARE(backend.library().size(), 2);
        const auto titles = [&] {
            QStringList out;
            for (const QVariant &book : backend.library())
                out << book.toMap().value("title").toString();
            out.sort();
            return out;
        };
        QCOMPARE(titles(), QStringList({"First Book", "Second Book"}));
        QVERIFY(!backend.library()[0].toMap().value("started").toBool());
        // One put there later arrives by itself.
        writeText(books.filePath("third.md"), "# Third\nMore.\n");
        QTRY_COMPARE(backend.library().size(), 3);
        // One taken away that was never opened leaves.
        QFile::remove(books.filePath("shelf/second_book.txt"));
        QTRY_COMPARE(backend.library().size(), 2);
        // Forgotten, it stays away, until it's opened again.
        backend.forgetPath(books.filePath("third.md"));
        QCOMPARE(backend.library().size(), 1);
        writeText(books.filePath("another.md"), "# Another\n");
        QTRY_COMPARE(backend.library().size(), 2);
        QVERIFY(!titles().contains("Third"));
        backend.openFile(books.filePath("third.md"));
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.library().size(), 3);
        backend.close();
        // Forgotten and put back, it is listed as it was; then forgotten
        // again, it stays away as before.
        backend.forgetPath(books.filePath("third.md"));
        QCOMPARE(backend.library().size(), 2);
        backend.unforget();
        QCOMPARE(backend.library().size(), 3);
        QVERIFY(titles().contains("Third"));
        backend.unforget();
        QCOMPARE(backend.library().size(), 3);
        // One that arrives half written, as a download does, is read again
        // once it's whole: its own title, not its file's.
        QTemporaryDir made;
        QFile whole(writeEpub(made.path()));
        QVERIFY(whole.open(QIODevice::ReadOnly));
        const QByteArray bytes = whole.readAll();
        writeText(books.filePath("late.epub"), bytes.left(bytes.size() / 2));
        const auto titleOf = [&](const QString &file) {
            for (const QVariant &book : backend.library())
                if (book.toMap().value("path").toString() == books.filePath(file))
                    return book.toMap().value("title").toString();
            return QString();
        };
        QTRY_COMPARE(titleOf("late.epub"), QString("Late"));
        QTest::qWait(1200);
        writeText(books.filePath("late.epub"), bytes);
        QTRY_COMPARE_WITH_TIMEOUT(titleOf("late.epub"), QString("A Small & Quiet Book"), 10000);
    }

    // A library begun again, its covers kept: a book whose cover is there
    // from before is still read for its title, not left at its file's name.
    void backendReadsABookWhoseCoverItAlreadyHas() {
        QTemporaryDir first, again, books;
        FakePicker picker;
        QVERIFY(QFile::rename(writePdf(books.path(), 1), books.filePath("draft-7.pdf")));
        const auto titleIn = [](Backend &backend) {
            return backend.library().isEmpty() ? QString() : backend.library()[0].toMap().value("title").toString();
        };
        {
            Backend backend(first.path(), &picker);
            backend.setFolders({books.path()});
            QTRY_COMPARE(titleIn(backend), QString("Paper"));
            QTRY_VERIFY(!backend.library()[0].toMap().value("cover").toString().isEmpty());
        }
        QDir().mkpath(again.filePath("covers"));
        for (const QFileInfo &cover : QDir(first.filePath("covers")).entryInfoList(QDir::Files))
            QVERIFY(QFile::copy(cover.filePath(), again.filePath("covers/" + cover.fileName())));
        Backend backend(again.path(), &picker);
        backend.setFolders({books.path()});
        QCOMPARE(titleIn(backend), QString("Draft 7"));
        QVERIFY(!backend.library()[0].toMap().value("cover").toString().isEmpty());
        QTRY_COMPARE(titleIn(backend), QString("Paper"));
    }

    void backendKnowsEachCoversShape() {
        QTemporaryDir state, books;
        FakePicker picker;
        writePdf(books.path(), 1);
        writeText(books.filePath("plain.md"), "# Plain\nText.\n");
        Backend backend(state.path(), &picker);
        backend.setFolders({books.path()});
        const auto aspectOf = [&](const QString &kind) {
            for (const QVariant &book : backend.library())
                if (book.toMap().value("kind").toString() == kind)
                    return book.toMap().value("aspect").toDouble();
            return -1.0;
        };
        // A page's cover is the page's shape; a book without one has none.
        QTRY_VERIFY(aspectOf("pdf") > 0.3 && aspectOf("pdf") < 1.5);
        QCOMPARE(aspectOf("markdown"), 0.0);
        // And how light it is down the edge a spine shows: a white page's
        // margin is all but white, and plain; a book without one, not known.
        const auto edgeOf = [&](const QString &kind, const char *key) {
            for (const QVariant &book : backend.library())
                if (book.toMap().value("kind").toString() == kind)
                    return book.toMap().value(key).toDouble();
            return -2.0;
        };
        QTRY_VERIFY(edgeOf("pdf", "edge") > 0.9);
        QVERIFY(edgeOf("pdf", "edgeSpread") < 0.1);
        QCOMPARE(edgeOf("markdown", "edge"), -1.0);
    }

    void backendKeepsCoversAndFinishedBooks() {
        QTemporaryDir state, files;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        // A PDF's cover is its first page, kept in the cache.
        backend.openFile(writePdf(files.path(), 2));
        QTRY_VERIFY(backend.isOpen());
        QTRY_VERIFY(!backend.library()[0].toMap().value("cover").toString().isEmpty());
        QVERIFY(QFileInfo::exists(QUrl(backend.library()[0].toMap().value("cover").toString()).toLocalFile()));
        // Read to the end, a book is finished, and says so once.
        QSignalSpy finished(&backend, &Backend::bookFinished);
        backend.openFile(writeText(files.filePath("short.md"), "# Short\nOne.\n## End\nTwo.\n"));
        QTRY_VERIFY(backend.isOpen());
        QVERIFY(!backend.library()[0].toMap().value("finished").toBool());
        backend.goTo(1, 1);
        QCOMPARE(finished.count(), 1);
        QVERIFY(backend.library()[0].toMap().value("finished").toBool());
        QCOMPARE(backend.library()[0].toMap().value("progress").toDouble(), 1.0);
        backend.setPosition(0.5);
        QCOMPARE(finished.count(), 1);
        // And can be marked otherwise.
        backend.setFinished(backend.library()[0].toMap().value("path").toString(), false);
        QVERIFY(!backend.library()[0].toMap().value("finished").toBool());
    }

    void backendKeepsHighlightsAndNotes() {
        QTemporaryDir state, files;
        FakePicker picker;
        const QString path = writeText(files.filePath("marked.md"),
                                       "# Marked\n\n## One\nThe keeper climbed the stairs at dusk.\n\n## Two\nMorning came grey.\n");
        {
            Backend backend(state.path(), &picker);
            backend.openFile(path);
            QTRY_VERIFY(backend.isOpen());
            const QString text = backend.text();
            QVERIFY(backend.addHighlight(4, 10, "keeper", "yellow") >= 0);
            QCOMPARE(backend.highlightAt(5), 0);
            QCOMPARE(backend.highlightAt(20), -1);
            backend.setHighlightNote(0, "  Who keeps the light.  ");
            // A wider highlight over it takes its place, and keeps its note.
            QVERIFY(backend.addHighlight(0, 18, "The keeper climbed", "green") >= 0);
            QCOMPARE(backend.highlights().size(), 1);
            QVariantMap mark = backend.highlights()[0].toMap();
            QCOMPARE(mark.value("note").toString(), QString("Who keeps the light."));
            QCOMPARE(mark.value("color").toString(), QString("green"));
            QCOMPARE(mark.value("chapter").toString(), QString("One"));
            backend.setHighlightColor(0, "purple");
            QCOMPARE(backend.highlights()[0].toMap().value("color").toString(), QString("green"));
            backend.goTo(1);
            backend.addHighlight(0, 7, "Morning", "pink");
            backend.save();
        }
        Backend again(state.path(), &picker);
        again.openFile(path);
        QTRY_VERIFY(again.isOpen());
        QCOMPARE(again.highlights().size(), 2);
        // As Markdown: the book, each chapter, the passage quoted, and the note.
        again.copyNotes();
        const QString markdown = QGuiApplication::clipboard()->text();
        QVERIFY(markdown.startsWith("# Marked\n"));
        QVERIFY(markdown.contains("## One\n\n> The keeper climbed\n\nWho keeps the light.\n"));
        QVERIFY(markdown.contains("## Two\n\n> Morning\n"));
        // The notes list bookmarks with the highlights, in reading order: a
        // bookmark at the top of the second chapter comes after the first's
        // highlight and before the second's.
        again.goTo(1);
        QVERIFY(again.toggleBookmark(0, 0.01, "Morning came grey."));
        const QVariantList notebook = again.notebook();
        QCOMPARE(notebook.size(), 3);
        QCOMPARE(notebook[0].toMap().value("kind").toString(), QString("highlight"));
        QCOMPARE(notebook[1].toMap().value("kind").toString(), QString("bookmark"));
        QCOMPARE(notebook[1].toMap().value("index").toInt(), 0);
        QCOMPARE(notebook[2].toMap().value("text").toString(), QString("Morning"));
        again.copyNotes();
        QVERIFY(QGuiApplication::clipboard()->text().contains("## Two\n\n*Bookmark*: Morning came grey.\n\n> Morning\n"));
        again.goTo(0);
        // Going to one leaves a place to come back to.
        again.goToHighlight(0);
        QCOMPARE(again.section(), 0);
        QCOMPARE(again.target(), 0);
        again.removeHighlight(1);
        QCOMPARE(again.highlights().size(), 1);
    }

    void backendJoinsHighlights() {
        QTemporaryDir state, files;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        backend.openFile(writeText(files.filePath("joined.txt"), "One two. Three four. Five six.\nSeven eight.\n"));
        QTRY_VERIFY(backend.isOpen());
        const QString all = backend.text();
        const auto add = [&](const QString &words, const QString &color = "yellow") {
            const int at = int(all.indexOf(words));
            return backend.addHighlight(at, at + int(words.size()), words, color);
        };
        const auto texts = [&] {
            QStringList list;
            for (const QVariant &mark : backend.highlights())
                list << mark.toMap().value("text").toString();
            return list;
        };
        // Dragged on from inside the first into the next sentence.
        QCOMPARE(add("One two."), 0);
        backend.setHighlightNote(0, "Counting.");
        QCOMPARE(add("two. Three"), 0);
        QCOMPARE(texts(), QStringList{"One two. Three"});
        QCOMPARE(backend.highlights()[0].toMap().value("note").toString(), QString("Counting."));
        // Carried on from its end, with only a space between.
        QCOMPARE(add("four."), 0);
        QCOMPARE(texts(), QStringList{"One two. Three four."});
        // Words inside one leave it whole.
        QCOMPARE(add("Three"), 0);
        QCOMPARE(texts(), QStringList{"One two. Three four."});
        // Beside one of another color, or on the next line, it stays apart.
        QCOMPARE(add("Five six.", "blue"), 1);
        QCOMPARE(add("Seven", "blue"), 2);
        QCOMPARE(texts(), QStringList({"One two. Three four.", "Five six.", "Seven"}));
        // One across several joins them all, from the first's start to the last's end.
        QCOMPARE(add("four. Five six.\nSeven eight", "green"), 0);
        QCOMPARE(texts(), QStringList{"One two. Three four. Five six.\nSeven eight"});
        QCOMPARE(backend.highlights()[0].toMap().value("color").toString(), QString("green"));
        QCOMPARE(backend.highlights()[0].toMap().value("note").toString(), QString("Counting."));
    }

    void backendJoinsPageHighlights() {
        QTemporaryDir state, files;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        backend.openFile(writePdf(files.path(), 2));
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.addPageHighlight(0, 0.1, 0.1, 0.3, 0.1, "yellow"), 0);
        backend.setHighlightNote(0, "Above.");
        // Apart from it, and on another page.
        QCOMPARE(backend.addPageHighlight(0, 0.6, 0.25, 0.2, 0.1, "yellow"), 1);
        QCOMPARE(backend.addPageHighlight(1, 0.1, 0.1, 0.3, 0.1, "yellow"), 2);
        // Over the first alone.
        QCOMPARE(backend.addPageHighlight(0, 0.2, 0.15, 0.5, 0.05, "blue"), 0);
        QCOMPARE(backend.highlights().size(), 3);
        // Over the first again, and grown by it to reach the second.
        QCOMPARE(backend.addPageHighlight(0, 0.15, 0.19, 0.05, 0.08, "blue"), 0);
        QCOMPARE(backend.highlights().size(), 2);
        const QVariantMap mark = backend.highlights()[0].toMap();
        QCOMPARE(mark.value("x").toDouble(), 0.1);
        QCOMPARE(mark.value("y").toDouble(), 0.1);
        QCOMPARE(mark.value("width").toDouble(), 0.7);
        QCOMPARE(mark.value("height").toDouble(), 0.25);
        QCOMPARE(mark.value("note").toString(), QString("Above."));
    }

    void commandsPrintHighlights() {
        QTemporaryDir state, files;
        FakePicker picker;
        const QString path = writeText(files.filePath("quoted.md"), "# Quoted\n\n## One\nThe keeper climbed the stairs.\n");
        {
            Backend backend(state.path() + "/omaread", &picker);
            backend.openFile(path);
            QTRY_VERIFY(backend.isOpen());
            const int at = backend.addHighlight(0, 10, "The keeper", "blue");
            backend.setHighlightNote(at, "A lighthouse keeper.");
            backend.save();
        }
        // The command reads the library where the app keeps it.
        const QByteArray before = qgetenv("XDG_STATE_HOME");
        qputenv("XDG_STATE_HOME", state.path().toUtf8());
        Run run = omaread({"highlights", path});
        QCOMPARE(run.code, 0);
        QVERIFY(QString::fromUtf8(run.out).contains("> The keeper\n\nA lighthouse keeper.\n"));
        run = omaread({"highlights", path, "--json"});
        const QJsonObject json = QJsonDocument::fromJson(run.out).object();
        QCOMPARE(json.value("highlights").toArray().size(), 1);
        QCOMPARE(json.value("highlights").toArray()[0].toObject().value("chapter").toString(), QString("One"));
        QCOMPARE(json.value("highlights").toArray()[0].toObject().value("color").toString(), QString("blue"));
        run = omaread({"highlights", writeText(files.filePath("plain.md"), "# Plain\nText.\n")});
        QCOMPARE(run.code, 0);
        QVERIFY(QString::fromUtf8(run.out).contains("No highlights"));
        if (before.isNull())
            qunsetenv("XDG_STATE_HOME");
        else
            qputenv("XDG_STATE_HOME", before);
    }

    void comicsSayHowTheyAreRead() {
        QTemporaryDir state, files;
        const QString path = files.filePath("night_ferry_02.cbz");
        QVERIFY(writeZip(path, {{"ComicInfo.xml", "<?xml version=\"1.0\"?><ComicInfo><Series>The Night Ferry</Series>"
                                                  "<Number>2</Number><Title>Lights</Title><Writer>Mira Sato</Writer>"
                                                  "<Manga>YesAndRightToLeft</Manga></ComicInfo>"},
                                {"001.png", png(20, 30)}, {"002.png", png(20, 30)}, {"003.png", png(20, 30)}}));
        Book::Error error;
        const auto book = Book::load(path, 1, &error);
        QVERIFY(book);
        QCOMPARE(book->title, QString("The Night Ferry 2: Lights"));
        QCOMPARE(book->author, QString("Mira Sato"));
        QVERIFY(book->rightToLeft);
        QCOMPARE(book->sectionCount(), 3);
        // The reader can say otherwise, and it's kept with the book.
        FakePicker picker;
        {
            Backend backend(state.path(), &picker);
            backend.openFile(path);
            QTRY_VERIFY(backend.isOpen());
            QVERIFY(backend.rightToLeft());
            backend.setRightToLeft(false);
            backend.save();
        }
        Backend again(state.path(), &picker);
        again.openFile(path);
        QTRY_VERIFY(again.isOpen());
        QVERIFY(!again.rightToLeft());
    }

    void lettersAreNotTakenForPanels() {
        // A title strip: two words in heavy letters on bare paper, far enough
        // apart to be cut from each other. Neither is a panel, so the page has none.
        QImage strip(3600, 900, QImage::Format_RGB32);
        strip.fill(Qt::white);
        QPainter painter(&strip);
        painter.setPen(QPen(QColor("#2a1a10"), 50, Qt::SolidLine, Qt::RoundCap));
        // Each word a row of joined letters: bowls, with stems that rise
        // above them or hang below, as a title's hand-drawn letters do.
        for (int word = 0; word < 2; ++word) {
            for (int letter = 0; letter < 5; ++letter) {
                const int x = 500 + word * 1600 + letter * 180;
                painter.drawEllipse(x + 20, 400, 120, 130);
                if (letter % 2 == 1)
                    painter.drawLine(x, 250, x, 520);
                else if (letter > 0)
                    painter.drawLine(x, 400, x, 650);
            }
        }
        painter.end();
        QVERIFY(Book::findPanels(strip, false).isEmpty());

        // Panels that are mostly paper, with only a line around them and a
        // little drawn inside, are still panels: they are framed.
        QImage page(600, 900, QImage::Format_RGB32);
        page.fill(Qt::white);
        painter.begin(&page);
        painter.setPen(QPen(Qt::black, 3));
        for (int i = 0; i < 3; ++i) {
            painter.drawRect(30, 30 + i * 285, 540, 255);
            painter.drawEllipse(240, 110 + i * 285, 90, 90);
        }
        painter.end();
        QCOMPARE(Book::findPanels(page, false).size(), 3);
    }

    void comicPagesAreCutIntoPanels() {
        const QList<QRectF> panels = Book::findPanels(panelPage(), false);
        QCOMPARE(panels.size(), 3);
        // The wide one first, then left to right.
        QVERIFY(panels[0].width() > 0.85 && panels[0].y() < 0.1);
        QVERIFY(panels[1].x() < 0.1 && panels[1].y() > 0.45);
        QVERIFY(panels[2].x() > 0.5 && panels[2].y() > 0.45);
        // Read right to left, the lower two the other way round.
        const QList<QRectF> manga = Book::findPanels(panelPage(), true);
        QVERIFY(manga[1].x() > 0.5);
        QVERIFY(manga[2].x() < 0.1);
        // A page that is one picture has no panels to step through.
        QImage cover(600, 900, QImage::Format_RGB32);
        cover.fill(QColor("#2b4c7e"));
        QVERIFY(Book::findPanels(cover, false).isEmpty());
    }

    void pagesKnowWhereTheirContentIs() {
        // A page with wide margins: its content, with a little room kept.
        QImage page(1000, 1400, QImage::Format_RGB32);
        page.fill(Qt::white);
        QPainter painter(&page);
        painter.fillRect(200, 300, 600, 700, Qt::black);
        painter.end();
        const QRectF box = Book::contentBox(page);
        QVERIFY(qAbs(box.x() - 0.18) < 0.01);
        QVERIFY(qAbs(box.y() - (300.0 / 1400 - 0.02)) < 0.01);
        QVERIFY(qAbs(box.width() - 0.64) < 0.01);
        // A page filled to its edges, or a blank one, is left whole.
        page.fill(Qt::black);
        QCOMPARE(Book::contentBox(page), QRectF(0, 0, 1, 1));
        page.fill(Qt::white);
        QCOMPARE(Book::contentBox(page), QRectF(0, 0, 1, 1));
    }

    void backendCountsTimeRead() {
        QTemporaryDir state, files;
        FakePicker picker;
        {
            Backend backend(state.path(), &picker);
            QCOMPARE(backend.readingStats().value("week").toInt(), 0);
            backend.openFile(writeText(files.filePath("short.md"), "# Short\nOne.\n## End\nTwo.\n"));
            QTRY_VERIFY(backend.isOpen());
            backend.noteTimeRead(1);           // a glance: not reading
            backend.noteTimeRead(600);         // left open: five minutes at most
            backend.noteTimeRead(120);
            QCOMPARE(backend.readingStats().value("today").toInt(), 7);
            QCOMPARE(backend.readingStats().value("week").toInt(), 7);
            backend.goTo(1, 1);
            QCOMPARE(backend.readingStats().value("finishedThisYear").toInt(), 1);
            backend.save();
        }
        Backend again(state.path(), &picker);
        QCOMPARE(again.readingStats().value("today").toInt(), 7);
        QCOMPARE(again.readingStats().value("finishedThisYear").toInt(), 1);
    }

    void backendRemembersHowTextIsSet() {
        QTemporaryDir state;
        FakePicker picker;
        {
            Backend backend(state.path(), &picker);
            QCOMPARE(backend.typeface(), QString("serif"));
            QCOMPARE(backend.lineSpacing(), QString("normal"));
            QCOMPARE(backend.columnWidth(), QString("medium"));
            QVERIFY(!backend.justify());
            backend.setTypeface("comic");
            QCOMPARE(backend.typeface(), QString("serif"));
            backend.setTypeface("sans");
            backend.setLineSpacing("relaxed");
            backend.setColumnWidth("wide");
            backend.setJustify(true);
            backend.save();
        }
        Backend again(state.path(), &picker);
        QCOMPARE(again.typeface(), QString("sans"));
        QCOMPARE(again.lineSpacing(), QString("relaxed"));
        QCOMPARE(again.columnWidth(), QString("wide"));
        QVERIFY(again.justify());
    }

    void backendSetsTextInAnInstalledFont() {
        QTemporaryDir state;
        FakePicker picker;
        QString family;
        {
            Backend backend(state.path(), &picker);
            QCOMPARE(backend.typefaceFamily(), QString("Noto Serif"));
            const QStringList families = backend.fontFamilies();
            if (families.isEmpty())
                QSKIP("no fonts installed");
            family = families.last();
            backend.setTypeface(family);
            QCOMPARE(backend.typeface(), family);
            QCOMPARE(backend.typefaceFamily(), family);
            backend.setTypeface("No Such Font");
            QCOMPARE(backend.typeface(), family);
            backend.save();
        }
        Backend again(state.path(), &picker);
        QCOMPARE(again.typeface(), family);
    }

    void fontsOfEveryLivingScriptAreListed() {
        QTemporaryDir state;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        const QStringList all = QFontDatabase::families(), listed = backend.fontFamilies();
        int seen = 0;
        for (const char *family : {"Noto Sans Gujarati", "Noto Sans Gurmukhi", "Noto Sans Oriya", "Noto Sans Thaana",
                                   "Noto Sans Cherokee", "Noto Serif Ethiopic"})
            if (all.contains(family)) {
                ++seen;
                QVERIFY2(listed.contains(family), family);
            }
        for (const char *family : {"Material Symbols Outlined", "Noto Sans Symbols 2", "Noto Color Emoji"})
            QVERIFY2(!listed.contains(family), family);
        if (seen == 0)
            QSKIP("none of these fonts are installed");
    }

    void windowDropsAFontOnlyTried() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        if (backend.fontFamilies().size() < 3)
            QSKIP("too few fonts installed");
        QQmlApplicationEngine engine;
        auto *window = readerWindow(engine, translator, theme, backend);
        QVERIFY(window);
        QTRY_VERIFY(window->property("settled").toBool());
        backend.openFile(writeText(files.filePath("story.md"), "# Story\n\nWords.\n"));
        QTRY_VERIFY(backend.isOpen());
        QObject *settings = window->findChild<QObject *>("settings");
        QVERIFY(settings);
        const auto pick = [&] {
            QTest::keyClick(window, Qt::Key_S);
            QTest::keyClick(window, Qt::Key_Right);
            QTest::keyClick(window, Qt::Key_Right);
            return settings->property("picking").toBool();
        };
        // Again if need be: Qt passes over a click outside a panel that has only
        // just opened, for longer on a busy machine.
        const auto clickAway = [&](bool afterAnArrow) {
            for (int i = 0; i < 50 && settings->property("visible").toBool(); ++i) {
                if (afterAnArrow)
                    QTest::keyClick(window, Qt::Key_Up);
                QTest::mouseClick(window, Qt::LeftButton, {}, QPoint(window->width() / 2, 60));
                QTest::qWait(60);
            }
            return !settings->property("visible").toBool();
        };
        QVERIFY(pick());
        // Ctrl+F doesn't open the find bar behind the fonts.
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        QVERIFY(!window->property("finding").toBool());
        // A click on the page right after an arrow puts back the font before,
        // and that arrow's font doesn't come after it.
        QVERIFY(clickAway(true));
        QTest::qWait(200);
        QCOMPARE(backend.typeface(), QString("sans"));
        // The search has let go of the keys: the settings have them.
        QTest::keyClick(window, Qt::Key_S);
        QTRY_VERIFY(settings->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(settings->property("row").toInt(), 1);
        QTest::qWait(200);
        QCOMPARE(backend.typeface(), QString("sans"));
        QTest::keyClick(window, Qt::Key_S);
        QTRY_VERIFY(!settings->property("visible").toBool());

        // The first match is tried as it's typed, and gone when it's cleared.
        QTest::keyClick(window, Qt::Key_S);
        QTest::keyClick(window, Qt::Key_Right);
        QVERIFY(settings->property("picking").toBool());
        const QString name = backend.fontFamilies().constFirst();
        for (const QChar letter : name)
            QTest::keyClick(window, letter.toLatin1());
        const QString first = settings->property("found").toStringList().value(0);
        QTRY_COMPARE(backend.typeface(), first);
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Backspace);
        QTRY_COMPARE(backend.typeface(), QString("sans"));
        for (const QChar letter : name)
            QTest::keyClick(window, letter.toLatin1());
        QTRY_COMPARE(backend.typeface(), first);
        QVERIFY(clickAway(false));
        QCOMPARE(backend.typeface(), QString("sans"));

        // Nor does closing the window keep one.
        QVERIFY(pick());
        const bool atEnd = backend.fontFamilies().indexOf("Noto Sans") == backend.fontFamilies().size() - 1;
        QTest::keyClick(window, atEnd ? Qt::Key_Up : Qt::Key_Down);
        QTRY_VERIFY(backend.typeface() != "sans");
        window->close();
        QCOMPARE(backend.typeface(), QString("sans"));
    }

    void backendRemembersTheTypesHidden() {
        QTemporaryDir state;
        FakePicker picker;
        {
            Backend backend(state.path(), &picker);
            QCOMPARE(backend.libraryHidden(), QStringList());
            // Only the types there are, each once, in their own order.
            backend.setLibraryHidden({"videos", "documents", "comics", "comics"});
            QCOMPARE(backend.libraryHidden(), QStringList({"comics", "documents"}));
            backend.setLibraryFilter("reading");
            backend.save();
        }
        {
            // Kept beside the filter, each its own.
            Backend again(state.path(), &picker);
            QCOMPARE(again.libraryHidden(), QStringList({"comics", "documents"}));
            QCOMPARE(again.libraryFilter(), QString("reading"));
        }
        // A type the state file shouldn't hold is passed over.
        QFile file(state.filePath("library.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject saved = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        saved.insert("libraryHidden", QJsonArray{"videos", "books"});
        QVERIFY(write(state.filePath("library.json"), QJsonDocument(saved).toJson()));
        Backend later(state.path(), &picker);
        QCOMPARE(later.libraryHidden(), QStringList({"books"}));
        QCOMPARE(later.libraryFilter(), QString("reading"));
    }

    void backendAsksForAPassword() {
        QTemporaryDir state, files;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        QSignalSpy asked(&backend, &Backend::passwordChanged);
        backend.openFile(lockPdf(writePdf(files.path(), 2), "sesame"));
        QTRY_COMPARE(backend.passwordFor(), QString("locked.pdf"));
        QVERIFY(!backend.passwordWrong());
        QVERIFY(backend.error().isEmpty());
        backend.unlock("wrong");
        QTRY_VERIFY(backend.passwordWrong());
        QVERIFY(!backend.isOpen());
        backend.unlock("sesame");
        QTRY_VERIFY(backend.isOpen());
        QVERIFY(backend.passwordFor().isEmpty());
        QCOMPARE(backend.sectionCount(), 2);
    }

    void ownerProtectedPdfsKeepTheirDetailsWithoutACover() {
        QTemporaryDir state, files, books;
        FakePicker picker;
        const QString path = books.filePath("draft.pdf");
        QVERIFY(QFile::rename(lockPdf(writePdf(files.path(), 3), ""), path));
        {
            Backend backend(state.path(), &picker);
            backend.setFolders({books.path()});
            QTRY_COMPARE(backend.library().size(), 1);
            QTRY_COMPARE(backend.library().first().toMap().value("title").toString(), QString("Paper"));
            const auto entry = backend.library().first().toMap();
            QCOMPARE(entry.value("author").toString(), QString("Ada Writer"));
            QCOMPARE(entry.value("length").toLongLong(), 3 * 250);
            QVERIFY(!entry.value("started").toBool());
            QVERIFY(entry.value("cover").toString().isEmpty());
            backend.save();
        }
        QFile saved(state.filePath("library.json"));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        const auto entry = QJsonDocument::fromJson(saved.readAll()).object().value("books").toArray().first().toObject();
        QCOMPARE(entry.value("sections").toInt(), 3);
        Backend again(state.path(), &picker);
        QCOMPARE(again.library().first().toMap().value("title").toString(), QString("Paper"));
        QVERIFY(QDir(state.filePath("covers")).entryList(QDir::Files).isEmpty());
        // The same path can later hold an ordinary PDF with a cover.
        QVERIFY(QFile::remove(path));
        QVERIFY(QFile::rename(writePdf(files.path(), 2), path));
        again.setFolders({books.path()});
        QTRY_VERIFY(!again.library().first().toMap().value("cover").toString().isEmpty());
    }

    void lockedPdfsLeaveNoCoverBehind() {
        QTemporaryDir state, files;
        FakePicker picker;
        const QString locked = lockPdf(writePdf(files.path(), 2), "sesame");
        QVERIFY(!locked.isEmpty());
        {
            Backend backend(state.path(), &picker);
            backend.openFile(locked, "sesame");
            QTRY_VERIFY(backend.isOpen());
            backend.close();
        }
        // An earlier version could have left the first page here. Even the
        // first listing, before the background check, mustn't show it.
        const QFileInfo info(locked);
        const QByteArray key = locked.toUtf8() + '|' + QByteArray::number(info.size()) + '|'
                               + QByteArray::number(info.lastModified().toMSecsSinceEpoch());
        const QString legacy = state.filePath("covers/") + QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex() + ".jpg";
        QVERIFY(QDir(state.path()).mkpath("covers"));
        QVERIFY(!QFileInfo::exists(legacy));
        QVERIFY(write(legacy, png(20, 30)));
        Backend again(state.path(), &picker);
        QCOMPARE(again.library().size(), 1);
        QVERIFY(again.library().first().toMap().value("cover").toString().isEmpty());
        QTRY_VERIFY(!QFileInfo::exists(legacy));
        again.openFile(locked, "sesame");
        QTRY_VERIFY(again.isOpen());
        QVERIFY(again.library().first().toMap().value("cover").toString().isEmpty());
        QVERIFY(QDir(state.filePath("covers")).entryList(QDir::Files).isEmpty());
    }

    // Two volumes of a series make a set; opening one keeps it in the set.
    void backendKeepsASeriesThroughOpening() {
        QTemporaryDir state, files;
        auto volume = [&](const QString &name, int place) {
            const QByteArray opf = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
                "<dc:title>" + name.toUtf8() + "</dc:title>"
                "<meta id=\"c1\" property=\"belongs-to-collection\">Oz</meta>"
                "<meta property=\"collection-type\" refines=\"#c1\">series</meta>"
                "<meta property=\"group-position\" refines=\"#c1\">" + QByteArray::number(place) + "</meta>"
                "</metadata><manifest><item id=\"one\" href=\"one.xhtml\" media-type=\"application/xhtml+xml\"/></manifest>"
                "<spine><itemref idref=\"one\"/></spine></package>";
            const QByteArray container = "<?xml version=\"1.0\"?><container version=\"1.0\" "
                "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles>"
                "<rootfile full-path=\"content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>";
            const QByteArray chapter = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>One</title></head><body><p>Words.</p></body></html>";
            const QString path = files.path() + "/" + name + ".epub";
            return writeZip(path, {{"mimetype", "application/epub+zip"}, {"META-INF/container.xml", container},
                                   {"content.opf", opf}, {"one.xhtml", chapter}}) ? path : QString();
        };
        const QString first = volume("Wizard", 1), second = volume("Land", 2);
        FakePicker picker;
        Backend backend(state.path(), &picker);
        backend.openFile(first);
        QTRY_VERIFY(backend.isOpen());
        backend.openFile(second);
        QTRY_COMPARE(backend.title(), QString("Land"));
        auto series = [&](const QString &title) {
            for (const QVariant &book : backend.library())
                if (book.toMap().value("title") == title)
                    return std::make_pair(book.toMap().value("series").toString(), book.toMap().value("seriesIndex").toDouble());
            return std::make_pair(QString(), 0.0);
        };
        QCOMPARE(series("Wizard"), std::make_pair(QString("Oz"), 1.0));
        QCOMPARE(series("Land"), std::make_pair(QString("Oz"), 2.0));
    }

    void backendSearchesAndFollowsLinks() {
        QTemporaryDir state, files;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        backend.openFile(writeEpub(files.path()));
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.section(), 0);

        backend.find("  the   END ");
        QVERIFY(backend.searching());
        QTRY_VERIFY(!backend.searching());
        QCOMPARE(backend.query(), QString("the END"));
        QCOMPARE(backend.hitCount(), 1);
        QCOMPARE(backend.hitIndex(), 0);
        QCOMPARE(backend.section(), 2);
        QCOMPARE(backend.hitOccurrence(), 0);
        backend.clearSearch();
        QCOMPARE(backend.hitCount(), 0);

        backend.goTo(1);
        QCOMPARE(backend.target(), -1);
        QVERIFY(backend.followLink("omaread:2#later"));
        QCOMPARE(backend.section(), 2);
        QCOMPARE(backend.target(), int(QString("Two\nBefore.\n").size()));
        QVERIFY(!backend.followLink("https://example.com/"));
        backend.goToEntry(0);
        QCOMPARE(backend.section(), 1);
        QCOMPARE(backend.target(), -1);

        // A PDF's matches are areas on its pages, two at a time in a spread.
        backend.openFile(writePdf(files.path(), 4));
        QTRY_VERIFY(backend.paged());
        backend.setSpread(true);
        backend.find("3");
        QTRY_COMPARE(backend.hitCount(), 1);
        QCOMPARE(backend.section(), 2);
        QCOMPARE(backend.pageHits().size(), 1);
        QVERIFY(backend.pageHits().first().toMap().value("current").toBool());
        QCOMPARE(backend.progress(), 1.0);
        QVERIFY(backend.copyPageText(2, 0, 0, 1, 0.5));
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("3"));
        QVERIFY(!backend.copyPageText(2, 0, 0.6, 1, 0.4));
    }

    void backendReportsWhatWentWrong() {
        QTemporaryDir state, files;
        FakePicker picker;
        Backend backend(state.path(), &picker);
        backend.openFile(files.filePath("gone.epub"));
        QTRY_VERIFY(!backend.loading());
        QCOMPARE(backend.error(), QString("gone.epub isn't there any more."));
        QVERIFY(!backend.isOpen());
        backend.openFile(writeText(files.filePath("blob.bin"), QByteArray("\x01\x00\x02", 3)));
        QTRY_VERIFY(backend.error().contains("can't read blob.bin"));
        backend.dismissError();
        QVERIFY(backend.error().isEmpty());
        QVERIFY(backend.library().isEmpty());
        emit picker.failed("The portal is away.");
        QCOMPARE(backend.error(), QString("The portal is away."));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeFollowsTheDesktopTextSize() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        Theme theme(dir.path());
        QCOMPARE(theme.textSize(), 12);

        // The theme's own size, then the user's choice over it, live.
        QVERIFY(write(dir.path() + "/theme/shell.toml", "[font]\nbase-size = 13\n"));
        QTRY_COMPARE(theme.textSize(), 13);
        QVERIFY(write(dir.path() + "/shell.toml", "[bar]\nbase-size = 30\n\n[font]\nfamily = \"x\"\nbase-size = 16 # px\n"));
        QTRY_COMPARE(theme.textSize(), 16);
        QCOMPARE(Theme::readBaseSize(dir.path() + "/missing.toml"), 0);
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void everyCatalogIsCompiledIn() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files))
            QVERIFY2(QFile::exists(":/i18n/" + file.fileName()), qPrintable(file.fileName() + " is not in resources.qrc"));
    }

    void commandsReadBooksWithoutADisplay() {
        QTemporaryDir dir;
        const QString epub = writeEpub(dir.path());

        Run run = omaread({"--version"});
        QCOMPARE(run.code, 0);
        QVERIFY(run.out.startsWith("omaread "));
        run = omaread({});
        QCOMPARE(run.code, 0);
        QVERIFY(run.out.contains("info <file>"));

        run = omaread({"info", epub, "--json"});
        QCOMPARE(run.code, 0);
        const QJsonObject info = QJsonDocument::fromJson(run.out).object();
        QCOMPARE(info.value("title").toString(), QString("A Small & Quiet Book"));
        QCOMPARE(info.value("format").toString(), QString("epub"));
        QCOMPARE(info.value("sections").toInt(), 3);
        QCOMPARE(info.value("contents").toArray().at(1).toObject().value("section").toInt(), 3);

        run = omaread({"text", epub, "--section", "3"});
        QCOMPARE(run.code, 0);
        QCOMPARE(QString::fromUtf8(run.out).trimmed(), QString("Two\nBefore.\nThe end."));

        run = omaread({"search", epub, "the", "end", "--json"});
        QCOMPARE(run.code, 0);
        QCOMPARE(QJsonDocument::fromJson(run.out).object().value("matches").toInt(), 1);

        // Errors go to stderr with a failing exit code.
        run = omaread({"text", epub, "--section", "9"});
        QCOMPARE(run.code, 1);
        QVERIFY(run.err.contains("from 1 to 3"));
        run = omaread({"info", dir.filePath("gone.pdf")});
        QCOMPARE(run.code, 1);
        QVERIFY(run.err.contains("Can't find"));
        const QString locked = lockPdf(writePdf(dir.path(), 1), "sesame");
        QCOMPARE(omaread({"info", locked}).code, 1);
        QCOMPARE(omaread({"text", locked, "--password", "sesame"}).out.trimmed(), QByteArray("1"));

        run = omaread({"skill"});
        QCOMPARE(run.code, 0);
        QVERIFY(run.out.startsWith("---\nname: omaread"));
    }

    void chaptersNamedByNumberAreCalledChapters() {
        QTemporaryDir dir, files;
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        backend.openFile(writeText(files.filePath("numbers.md"),
                                   "# I\n\nThe first.\n\n# II.\n\nThe second.\n\n# Coda\n\nThe end.\n\n# IV: The Fourth\n\nLast.\n"));
        QTRY_VERIFY(backend.isOpen());
        const QVariantList toc = backend.toc();
        QCOMPARE(toc.size(), 4);
        // Named as well as numbered: the footer gives the name alone, the
        // contents both.
        QCOMPARE(toc[3].toMap().value("title").toString(), QString("IV: The Fourth"));
        backend.goTo(toc[3].toMap().value("section").toInt());
        QTRY_COMPARE(backend.chapterLabel(), QString("The Fourth"));
        QCOMPARE(toc[0].toMap().value("title").toString(), QString("Chapter I"));
        QCOMPARE(toc[1].toMap().value("title").toString(), QString("Chapter II"));
        QCOMPARE(toc[2].toMap().value("title").toString(), QString("Coda"));
        // The footer names it the same way.
        backend.goTo(toc[1].toMap().value("section").toInt());
        QTRY_COMPARE(backend.chapterLabel(), QString("Chapter II"));
    }

    void aBookLoadedWhileHeldWaitsToBeTakenIn() {
        QTemporaryDir dir, files;
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        const QString path = writeText(files.filePath("held.md"), "# One\n\nWords.\n");
        // Held, it loads but isn't taken in: the window doesn't change.
        backend.holdOpening(true);
        backend.openFile(path);
        QVERIFY(backend.loading());
        QTest::qWait(300);
        QVERIFY(!backend.isOpen());
        // Let go, it is.
        backend.holdOpening(false);
        QVERIFY(backend.isOpen());
        QVERIFY(!backend.loading());
        // Let go before it has loaded, it is taken in as soon as it has.
        backend.close();
        backend.holdOpening(true);
        backend.openFile(path);
        backend.holdOpening(false);
        QTRY_VERIFY(backend.isOpen());
    }

    void contentsHeldWaitUntilLetGo() {
        QTemporaryDir dir, files;
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        // Held, the chapters' opening words are found but not told.
        backend.holdContents(true);
        QSignalSpy refreshed(&backend, &Backend::tocChanged);
        backend.openFile(writeText(files.filePath("held.md"),
                                   "# I\n\nIt was a dark and stormy night in the town.\n\n"
                                   "# II\n\nThe morning came grey and cold over the hills.\n"));
        QTRY_VERIFY(backend.isOpen());
        QTRY_VERIFY(backend.toc().first().toMap().value("opening").toString() != QString());
        QTest::qWait(100);
        const int told = refreshed.count();
        // Let go, they are told once.
        backend.holdContents(false);
        QCOMPARE(refreshed.count(), told + 1);
        backend.holdContents(false);
        QCOMPARE(refreshed.count(), told + 1);
    }

    void contentsShowWhatNumberedChaptersBegin() {
        // The heading again, and a short line, are passed over; a long first
        // line is cut at a word, without the mark it stopped on.
        QCOMPARE(Backend::openingWords("V\n\nThat same evening there was an animated discussion among the staff."),
                 QString("That same evening there was an animated…"));
        QCOMPARE(Backend::openingWords("Chapter III\nIt rained all day long."), QString("It rained all day long."));
        QCOMPARE(Backend::openingWords("XII\nOne, two, three, four, five, six, seven, eight, nine."),
                 QString("One, two, three, four, five, six, seven…"));
        QCOMPARE(Backend::openingWords(""), QString());
        // A part's heading, however long, isn't where its first chapter begins.
        QCOMPARE(Backend::openingWords("Book One: The History of a Family\nI\nHappy families are all alike in their way.",
                                       {"I", "Book One: The History of a Family"}),
                 QString("Happy families are all alike in their…"));

        QTemporaryDir dir, files;
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QSignalSpy refreshed(&backend, &Backend::tocChanged);
        backend.openFile(writeText(files.filePath("parts.md"),
                                   "# Prologue\n\nA word before.\n\n# Part One\n\n## I\n\nIt was a dark and stormy night in the town.\n\n"
                                   "## II\n\nThe morning came grey and cold over the hills.\n\n# Part Two\n\n"
                                   "## III\n\nNobody in the village spoke of it again.\n\n## IV: The Last\n\nAnd so it ended.\n"));
        QTRY_VERIFY(backend.isOpen());
        QVariantList toc = backend.toc();
        QCOMPARE(toc.size(), 7);
        // Each entry knows the part it is in, and a part how many chapters it holds.
        QCOMPARE(toc[2].toMap().value("parent").toInt(), 1);
        QCOMPARE(toc[1].toMap().value("parent").toInt(), -1);
        QCOMPARE(toc[1].toMap().value("chapters").toInt(), 2);
        QCOMPARE(toc[2].toMap().value("chapters").toInt(), 0);
        QCOMPARE(toc[2].toMap().value("number").toString(), QString("I"));
        QCOMPARE(toc[6].toMap().value("number").toString(), QString());
        // What a chapter named only by its number begins with arrives after
        // the book, with its text; a named one needs none.
        QTRY_COMPARE(backend.toc()[2].toMap().value("opening").toString(),
                     QString("It was a dark and stormy night in the…"));
        // Told twice: with the book, and with its chapters' words.
        QVERIFY(refreshed.count() >= 2);
        toc = backend.toc();
        QCOMPARE(toc[5].toMap().value("opening").toString(), QString("Nobody in the village spoke of it again."));
        QCOMPARE(toc[6].toMap().value("opening").toString(), QString());
        QCOMPARE(toc[2].toMap().value("title").toString(), QString("Chapter I"));
    }

    void windowFoldsThePartsNotBeingRead() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        backend.openFile(writeText(files.filePath("parts.md"),
                                   "# Prologue\n\nA word before.\n\n# Part One\n\n## I\n\nIt was a dark and stormy night in the town.\n\n"
                                   "## II\n\nThe morning came grey and cold over the hills.\n\n# Part Two\n\n"
                                   "## III\n\nNobody in the village spoke of it again.\n\n## IV: The Last\n\nAnd so it ended.\n"));
        QTRY_VERIFY(backend.isOpen());
        const int third = backend.toc()[5].toMap().value("section").toInt();
        backend.goToEntry(5);
        QTRY_COMPARE(backend.section(), third);

        // Open on the chapter being read, in the part it is in; the part
        // before is one line.
        auto *contents = window->findChild<QObject *>("contents");
        auto *chapters = window->findChild<QObject *>("chapters");
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(contents->property("opened").toBool());
        // Prologue, Part One folded, Part Two, III, IV.
        QCOMPARE(chapters->property("count").toInt(), 5);
        QCOMPARE(chapters->property("currentIndex").toInt(), 3);
        // Up to the folded part; Right opens it out, and Left folds it again.
        QTest::keyClick(window, Qt::Key_Up);
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(chapters->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_COMPARE(chapters->property("count").toInt(), 7);
        QCOMPARE(chapters->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_COMPARE(chapters->property("count").toInt(), 5);
        QCOMPARE(chapters->property("currentIndex").toInt(), 1);
        // Enter on a folded part opens it rather than going there.
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(chapters->property("count").toInt(), 7);
        QVERIFY(contents->property("visible").toBool());
        QCOMPARE(backend.section(), third);
        // On a chapter, Enter goes to it.
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!contents->property("visible").toBool());
        QCOMPARE(backend.section(), backend.toc()[2].toMap().value("section").toInt());
        // Opened again, it folds to where the reader now is.
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(contents->property("opened").toBool());
        QCOMPARE(chapters->property("count").toInt(), 5);
        QCOMPARE(chapters->property("currentIndex").toInt(), 2);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!contents->property("visible").toBool());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowKeepsItsPlaceUnfoldingAPart() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        // Forty parts of three chapters, read in the last: more lines than
        // the dialog holds.
        QString markdown;
        for (int part = 1; part <= 40; ++part) {
            markdown += QString("# Part %1\n\n").arg(part);
            for (int chapter = 1; chapter <= 3; ++chapter)
                markdown += QString("## Chapter %1.%2\n\nWords of the chapter.\n\n").arg(part).arg(chapter);
        }
        backend.openFile(writeText(files.filePath("long.md"), markdown.toUtf8()));
        QTRY_VERIFY(backend.isOpen());
        backend.goToEntry(backend.toc().size() - 1);
        QTRY_COMPARE(backend.tocIndex(), int(backend.toc().size()) - 1);

        auto *contents = window->findChild<QObject *>("contents");
        auto *chapters = qobject_cast<QQuickItem *>(window->findChild<QObject *>("chapters"));
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(contents->property("opened").toBool());
        QCOMPARE(chapters->property("count").toInt(), 43);
        QTRY_VERIFY(chapters->property("contentY").toDouble() > 0);
        const auto current = [&] { return qobject_cast<QQuickItem *>(chapters->property("currentItem").value<QObject *>()); };
        const auto onScreen = [&](QQuickItem *row) {
            const double top = row->y() - chapters->property("contentY").toDouble();
            return top >= -0.5 && top + row->height() <= chapters->height() + 0.5;
        };
        // Up to a part well down the list; Right opens it where it stands,
        // its chapters below it.
        for (int i = 0; i < 8; ++i)
            QTest::keyClick(window, Qt::Key_Up);
        const int part = chapters->property("currentIndex").toInt();
        QVERIFY(onScreen(current()));
        const double at = current()->y() - chapters->property("contentY").toDouble();
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_COMPARE(chapters->property("count").toInt(), 46);
        QCOMPARE(chapters->property("currentIndex").toInt(), part);
        QTRY_COMPARE(current()->y() - chapters->property("contentY").toDouble(), at);
        // Left folds it again in place.
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_COMPARE(chapters->property("count").toInt(), 43);
        QTRY_COMPARE(current()->y() - chapters->property("contentY").toDouble(), at);
        // A click on a folded part opens it out in place too.
        QTest::keyClick(window, Qt::Key_Up);
        QQuickItem *row = current();
        QVERIFY(onScreen(row));
        const double clickedAt = row->y() - chapters->property("contentY").toDouble();
        QTest::mouseClick(window, Qt::LeftButton, {}, row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint());
        QTRY_COMPARE(chapters->property("count").toInt(), 46);
        QVERIFY(contents->property("visible").toBool());
        QTRY_COMPARE(current()->y() - chapters->property("contentY").toDouble(), clickedAt);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!contents->property("visible").toBool());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowFadesToANewTheme() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "background = '#1a1b26'\nforeground = '#a9b1d6'\n"
                                                       "lighter_background = '#24283b'\nselection = '#292e42'\naccent = '#7aa2f7'\n"));
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        ThemeFade::install(engine, window, &theme);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *fade = item(window->contentItem(), "themeFade");
        QVERIFY(fade);
        QVERIFY(!fade->isVisible());

        // The reading settings and search results use different surfaces
        // from the page. Their small text must follow a live theme change.
        const auto legible = [&] {
            const auto contrast = [&](const char *ink, QVariant paper) {
                QVariant ratio;
                QMetaObject::invokeMethod(window, "contrast", Q_RETURN_ARG(QVariant, ratio),
                                          Q_ARG(QVariant, window->property(ink)), Q_ARG(QVariant, paper));
                return ratio.toDouble() >= 4.5;
            };
            return contrast("panelMuted", window->property("panel"))
                && contrast("panelAccent", window->property("panel"))
                && contrast("selectedAccent", theme.colors().value("selection"))
                && contrast("accentInk", theme.background());
        };
        QVERIFY(legible());

        // The old colors are pictured as the new arrive, and fade away.
        QVERIFY(write(dir.path() + "/theme/colors.toml", "background = '#faf4ed'\nforeground = '#575279'\n"
                                                       "lighter_background = '#f2e9e1'\nselection = '#dfdad9'\naccent = '#56949f'\n"));
        QTRY_VERIFY(theme.light());
        QVERIFY(window->property("themeSnapshot").toString().startsWith("image://themefade/"));
        QVERIFY(fade->isVisible());
        QVERIFY(fade->opacity() > 0.5);
        QCOMPARE(fade->property("status").toInt(), 1);    // Image.Ready
        QTRY_VERIFY(fade->opacity() > 0 && fade->opacity() < 0.9);
        QTRY_VERIFY(!fade->isVisible());
        QVERIFY(legible());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowSplitsPagesAgainAsTheTextShrinks() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        QString markdown = "# Story\n\n";
        for (int i = 0; i < 120; ++i)
            markdown += QString("Paragraph %1. ").arg(i) + QString("It was a long walk home and the lamps were lit. ").repeated(6) + "\n\n";
        backend.setLineSpacing("relaxed");
        backend.setColumnWidth("narrow");
        backend.openFile(writeText(files.filePath("story.md"), markdown.toUtf8()));
        QTRY_VERIFY(backend.isOpen());
        auto *prose = item(window->contentItem(), "prose");
        auto *view = item(window->contentItem(), "view");
        QVERIFY(prose && view);
        auto *document = prose->property("textDocument").value<QQuickTextDocument *>();
        const auto tops = [&] {
            QVariant pages = window->property("pageTops");
            if (pages.canConvert<QJSValue>())
                pages = pages.value<QJSValue>().toVariant();
            return pages.toList();
        };
        // The pages are those the chapter splits into as it's set now, and
        // the page shown is one of them.
        const auto split = [&] {
            const QVariantList now = tops();
            return now.size() > 1 && now == backend.pageStarts(document, view->height())
                && now.contains(view->property("contentY"));
        };
        QTRY_VERIFY(split());
        backend.setPosition(0.5);
        QMetaObject::invokeMethod(window, "restore");
        QTRY_VERIFY(view->property("contentY").toDouble() > 1000);

        // Each of these sets the text shorter, on fewer pages.
        const auto shrinks = [&](const std::function<void()> &change) {
            const auto pages = tops().size();
            const double height = prose->height();
            change();
            QTRY_VERIFY(prose->height() < height);
            QTRY_VERIFY(split());
            QVERIFY(tops().size() < pages);
            // Still about halfway.
            QVERIFY(qAbs(backend.position() - 0.5) < 0.1);
        };
        shrinks([&] { backend.setLineSpacing("compact"); });
        shrinks([&] { backend.setColumnWidth("wide"); });
        shrinks([&] {
            QTest::keyClick(window, Qt::Key_Minus);
            QTest::keyClick(window, Qt::Key_Minus);
        });
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowSetsTheTextFromTheSettings() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        backend.openFile(writeText(files.filePath("story.md"),
                                   "# Story\n\nA first paragraph, long enough to run over more than one line of the column.\n"));
        QTRY_VERIFY(backend.isOpen());
        auto *prose = item(window->contentItem(), "prose");
        QVERIFY(prose);
        auto *document = prose->property("textDocument").value<QQuickTextDocument *>()->textDocument();
        const auto paragraph = [&] { return document->lastBlock().blockFormat(); };
        QTRY_COMPARE(paragraph().alignment() & Qt::AlignHorizontal_Mask, Qt::AlignLeading);
        const double lineHeight = paragraph().lineHeight();
        const double width = prose->width();

        // S opens the settings, and the key right after it already goes to them.
        QTest::keyClick(window, Qt::Key_S);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(backend.typeface(), QString("sans"));
        QCOMPARE(backend.section(), 0);
        // Past sans are the fonts installed: an arrow tries one on the page,
        // Escape puts back the one before, and Enter keeps it.
        const QStringList families = backend.fontFamilies();
        if (families.size() > 2) {
            QObject *fonts = window->findChild<QObject *>("settings");
            QTest::keyClick(window, Qt::Key_Right);
            QVERIFY(fonts->property("picking").toBool());
            QCOMPARE(backend.typeface(), QString("sans"));
            const bool atEnd = families.indexOf("Noto Sans") == families.size() - 1;
            QTest::keyClick(window, atEnd ? Qt::Key_Up : Qt::Key_Down);
            QTRY_VERIFY(backend.typeface() != "sans");
            const QString tried = backend.typeface();
            QCOMPARE(prose->property("font").value<QFont>().family(), tried);
            QTest::keyClick(window, Qt::Key_Escape);
            QVERIFY(!fonts->property("picking").toBool());
            QVERIFY(fonts->property("visible").toBool());
            QCOMPARE(backend.typeface(), QString("sans"));
            // Typing narrows the list; S is a letter there.
            QTest::keyClick(window, Qt::Key_Right);
            for (const QChar letter : tried)
                QTest::keyClick(window, letter.toLatin1());
            QVERIFY(fonts->property("visible").toBool());
            const QString first = fonts->property("found").toStringList().value(0);
            QVERIFY(first.contains(tried));
            QTest::keyClick(window, Qt::Key_Return);
            QCOMPARE(backend.typeface(), first);
            QVERIFY(!fonts->property("picking").toBool());
            QTest::keyClick(window, Qt::Key_Left);
            QCOMPARE(backend.typeface(), QString("sans"));
        }
        // Line spacing, the column, and justified lines, each two rows on.
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(backend.lineSpacing(), QString("relaxed"));
        QTRY_VERIFY(paragraph().lineHeight() > lineHeight);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(backend.columnWidth(), QString("wide"));
        QTRY_VERIFY(prose->width() > width);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Right);
        QVERIFY(backend.justify());
        QTRY_COMPARE(paragraph().alignment() & Qt::AlignHorizontal_Mask, Qt::AlignJustify);
        // The heading isn't justified, and S closes the settings again.
        QCOMPARE(document->firstBlock().blockFormat().alignment() & Qt::AlignHorizontal_Mask, Qt::AlignLeft);
        QObject *panel = window->findChild<QObject *>("settings");
        QVERIFY(panel && panel->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_S);
        QTRY_VERIFY(!panel->property("visible").toBool());
        QTRY_VERIFY(!window->property("busy").toBool());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void epubKeepsItsNotes() {
        QTemporaryDir dir;
        Book::Error error;
        const auto book = Book::load(writeNotedEpub(dir.path()), 1, &error);
        QVERIFY(book);
        QCOMPARE(book->sectionCount(), 2);
        // The note, styled like the text, without its link back.
        const QString note = book->notes.value("1#note-1");
        QVERIFY(note.contains("The emancipation of 1861 is <i>meant</i>."));
        QVERIFY(!note.contains("back"));
        // The reference to it is a link to that place, its number raised.
        QVERIFY(book->sections[0].contains(
            "<a href=\"omaread:1#note-1\" id=\"noteref-1\" style=\"text-decoration: none; vertical-align: super\">1</a>"));
    }

    void windowJumpsToAChaptersStart() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        QString markdown;
        for (const QString chapter : {"One", "Two"}) {
            markdown += "## " + chapter + "\n";
            for (int i = 0; i < 300; ++i)
                markdown += QString("Line %1 of chapter %2.\n\n").arg(i).arg(chapter);
        }
        backend.openFile(writeText(files.filePath("two.md"), markdown.toUtf8()));
        QTRY_VERIFY(backend.isOpen());
        auto *view = item(window->contentItem(), "view");
        // Halfway down the first chapter, the next one opens at its start.
        backend.setPosition(0.5);
        QMetaObject::invokeMethod(window, "restore");
        QTRY_VERIFY(view->property("contentY").toDouble() > 1000);
        QTest::keyClick(window, Qt::Key_BracketRight);
        QCOMPARE(backend.section(), 1);
        QTest::qWait(300);
        QCOMPARE(backend.position(), 0.0);
        QCOMPARE(view->property("contentY").toDouble(), 0.0);

        // A jump leaves a place to come back to: halfway down the first chapter,
        // End goes to the last, Backspace returns, and Shift+Backspace goes on.
        QVERIFY(!backend.canGoBack());
        QTest::keyClick(window, Qt::Key_Home);
        QCOMPARE(backend.section(), 0);
        backend.setPosition(0.5);
        QMetaObject::invokeMethod(window, "restore");
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(backend.section(), 1);
        QVERIFY(backend.canGoBack());
        QTest::keyClick(window, Qt::Key_Backspace);
        QCOMPARE(backend.section(), 0);
        QCOMPARE(backend.position(), 0.5);
        QTRY_VERIFY(view->property("contentY").toDouble() > 1000);
        QVERIFY(backend.canGoForward());
        QTest::keyClick(window, Qt::Key_Backspace, Qt::ShiftModifier);
        QCOMPARE(backend.section(), 1);
        // The contents' jumps can be gone back from too.
        backend.goToEntry(0);
        QCOMPARE(backend.section(), 0);
        QVERIFY(backend.goBack());
        QCOMPARE(backend.section(), 1);
        // B marks the page, its corner shows it, and the notebook, Ctrl+N's
        // dialog, lists it: Enter goes there and puts the dialog away.
        QTest::keyClick(window, Qt::Key_B);
        QCOMPARE(backend.bookmarks().size(), 1);
        QTRY_VERIFY(window->property("bookmarkHere").toBool());
        QTest::keyClick(window, Qt::Key_Home);
        QVERIFY(!window->property("bookmarkHere").toBool());
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QObject *notebook = window->findChild<QObject *>("notebook");
        QTRY_VERIFY(notebook->property("opened").toBool());
        // While it's open the page keys wait, as for the contents.
        const double scale = backend.textScale();
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(backend.textScale(), scale);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.section(), 1);
        QTRY_VERIFY(!notebook->property("visible").toBool());
        QTRY_VERIFY(window->property("bookmarkHere").toBool());
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(notebook->property("opened").toBool());
        // Tab steps through what it lists: highlights alone leave the
        // bookmark out, bookmarks alone bring it back.
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(notebook->property("filter").toString(), QString("highlights"));
        QCOMPARE(notebook->property("marks").toList().size(), 0);
        QTest::keyClick(window, Qt::Key_Tab);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(notebook->property("filter").toString(), QString("bookmarks"));
        QCOMPARE(notebook->property("marks").toList().size(), 1);
        // Ctrl+N puts it away again, and so does Escape.
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(!notebook->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(notebook->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!notebook->property("visible").toBool());
        QVERIFY(backend.isOpen());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowCountsPagesAsSpaceTurnsThem() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        // Paragraphs of different lengths, so pages break inside them.
        QString markdown = "## One\n";
        for (int i = 0; i < 120; ++i)
            markdown += QString("Paragraph %1. ").arg(i) + QString("Words run on here. ").repeated(1 + i % 7) + "\n\n";
        markdown += "## Two\nThe end.\n";
        backend.openFile(writeText(files.filePath("pages.md"), markdown.toUtf8()));
        QTRY_VERIFY(backend.isOpen());
        // Counted for the layout the window settled on, not one on the way there.
        QTRY_VERIFY(backend.pageCount() > 5 && !backend.countingPages());
        auto *view = item(window->contentItem(), "view");
        // Every Space is one page on, and the chapter's last screen its last page.
        int page = backend.pageAt(0, view->property("contentY").toDouble());
        QCOMPARE(page, 1);
        while (backend.section() == 0) {
            const double before = view->property("contentY").toDouble();
            QTest::keyClick(window, Qt::Key_Space);
            if (backend.section() != 0)
                break;
            QTRY_VERIFY(view->property("contentY").toDouble() > before);
            QCOMPARE(backend.pageAt(0, view->property("contentY").toDouble()), ++page);
        }
        QCOMPARE(page, backend.pageCount() - 1);
        QCOMPARE(backend.pageAt(1, 0), backend.pageCount());
        // The last chapter fits on one screen. There's no scrolling to
        // signal that the reader reached the end.
        QTRY_COMPARE(backend.progress(), 1.0);
        QVERIFY(backend.library().first().toMap().value("finished").toBool());

        // The pages are a book's: the window splits the chapter as the count
        // does, every turn lands on a page's start, which shows its first line
        // a margin below the top, and nothing scrolls between them.
        backend.goTo(0, 0);
        QTRY_COMPARE(view->property("contentY").toDouble(), 0.0);
        QTRY_COMPARE(window->property("pageTops").toList().size(), backend.pageCount() - 1);
        const QVariantList tops = window->property("pageTops").toList();
        auto *prose = item(window->contentItem(), "prose");
        for (int i = 1; i < 4; ++i) {
            QTest::keyClick(window, Qt::Key_Space);
            QTRY_COMPARE(view->property("contentY").toDouble(), tops[i].toDouble());
            // The page's first line is one margin, the prose's own offset, below the top.
            QCOMPARE(prose->y() + tops[i].toDouble() - view->property("contentY").toDouble(), prose->y());
        }
        // The arrow keys and the mouse wheel turn pages too, a notch a page.
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(view->property("contentY").toDouble(), tops[4].toDouble());
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_COMPARE(view->property("contentY").toDouble(), tops[3].toDouble());
        const QPointF middle(window->width() / 2.0, window->height() / 2.0);
        QWheelEvent wheel(middle, window->mapToGlobal(middle), QPoint(), QPoint(0, -120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &wheel);
        QTRY_COMPARE(view->property("contentY").toDouble(), tops[4].toDouble());
        QWheelEvent back(middle, window->mapToGlobal(middle), QPoint(), QPoint(0, 120), Qt::NoButton,
                         Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &back);
        QTRY_COMPARE(view->property("contentY").toDouble(), tops[3].toDouble());
        // So do a mouse's notch and a touchpad's swipe from a device Qt calls a
        // touchpad, as on Wayland: a swipe a page, however long.
        sendScroll(window, middle, -15, -120, Qt::NoScrollPhase);
        QTRY_COMPARE(view->property("contentY").toDouble(), tops[4].toDouble());
        swipe(window, middle, 30, 3);
        QTRY_COMPARE(view->property("contentY").toDouble(), tops[3].toDouble());
        QTest::qWait(300);
        QCOMPARE(view->property("contentY").toDouble(), tops[3].toDouble());
        // Back from a chapter's first page is the last page of the one before.
        QTest::keyClick(window, Qt::Key_End);
        QTRY_COMPARE(backend.section(), 1);
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_COMPARE(backend.section(), 0);
        QTRY_COMPARE(view->property("contentY").toDouble(), tops.last().toDouble());

        // A search turns to the page its match is on, even when the match is in
        // the page's first lines, and the page stays when Escape puts the bar away.
        QString marked = "## One\n";
        for (int i = 0; i < 120; ++i)
            marked += QString("Mark%1 begins it. ").arg(i, 3, 10, QChar('0')) + QString("Words run on here. ").repeated(1 + i % 7) + "\n\n";
        backend.openFile(writeText(files.filePath("marked.md"), marked.toUtf8()));
        QTRY_COMPARE(backend.title(), QString("Marked"));
        QTRY_VERIFY(backend.pageCount() > 5 && !backend.countingPages());
        QTRY_COMPARE(window->property("pageTops").toList().size(), backend.pageCount());
        const QVariantList markedTops = window->property("pageTops").toList();
        const double third = markedTops[3].toDouble();
        int from = 0;
        QMetaObject::invokeMethod(prose, "positionAt", Q_RETURN_ARG(int, from), Q_ARG(qreal, 1.0), Q_ARG(qreal, third + 1));
        QString words;
        QMetaObject::invokeMethod(prose, "getText", Q_RETURN_ARG(QString, words), Q_ARG(int, 0), Q_ARG(int, prose->property("length").toInt()));
        const int markAt = words.indexOf("Mark", from);
        QVERIFY(markAt >= 0);
        QRectF line;
        QMetaObject::invokeMethod(prose, "positionToRectangle", Q_RETURN_ARG(QRectF, line), Q_ARG(int, markAt));
        QVERIFY(line.y() >= third && line.y() < third + view->height() / 3);
        auto *finder = item(window->contentItem(), "findField");
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(finder->hasActiveFocus());
        // The bar says nothing beside the words until they have been searched for.
        auto *findStatus = item(window->contentItem(), "findStatus");
        QCOMPARE(findStatus->property("text").toString(), QString());
        typeInto(window, words.mid(markAt, 7).toLower());
        QCOMPARE(findStatus->property("text").toString(), QString());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.hitCount(), 1);
        QTRY_COMPARE(findStatus->property("text").toString(), QString("1 of 1"));
        // With the bar open the pages are shorter: the match is on the one shown.
        QTRY_VERIFY(view->property("contentY").toDouble() <= line.y()
                    && line.y() < view->property("contentY").toDouble() + view->height());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("reading").toBool());
        QTRY_COMPARE(view->property("contentY").toDouble(), third);
        QTest::qWait(100);
        QCOMPARE(view->property("contentY").toDouble(), third);
        // Read on from the match, the bar opened and put away again leaves the
        // reader's page alone: the match kept isn't gone back to.
        QTest::keyClick(window, Qt::Key_Space);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(view->property("contentY").toDouble(), markedTops[5].toDouble());
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(finder->hasActiveFocus());
        QTest::qWait(100);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("reading").toBool() && !finder->hasActiveFocus());
        QTRY_COMPARE(view->property("contentY").toDouble(), markedTops[5].toDouble());
        QTest::qWait(100);
        QCOMPARE(view->property("contentY").toDouble(), markedTops[5].toDouble());
        QCOMPARE(backend.hitCount(), 1);

        // Half a pixel of trailing space can put the last page's start
        // just short of the maximum scroll offset. No extra turn is needed.
        view->setProperty("contentHeight", markedTops.last().toDouble() + view->height() + 0.5);
        QCoreApplication::processEvents();
        view->setProperty("contentY", markedTops[markedTops.size() - 2]);
        QVERIFY(!backend.library().first().toMap().value("finished").toBool());
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(view->property("contentY").toDouble(), markedTops.last().toDouble());
        QCOMPARE(backend.progress(), 1.0);
        backend.close();
        QVERIFY(backend.library().first().toMap().value("finished").toBool());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void wordsGoFromOnePageToTwo() {
        // Set anew at two pages, every word on view goes from the very place it
        // had to the one it has, once, and words that were on no page come from
        // beyond its edge.
        QTextDocument document;
        document.setDocumentMargin(0);
        QString text;
        for (int i = 0; i < 400; ++i)
            text += QString("word%1%2").arg(i).arg(i % 23 == 22 ? "\n" : " ");
        document.setPlainText(text);
        const double height = 400;
        const auto topOf = [&](int character) {
            const QTextBlock block = document.findBlock(character);
            const QTextLine line = block.layout()->lineForTextPosition(character - block.position());
            const QRectF box = document.documentLayout()->blockBoundingRect(block);
            return QPointF(box.left() + line.cursorToX(character - block.position()), box.top() + line.y());
        };
        document.setTextWidth(500);
        const auto tops = Layout::split(document, height).tops;
        QVERIFY(tops.size() > 2);
        const QList<TextFlow::Page> one{{QPointF(150, 40), 0, tops[1] - 1}};
        const auto before = TextFlow::linesOf(document, one, height);
        QHash<int, QPointF> was;
        for (const auto &line : before)
            for (int word : line.words)
                was[word] = topOf(word);

        // As it is, nothing moves.
        for (const auto &run : TextFlow::runsBetween(before, before, height)) {
            QCOMPARE(run.from, run.to);
            QCOMPARE(run.across, 0.0);
        }

        document.setTextWidth(330);
        const auto narrow = Layout::split(document, height).tops;
        QVERIFY(narrow.size() > 3);
        const QList<TextFlow::Page> two{{QPointF(30, 40), 0, narrow[1] - 1}, {QPointF(440, 40), narrow[1], narrow[2] - 1}};
        const auto after = TextFlow::linesOf(document, two, height);
        const auto runs = TextFlow::runsBetween(before, after, height);
        int end = -1, came = 0, together = 0;
        for (const auto &run : runs) {
            QVERIFY(run.start >= end && run.end > run.start);
            end = run.end;
            QVERIFY(run.left || run.arrives);
            // At its own size all the way.
            QVERIFY(std::abs(run.from.width() - run.to.width()) < 1);
            QCOMPARE(run.from.height(), run.to.height());
            QVERIFY(run.across >= 0 && run.across <= 1);
            const QPointF at = topOf(run.start);
            const bool second = at.y() >= two[1].from - 0.5;
            if (run.arrives)
                QVERIFY((run.to.topLeft() - (second ? QPointF(440 + at.x(), 40 + at.y() - two[1].from) : QPointF(30, 40) + at)).manhattanLength() < 0.01);
            if (run.left) {
                QVERIFY((run.from.topLeft() - (QPointF(150, 40) + was[run.start])).manhattanLength() < 0.01);
            } else {
                ++came;
                QVERIFY(run.from.top() >= height - 1);
            }
            together += document.toPlainText().mid(run.start, run.end - run.start).trimmed().count(' ') > 0;
        }
        QVERIFY(came > 0 && together > 0);
        // Every word on a page, before or after, is in one of them.
        for (const auto *lines : {&before, &after})
            for (const auto &line : *lines)
                for (int word : line.shown ? line.words : QList<int>())
                    QCOMPARE(std::count_if(runs.begin(), runs.end(), [&](const auto &run) { return word >= run.start && word < run.end; }), 1);
    }

    void windowOpensABookAtTwoPages() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        auto *window = readerWindow(engine, translator, theme, backend);
        QVERIFY(window);
        window->resize(1400, 800);
        QTRY_VERIFY(window->property("settled").toBool() && window->width() == 1400);
        backend.setTransition("none");
        QString markdown = "## One\n";
        for (int i = 0; i < 160; ++i)
            markdown += QString("Mark%1 begins it. ").arg(i, 3, 10, QChar('0')) + QString("Words run on here. ").repeated(2 + i % 6) + "\n\n";
        markdown += "## Two\nThe end.\n";
        backend.openFile(writeText(files.filePath("pages.md"), markdown.toUtf8()));
        QTRY_VERIFY(backend.isOpen());
        QTRY_VERIFY(backend.pageCount() > 8 && !backend.countingPages());
        auto *view = item(window->contentItem(), "view");
        auto *prose = item(window->contentItem(), "prose");
        auto *facingPage = item(window->contentItem(), "facingPage");
        auto *facing = item(window->contentItem(), "facing");
        auto *where = item(window->contentItem(), "where");
        const auto tops = [&] { return window->property("pageTops").toList(); };
        const auto at = [&] { return view->property("contentY").toDouble(); };
        const auto place = [&](int character) {
            QRectF r;
            QMetaObject::invokeMethod(prose, "positionToRectangle", Q_RETURN_ARG(QRectF, r), Q_ARG(int, character));
            return r;
        };
        // One page until it is asked for.
        QVERIFY(!backend.facingPages());
        QVERIFY(!facingPage->isVisible());
        QTest::keyClick(window, Qt::Key_D);
        QVERIFY(backend.facingPages());
        QTRY_VERIFY(facingPage->isVisible());
        QTRY_COMPARE(tops().size(), backend.pageCount() - 1);
        QTRY_VERIFY(!backend.countingPages());
        QVERIFY(tops().size() > 8);
        // Clear of each other, as far from the window's middle, and level: the
        // second page starts with the first line the first had no room for.
        const double middle = view->width() / 2;
        QCOMPARE(middle - (prose->x() + prose->width()), facingPage->x() - middle);
        QVERIFY(facingPage->x() - middle >= 32);
        QCOMPARE(facingPage->y(), prose->y());
        QCOMPARE(facingPage->property("from").toDouble(), tops()[1].toDouble());
        QCOMPARE(facing->height(), prose->height());
        for (const int character : {10, 900, 4000}) {
            QRectF r;
            QMetaObject::invokeMethod(facing, "positionToRectangle", Q_RETURN_ARG(QRectF, r), Q_ARG(int, character));
            QCOMPARE(r, place(character));
        }
        // It ends above the line the next page starts with.
        QVERIFY(facingPage->property("from").toDouble() + facingPage->height() < tops()[2].toDouble());

        // Each turn goes on by two, by the keys or the wheel over either page.
        backend.setProgressShows("page");
        QTRY_VERIFY2(where->property("text").toString().startsWith("Pages 1–2 of "), qPrintable(where->property("text").toString()));
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(at(), tops()[2].toDouble());
        QCOMPARE(facingPage->property("from").toDouble(), tops()[3].toDouble());
        QTRY_VERIFY(where->property("text").toString().startsWith("Pages 3–4 of "));
        const QPointF onSecond(facingPage->x() + 100, 300);
        sendScroll(window, onSecond, -15, -120, Qt::NoScrollPhase);
        QTRY_COMPARE(at(), tops()[4].toDouble());
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_COMPARE(at(), tops()[2].toDouble());

        // A bookmark is on these two pages, not the next.
        QTest::keyClick(window, Qt::Key_B);
        QTRY_VERIFY(window->property("bookmarkHere").toBool());
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(!window->property("bookmarkHere").toBool());
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_VERIFY(window->property("bookmarkHere").toBool());

        // A passage running over from the first page to the second is chosen
        // with one drag, from either end.
        const double fold = tops()[3].toDouble();
        const QPoint low = prose->mapToScene(QPointF(120, fold - 20)).toPoint();
        const QPoint high = facing->mapToScene(QPointF(200, fold + 12)).toPoint();
        QVERIFY(low.x() < middle && high.x() > middle && high.y() < low.y());
        int foldAt = 0;
        QMetaObject::invokeMethod(prose, "positionAt", Q_RETURN_ARG(int, foldAt), Q_ARG(qreal, 0.0), Q_ARG(qreal, fold + 8));
        QObject *bar = window->findChild<QObject *>("selectionBar");
        QString chosen;
        for (const auto &[from, to] : {std::pair{low, high}, std::pair{high, low}}) {
            QTest::mousePress(window, Qt::LeftButton, {}, from);
            for (int step = 1; step <= 6; ++step) {
                QTest::mouseMove(window, from + (to - from) * step / 6);
                QCoreApplication::processEvents();
            }
            QTest::mouseRelease(window, Qt::LeftButton, {}, to);
            QTRY_VERIFY(bar->property("visible").toBool());
            QVERIFY(prose->property("selectionStart").toInt() < foldAt);
            QVERIFY(prose->property("selectionEnd").toInt() > foldAt);
            const QString text = prose->property("selectedText").toString();
            QCOMPARE(facing->property("selectedText").toString(), text);
            // The same words, whichever way they were dragged over.
            if (!chosen.isEmpty())
                QCOMPARE(text, chosen);
            chosen = text;
            if (from == low)
                QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(from == high || !bar->property("visible").toBool());
        }
        QTest::keyClick(window, Qt::Key_H);
        QCOMPARE(backend.highlights().size(), 1);
        QCOMPARE(backend.highlights()[0].toMap().value("text").toString().simplified(), chosen.simplified());
        // Painted on both, and a click on its end opens the bar over that page.
        for (auto *page : {prose, facing}) {
            QTextCursor cursor(page->property("textDocument").value<QQuickTextDocument *>()->textDocument());
            cursor.setPosition(foldAt + 2);
            QVERIFY(cursor.charFormat().hasProperty(QTextFormat::BackgroundBrush));
        }
        if (bar->property("visible").toBool())
            QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("reading").toBool());
        QCOMPARE(prose->property("selectedText").toString(), QString());
        QCOMPARE(facing->property("selectedText").toString(), QString());
        QTest::mouseClick(window, Qt::LeftButton, {}, high - QPoint(60, 0));
        QTRY_VERIFY(bar->property("visible").toBool());
        QCOMPARE(bar->property("highlight").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("reading").toBool());
        // Words on the second page have the bar over that page.
        const QPoint word = facing->mapToScene(QPointF(120, fold + 100)).toPoint();
        QTest::mouseDClick(window, Qt::LeftButton, {}, word);
        QTRY_VERIFY(bar->property("visible").toBool());
        QVERIFY(bar->property("anchorX").toDouble() > middle);
        QVERIFY(std::abs(bar->property("anchorY").toDouble() - word.y()) < 60);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("reading").toBool());

        // A match on a second page opens the book at the page before it.
        QString words;
        QMetaObject::invokeMethod(prose, "getText", Q_RETURN_ARG(QString, words), Q_ARG(int, 0), Q_ARG(int, prose->property("length").toInt()));
        int sixth = 0;
        QMetaObject::invokeMethod(prose, "positionAt", Q_RETURN_ARG(int, sixth), Q_ARG(qreal, 0.0), Q_ARG(qreal, tops()[5].toDouble() + 8));
        const QString mark = words.mid(words.indexOf("Mark", sixth), 7);
        backend.find(mark);
        QTRY_COMPARE(backend.hitCount(), 1);
        QTRY_COMPARE(at(), tops()[4].toDouble());
        QTRY_COMPARE(facing->property("selectedText").toString(), mark);
        QTest::keyClick(window, Qt::Key_Escape);

        // Back from the next chapter's start is this one's last two pages, or
        // its last with nothing beside it.
        QTest::keyClick(window, Qt::Key_End);
        QTRY_COMPARE(backend.section(), 1);
        QTRY_COMPARE(backend.progress(), 1.0);
        QTRY_VERIFY(!facingPage->isVisible());
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_COMPARE(backend.section(), 0);
        QTRY_COMPARE(at(), tops()[(tops().size() - 1) / 2 * 2].toDouble());
        QCOMPARE(facingPage->isVisible(), tops().size() % 2 == 0);

        // One page again in a window without the room, though the choice
        // stays, and D says why nothing changes.
        QTest::keyClick(window, Qt::Key_Home);
        QTRY_COMPARE(at(), 0.0);
        window->resize(700, 800);
        QTRY_VERIFY(!facingPage->isVisible());
        QVERIFY(backend.facingPages());
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(at(), tops()[1].toDouble());
        QTest::keyClick(window, Qt::Key_D);
        QVERIFY(!backend.facingPages());
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(window->property("toast").toString(), QString("Two pages need a wider window"));
        window->resize(1400, 800);
        QTRY_VERIFY(facingPage->isVisible());
        // A comic's two pages are another choice, and both are kept.
        QVERIFY(!backend.spread());
        backend.save();
        Backend again(dir.path() + "/state", &picker);
        QVERIFY(again.facingPages());
        QVERIFY(!again.spread());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowReachesTheEndAtTwoPages() {
        // A book whose last two pages are on view together is read to its end
        // there, and at one page again, the first of them is where the reader is.
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        auto *window = readerWindow(engine, translator, theme, backend);
        QVERIFY(window);
        // Wide enough that the lines are as long at one page as at two.
        window->resize(2400, 700);
        QTRY_VERIFY(window->property("settled").toBool() && window->width() == 2400);
        backend.setTransition("none");
        backend.setFacingPages(true);
        auto *view = item(window->contentItem(), "view");
        auto *facingPage = item(window->contentItem(), "facingPage");
        const auto tops = [&] { return window->property("pageTops").toList(); };
        // As many paragraphs as fill an even number of pages, more than two.
        for (int paragraphs = 24; paragraphs < 60; ++paragraphs) {
            const QString title = QString("End %1").arg(paragraphs);
            QByteArray text = "# " + title.toUtf8() + "\n\n";
            for (int i = 0; i < paragraphs; ++i)
                text += QByteArray("Words run on here, one after another. ").repeated(5) + "\n\n";
            backend.openFile(writeText(files.filePath(title + ".md"), text));
            QTRY_COMPARE(backend.title(), title);
            QTRY_VERIFY(backend.pageCount() > 0 && !backend.countingPages());
            QTRY_COMPARE(tops().size(), backend.pageCount());
            if (tops().size() > 2 && tops().size() % 2 == 0)
                break;
        }
        const int count = int(tops().size());
        QVERIFY(count > 2 && count % 2 == 0);
        for (int i = 2; i < count; i += 2) {
            QVERIFY(backend.progress() < 1);
            QTest::keyClick(window, Qt::Key_Space);
            QTRY_COMPARE(view->property("contentY").toDouble(), tops()[i].toDouble());
        }
        QVERIFY(facingPage->isVisible());
        QCOMPARE(backend.progress(), 1.0);
        QTest::keyClick(window, Qt::Key_D);
        QTRY_VERIFY(!facingPage->isVisible());
        QTRY_COMPARE(view->property("contentY").toDouble(), tops()[count - 2].toDouble());
    }

    void windowOpensARightToLeftBookAtTwoPages() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        auto *window = readerWindow(engine, translator, theme, backend);
        QVERIFY(window);
        window->resize(1400, 800);
        QTRY_VERIFY(window->property("settled").toBool() && window->width() == 1400);
        backend.setTransition("none");
        backend.setFacingPages(true);
        const QString path = files.filePath("rtl.epub");
        QVERIFY(!writeChapterEpub(path, QByteArray("<p>Words run on here, one after another, to fill the page.</p>").repeated(200),
                                  {}, "Right", {}, {}, "rtl").isEmpty());
        backend.openFile(path);
        QTRY_VERIFY(backend.isOpen());
        auto *view = item(window->contentItem(), "view");
        auto *prose = item(window->contentItem(), "prose");
        auto *facingPage = item(window->contentItem(), "facingPage");
        QTRY_VERIFY(facingPage->isVisible());
        const auto tops = [&] { return window->property("pageTops").toList(); };
        QTRY_VERIFY(tops().size() > 4);
        // The first page is on the right, and the next two are to the left.
        QVERIFY(prose->x() >= facingPage->x() + facingPage->width() + 64);
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_COMPARE(view->property("contentY").toDouble(), tops()[2].toDouble());
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_COMPARE(view->property("contentY").toDouble(), 0.0);
        // Turned over, the page goes from the left of the spine to the right.
        auto *leaf = item(window->contentItem(), "leaf");
        backend.setTransition("flip");
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_VERIFY(leaf->isVisible());
        QCOMPARE(leaf->x() + leaf->width(), window->property("turnSpine").toDouble());
        QCOMPARE(window->property("turnSpine").toDouble(), std::round(view->width() / 2));
        QTRY_VERIFY(!leaf->isVisible());
        QTRY_VERIFY(!window->property("turning").toBool());
        QCOMPARE(view->property("contentY").toDouble(), tops()[2].toDouble());
    }

    void windowFinishesBeforeTheColophon_data() {
        QTest::addColumn<int>("paragraphs");
        QTest::newRow("one page") << 1;
        QTest::newRow("several pages") << 100;
    }

    void windowFinishesBeforeTheColophon() {
        QFETCH(int, paragraphs);
        QTemporaryDir dir, files;
        const QString path = writeEndingEpub(files.filePath("ending.epub"), paragraphs);
        QVERIFY(!path.isEmpty());
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.filePath("state"), &picker);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");
        backend.openFile(path);
        QTRY_COMPARE(backend.sectionCount(), 3);
        QTRY_VERIFY(backend.pageCount() >= 3 && !backend.countingPages());
        QSignalSpy finished(&backend, &Backend::bookFinished);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(backend.section(), 1);
        if (paragraphs > 1) {
            QTRY_VERIFY(window->property("pageTops").toList().size() >= 3);
            const auto tops = window->property("pageTops").toList();
            auto *view = item(window->contentItem(), "view");
            QVERIFY(view);
            // The last page can stop just short of the scroll limit.
            view->setProperty("contentHeight", tops.last().toDouble() + view->height() + 0.5);
            QCoreApplication::processEvents();
            view->setProperty("contentY", tops[tops.size() - 2]);
            QCOMPARE(finished.count(), 0);
            QTest::keyClick(window, Qt::Key_Space);
            QTRY_COMPARE(view->property("contentY").toDouble(), tops.last().toDouble());
        }
        QTRY_COMPARE_WITH_TIMEOUT(backend.progress(), 1.0, 1000);
        QCOMPARE(backend.section(), 1);
        QCOMPARE(finished.count(), 1);
        backend.close();
        QVERIFY(backend.library().first().toMap().value("finished").toBool());
    }

    void windowAsksBeforeForgettingABooksMarks() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");
        // A book with a highlight, and one with nothing to lose.
        const QString marked = writeText(files.filePath("marked.md"), "## One\nThe keeper climbed the stairs.\n");
        backend.openFile(marked);
        QTRY_VERIFY(backend.isOpen());
        backend.addHighlight(4, 10, "keeper", "yellow");
        backend.close();
        backend.openFile(writeText(files.filePath("plain.md"), "## One\nNothing marked here.\n"));
        QTRY_VERIFY(backend.isOpen());
        backend.close();
        QTRY_VERIFY(window->property("browsing").toBool());
        QCOMPARE(backend.library().size(), 2);
        auto selectBook = [&](const QString &path) {
            const QVariantList shelf = window->property("shelf").toList();
            for (int i = 0; i < shelf.size(); ++i)
                if (shelf[i].toMap().value("path").toString() == path)
                    window->property("shelfView").value<QObject *>()->setProperty("currentIndex", i);
        };
        QObject *dialog = window->findChild<QObject *>("forgetDialog");
        QVERIFY(dialog);
        // Delete on the marked one asks, and Escape keeps it.
        selectBook(marked);
        QTest::keyClick(window, Qt::Key_Delete);
        QTRY_VERIFY(dialog->property("opened").toBool());
        if (!qEnvironmentVariableIsEmpty("OMAREAD_GRAB")) {
            QTest::qWait(300);
            window->grabWindow().save(qEnvironmentVariable("OMAREAD_GRAB"));
        }
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(backend.library().size(), 2);
        // Enter on the button that has focus, Cancel, keeps it too.
        QTest::keyClick(window, Qt::Key_Delete);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(backend.library().size(), 2);
        // R removes it, and says so, with Undo.
        QTest::keyClick(window, Qt::Key_Delete);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_R);
        QTRY_COMPARE(backend.library().size(), 1);
        QCOMPARE(window->property("toast").toString(), QString("Removed “Marked”"));
        // Ctrl+Z puts it back, highlight and all.
        QTRY_VERIFY(window->property("browsing").toBool());
        QTest::keySequence(window, QKeySequence::Undo);
        QTRY_COMPARE(backend.library().size(), 2);
        QCOMPARE(window->property("toast").toString(), QString());
        bool kept = false;
        for (const QVariant &book : backend.library())
            if (book.toMap().value("path").toString() == marked)
                kept = book.toMap().value("marks").toInt() > 0;
        QVERIFY(kept);
        // The unmarked one goes without a question, and a click on Undo
        // brings it back; once it's back there's nothing more to undo.
        selectBook(files.filePath("plain.md"));
        QTest::keyClick(window, Qt::Key_Delete);
        QTRY_COMPARE(backend.library().size(), 1);
        QVERIFY(!dialog->property("visible").toBool());
        // It names the book that went, not the one now standing in its place.
        QCOMPARE(window->property("toast").toString(), QString("Removed “Plain”"));
        auto *undo = item(window->contentItem(), "toastUndo");
        QVERIFY(undo);
        QTRY_VERIFY(undo->isVisible());
        // Clicked once it's laid out, as it is by the time it's drawn.
        QTRY_VERIFY(undo->mapToScene(QPointF(undo->width(), 0)).x() <= window->width());
        QTest::mouseClick(window, Qt::LeftButton, {}, undo->mapToScene(QPointF(undo->width() / 2, undo->height() / 2)).toPoint());
        QTRY_COMPARE(backend.library().size(), 2);
        QTest::keySequence(window, QKeySequence::Undo);
        QCOMPARE(backend.library().size(), 2);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void aLibraryThatCantBeReadIsSetAsideNotWrittenOver() {
        QTemporaryDir dir, files;
        FakePicker picker;
        QVERIFY(QDir().mkpath(dir.filePath("state")));
        // Cut short, as by a full disk, with a note in it worth keeping.
        const QByteArray cut = "{\"books\": [{\"path\": \"/gone.epub\", \"highlights\": [{\"note\": \"precious\"";
        writeText(dir.filePath("state/library.json"), cut);
        {
            Backend backend(dir.filePath("state"), &picker);
            backend.openFile(writeText(files.filePath("plain.md"), "## One\nSomething to read.\n"));
            QTRY_VERIFY(backend.isOpen());
        }
        const QStringList kept = QDir(dir.filePath("state")).entryList({"library.json.broken-*"});
        QCOMPARE(kept.size(), 1);
        QFile copy(dir.filePath("state/" + kept.first()));
        QVERIFY(copy.open(QIODevice::ReadOnly));
        QCOMPARE(copy.readAll(), cut);
    }

    void anUnreadableLibraryIsNeverReplaced() {
        QTemporaryDir state, files;
        FakePicker picker;
        const QByteArray original = R"({"books":[{"path":"/book.pdf","highlights":[{"start":1,"end":5,"note":"keep"}]}]})";
        QFile file(writeText(state.filePath("library.json"), original));
        QVERIFY(file.setPermissions(QFile::WriteOwner));
        QVERIFY(!file.open(QIODevice::ReadOnly));
        {
            Backend backend(state.path(), &picker);
            QVERIFY(!backend.canSave());
            QVERIFY(backend.error().contains("Saving is disabled"));
            backend.openFile(writeText(files.filePath("one.txt"), "Read me."));
            QTRY_VERIFY(backend.isOpen());
            QVERIFY(backend.error().contains("Saving is disabled"));
            backend.dismissError();
            backend.setPosition(0.5);
            backend.save();
            QVERIFY(backend.error().isEmpty());
            backend.openFile(files.filePath("missing.txt"));
            QTRY_VERIFY(backend.error().contains("missing.txt"));
            QVERIFY(!backend.toggleBookmark(0, 1, "One"));
            QCOMPARE(backend.addHighlight(0, 4, "Read", "yellow"), -1);
            QVERIFY(backend.notebook().isEmpty());
            backend.save();
            QVERIFY(backend.error().contains("missing.txt"));
        }
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original);
    }

    void windowCopiesNotesWhenReadOnly() {
        QTemporaryDir state, files;
        QFile library(writeText(state.filePath("library.json"), "{}"));
        QVERIFY(library.setPermissions(QFile::WriteOwner));
        Translator translator(state.filePath("language"));
        Theme theme(state.path());
        FakePicker picker;
        Backend backend(state.path(), &picker);
        QQmlApplicationEngine engine;
        auto *window = readerWindow(engine, translator, theme, backend);
        QVERIFY(window);
        window->resize(560, 420);
        backend.openFile(writeText(files.filePath("one.txt"), "Read this passage."));
        QTRY_VERIFY(backend.isOpen() && window->property("settled").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(backend.error().isEmpty());
        auto *banner = window->findChild<QQuickItem *>("readOnlyBanner");
        QVERIFY(banner && banner->isVisible());
        QTest::keyClick(window, Qt::Key_B);
        auto *prose = item(window->contentItem(), "prose");
        QVERIFY(prose);
        QVERIFY(QMetaObject::invokeMethod(prose, "select", Q_ARG(int, 0), Q_ARG(int, 4)));
        QTest::keyClick(window, Qt::Key_H);
        QVERIFY(backend.notebook().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(window, "showSelectionBar", Q_ARG(QVariant, -1)));
        auto *button = item(window->contentItem(), "noteButton");
        QVERIFY(button);
        QTRY_VERIFY(button->isVisible() && button->width() > 0);
        QTest::mouseClick(window, Qt::LeftButton, {}, button->mapToScene(button->boundingRect().center()).toPoint());
        auto *editor = window->findChild<QObject *>("noteEditor");
        QTRY_VERIFY(editor->property("opened").toBool());
        QCOMPARE(editor->property("passage").toString(), QString("Read"));
        auto *input = item(window->contentItem(), "noteInput");
        auto *submit = item(window->contentItem(), "noteSubmit");
        QVERIFY(input && submit);
        QCOMPARE(submit->property("text").toString(), QString("Copy note"));
        QGuiApplication::clipboard()->setText("Before");
        input->setProperty("text", "Draft");
        QTest::keyClick(window, Qt::Key_K, Qt::AltModifier);
        QVERIFY(editor->property("opened").toBool());
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("Before"));
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("Draft"));
        QVERIFY(editor->property("opened").toBool());
        input->setProperty("text", "Updated");
        QTest::mouseClick(window, Qt::LeftButton, {}, submit->mapToScene(submit->boundingRect().center()).toPoint());
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("Updated"));
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(backend.notebook().isEmpty());
        backend.save();
        QVERIFY(library.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
        QVERIFY(library.open(QIODevice::ReadOnly));
        QCOMPARE(library.readAll(), QByteArray("{}"));
    }

    void windowUndoesNotebookRemovals() {
        QTemporaryDir state, files;
        Translator translator(state.filePath("language"));
        Theme theme(state.path());
        FakePicker picker;
        Backend backend(state.path(), &picker);
        QQmlApplicationEngine engine;
        auto *window = readerWindow(engine, translator, theme, backend);
        QVERIFY(window);
        const QString path = writeText(files.filePath("one.txt"), "This passage stays.");
        backend.openFile(path);
        QTRY_VERIFY(backend.isOpen() && window->property("settled").toBool());
        QVERIFY(backend.toggleBookmark(0, 1, "This"));
        QCOMPARE(backend.addHighlight(5, 12, "passage", "blue"), 0);
        backend.setHighlightNote(0, "Keep these words");
        const auto original = backend.highlights();
        const auto bookmarks = backend.bookmarks();
        auto *notebook = window->findChild<QObject *>("notebook");
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(notebook->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Tab);
        QTest::keyClick(window, Qt::Key_Tab);
        QTest::keyClick(window, Qt::Key_Delete);
        QCOMPARE(backend.highlights().size(), 1);
        QVERIFY(backend.highlights().first().toMap().value("note").toString().isEmpty());
        QVERIFY(notebook->property("marks").toList().isEmpty());
        backend.save();
        // Even an empty Notes tab must still take Ctrl+Z.
        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(backend.highlights(), original);
        QTest::keyClick(window, Qt::Key_Tab);
        QTest::keyClick(window, Qt::Key_Delete);
        QVERIFY(backend.bookmarks().isEmpty());
        QTest::keyClick(window, Qt::Key_Tab);
        QTest::keyClick(window, Qt::Key_Delete);
        QVERIFY(backend.notebook().isEmpty());
        backend.save();
        auto *undo = item(window->contentItem(), "undoRemoval");
        QVERIFY(undo);
        QTRY_VERIFY(undo->isVisible() && undo->width() > 0);
        QTest::mouseClick(window, Qt::LeftButton, {}, undo->mapToScene(undo->boundingRect().center()).toPoint());
        QCOMPARE(backend.highlights(), original);
        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(backend.bookmarks(), bookmarks);
        QVERIFY(!backend.canUndoRemoval());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!notebook->property("visible").toBool());
        // Rows can be chosen, and C then copies those alone: Space takes the
        // row the keys are on, Shift and an arrow the next one with it.
        QCOMPARE(backend.addHighlight(13, 18, "stays", "green"), 1);
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(notebook->property("opened").toBool());
        QCOMPARE(notebook->property("marks").toList().size(), 3);
        auto *clipboard = QGuiApplication::clipboard();
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(clipboard->text().contains("*Bookmark*") && clipboard->text().contains("> passage")
                && clipboard->text().contains("> stays"));
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(notebook->property("chosen").toList().size(), 1);
        auto *chosen = item(window->contentItem(), "notebookChosen");
        QVERIFY(chosen);
        QTRY_VERIFY(chosen->isVisible());
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(clipboard->text().startsWith("# "));
        QVERIFY(clipboard->text().contains("> passage\n\nKeep these words\n"));
        QVERIFY(!clipboard->text().contains("*Bookmark*") && !clipboard->text().contains("> stays"));
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(notebook->property("chosen").toList().size(), 2);
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(clipboard->text().contains("> passage") && clipboard->text().contains("> stays"));
        QVERIFY(!clipboard->text().contains("*Bookmark*"));
        // Ctrl and a click adds a row or takes it out, Shift and a click
        // takes every row up to it, and neither goes to the mark.
        auto *list = item(window->contentItem(), "notebookList");
        QVERIFY(list);
        const auto rowAt = [&](int row) {
            QQuickItem *at = nullptr;
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, at), Q_ARG(int, row));
            return at->mapToScene(at->boundingRect().center()).toPoint();
        };
        QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, rowAt(1));
        QCOMPARE(notebook->property("chosen").toList().size(), 1);
        QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, rowAt(0));
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(clipboard->text().contains("*Bookmark*") && clipboard->text().contains("> stays"));
        QVERIFY(!clipboard->text().contains("> passage"));
        QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, rowAt(2));
        QCOMPARE(notebook->property("chosen").toList().size(), 3);
        QVERIFY(notebook->property("opened").toBool());
        // Another filter, or a removal, lets go of them; so does Escape,
        // before it puts the notebook away.
        QTest::keyClick(window, Qt::Key_Tab);
        QVERIFY(notebook->property("chosen").toList().isEmpty());
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(notebook->property("chosen").toList().size(), 2);
        QTest::keyClick(window, Qt::Key_Delete);
        QVERIFY(notebook->property("chosen").toList().isEmpty());
        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(backend.highlights().size(), 2);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(notebook->property("chosen").toList().size(), 1);
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(notebook->property("chosen").toList().isEmpty());
        QVERIFY(notebook->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!notebook->property("visible").toBool());
        backend.removeHighlight(1);
        backend.clearRemovals();
        backend.save();
        Backend again(state.path(), &picker);
        again.openFile(path);
        QTRY_VERIFY(again.isOpen());
        QCOMPARE(again.highlights(), original);
        QCOMPARE(again.bookmarks(), bookmarks);
        backend.removeHighlight(0);
        QVERIFY(backend.canUndoRemoval());
        backend.openFile(writeText(files.filePath("two.txt"), "Another book."));
        QTRY_VERIFY(backend.isOpen() && backend.path() != path);
        QVERIFY(!backend.canUndoRemoval());
        backend.undoRemoval();
        QVERIFY(backend.notebook().isEmpty());
    }

    void savingSaysWhenTheLibraryCantBeKept() {
        QTemporaryDir dir, files;
        FakePicker picker;
        // A file where the state's folder should be: nothing can be saved there.
        writeText(dir.filePath("blocked"), "");
        Backend backend(dir.filePath("blocked") + "/state", &picker);
        backend.openFile(writeText(files.filePath("lamp.md"), "## One\nThe keeper.\n"));
        QTRY_VERIFY(backend.isOpen());
        backend.save();
        QVERIFY(backend.error().contains("couldn't be saved"));
    }

    void openingAnotherBookWaitsForTheNoteEditor() {
        QTemporaryDir state, files;
        Translator translator(state.filePath("language"));
        Theme theme(state.path());
        FakePicker picker;
        Backend backend(state.path(), &picker);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        auto *editor = window->findChild<QObject *>("noteEditor");
        QVERIFY(editor);
        const QString first = writeText(files.filePath("first.txt"), "First book.");
        const QString second = writeText(files.filePath("second.txt"), "Second book.");
        backend.openFile(second);
        QTRY_COMPARE(backend.path(), second);
        QCOMPARE(backend.addHighlight(0, 6, "Second", "yellow"), 0);
        backend.setHighlightNote(0, "Original");
        backend.openFile(first);
        QTRY_COMPARE(backend.path(), first);
        QCOMPARE(backend.addHighlight(0, 5, "First", "yellow"), 0);
        for (const bool keep : {true, false}) {
            QVERIFY(QMetaObject::invokeMethod(editor, "edit", Q_ARG(QVariant, 0)));
            QTRY_VERIFY(editor->property("visible").toBool());
            auto *input = item(window->contentItem(), "noteInput");
            QVERIFY(input);
            input->setProperty("text", keep ? "Keep this" : "Cancel this");
            backend.openUrl(QUrl::fromLocalFile(second));
            QTest::qWait(200);
            QCOMPARE(backend.path(), first);
            if (keep)
                QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
            else
                QTest::keyClick(window, Qt::Key_Escape);
            QTRY_COMPARE(backend.path(), second);
            QCOMPARE(backend.highlights().first().toMap().value("note").toString(), QString("Original"));
            backend.openFile(first);
            QTRY_COMPARE(backend.path(), first);
            QCOMPARE(backend.highlights().first().toMap().value("note").toString(), QString("Keep this"));
        }
    }

    void windowHighlightsChosenWords() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");
        backend.openFile(writeText(files.filePath("lamp.md"),
                                   "## One\nThe keeper climbed the stairs at dusk, as he had every evening.\n"));
        QTRY_VERIFY(backend.isOpen());
        auto *prose = item(window->contentItem(), "prose");
        QVERIFY(prose);
        // Words chosen, as the mouse chooses them, and H highlights them.
        QMetaObject::invokeMethod(prose, "select", Q_ARG(int, 8), Q_ARG(int, 14));
        QCOMPARE(prose->property("selectedText").toString(), QString("keeper"));
        QTest::keyClick(window, Qt::Key_H);
        QCOMPARE(backend.highlights().size(), 1);
        QCOMPARE(backend.highlights()[0].toMap().value("text").toString(), QString("keeper"));
        // It's painted in the text.
        auto *document = prose->property("textDocument").value<QQuickTextDocument *>()->textDocument();
        QTextCursor cursor(document);
        cursor.setPosition(10);
        QTRY_VERIFY(cursor.charFormat().hasProperty(QTextFormat::BackgroundBrush));
        // A click on it offers its colors, a note and the rest.
        QRectF at;
        QMetaObject::invokeMethod(prose, "positionToRectangle", Q_RETURN_ARG(QRectF, at), Q_ARG(int, 10));
        const QPoint click = prose->mapToScene(at.center()).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, click);
        QObject *bar = window->findChild<QObject *>("selectionBar");
        QTRY_VERIFY(bar->property("visible").toBool());
        QCOMPARE(bar->property("highlight").toInt(), 0);
        if (!qEnvironmentVariableIsEmpty("OMAREAD_GRAB")) {
            QTest::qWait(400);
            window->grabWindow().save(qEnvironmentVariable("OMAREAD_GRAB"));
        }
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!bar->property("visible").toBool());
        // With a note on it, resting the pointer on the highlight shows the
        // note in a card, whose Edit opens the editor.
        const QPoint away(window->width() - 10, window->height() / 2);
        backend.setHighlightNote(0, "Who keeps the light.");
        QObject *note = window->findChild<QObject *>("note");
        QTest::mouseMove(window, away);
        QTest::mouseMove(window, click);
        QTRY_VERIFY(note->property("visible").toBool());
        QVERIFY(note->property("peek").toBool());
        QCOMPARE(note->property("highlight").toInt(), 0);
        QVERIFY(note->property("html").toString().contains("Who keeps the light."));
        QTest::mouseMove(window, away);
        QTRY_VERIFY(!note->property("visible").toBool());
        QTest::mouseMove(window, click);
        QTRY_VERIFY(note->property("visible").toBool());
        auto *edit = item(window->contentItem(), "goToNote");
        QVERIFY(edit);
        QTRY_VERIFY(edit->isVisible() && edit->width() > 0);
        QCOMPARE(edit->property("text").toString(), QString("Edit"));
        const QPoint onEdit = edit->mapToScene(QPointF(edit->width() / 2, edit->height() / 2)).toPoint();
        // As a hand moves there: across the page between the words and the
        // card, a step every 30 ms, for most of a second.
        for (int step = 1; step <= 25; ++step) {
            QTest::mouseMove(window, click + (onEdit - click) * step / 25);
            QTest::qWait(30);
        }
        QTest::qWait(500);
        QVERIFY(note->property("visible").toBool());
        QTest::mouseClick(window, Qt::LeftButton, {}, onEdit);
        QObject *editor = window->findChild<QObject *>("noteEditor");
        QTRY_VERIFY(editor->property("visible").toBool());
        QCOMPARE(editor->property("index").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!editor->property("visible").toBool());
        QTest::mouseMove(window, away);
        // The notebook lists it, and Enter goes there.
        backend.goTo(0, 1);
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QObject *notebook = window->findChild<QObject *>("notebook");
        QTRY_VERIFY(notebook->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.target(), 8);
        QTRY_VERIFY(!notebook->property("visible").toBool());
        // Looking a word up opens the dictionary's card, which says when
        // there is no dictionary rather than showing nothing.
        QObject *lookup = window->findChild<QObject *>("lookup");
        QVERIFY(lookup);
        QMetaObject::invokeMethod(lookup, "ask", Q_ARG(QVariant, QString("keeper")));
        QTRY_VERIFY(lookup->property("visible").toBool());
        if (!qEnvironmentVariableIsEmpty("OMAREAD_GRAB_LOOKUP")) {
            QTest::qWait(300);
            window->grabWindow().save(qEnvironmentVariable("OMAREAD_GRAB_LOOKUP"));
        }
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!lookup->property("visible").toBool());
        // After a kept highlight's bar, the bar for words newly chosen draws
        // its colors without looking for a highlight that isn't there.
        QVERIFY(backend.highlights().size() >= 1);
        QMetaObject::invokeMethod(window, "showSelectionBar", Q_ARG(QVariant, 0));
        QTRY_VERIFY(bar->property("visible").toBool());
        QVERIFY(bar->property("editing").toBool());
        // The tick follows the saved color. Choosing another with the keyboard
        // changes the same highlight and leaves its note alone.
        auto *yellow = item(window->contentItem(), "swatch-yellow");
        auto *green = item(window->contentItem(), "swatch-green");
        QVERIFY(yellow && green);
        QVERIFY(yellow->property("checked").toBool());
        QVERIFY(!green->property("checked").toBool());
        yellow->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(window->activeFocusItem(), green);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!bar->property("visible").toBool());
        QCOMPARE(backend.highlights().size(), 1);
        QCOMPARE(backend.highlights()[0].toMap().value("color").toString(), QString("green"));
        QCOMPARE(backend.highlights()[0].toMap().value("note").toString(), QString("Who keeps the light."));
        QMetaObject::invokeMethod(window, "showSelectionBar", Q_ARG(QVariant, 0));
        QTRY_VERIFY(bar->property("visible").toBool());
        QVERIFY(green->property("checked").toBool());
        QMetaObject::invokeMethod(bar, "close");
        QTRY_VERIFY(!bar->property("visible").toBool());
        QMetaObject::invokeMethod(window, "showSelectionBar", Q_ARG(QVariant, -1));
        QTRY_VERIFY(bar->property("visible").toBool());
        QVERIFY(!bar->property("editing").toBool());
        QVERIFY(!green->property("checked").toBool());
        QMetaObject::invokeMethod(bar, "close");
        QTRY_VERIFY(!bar->property("visible").toBool());
        // Words chosen with the mouse bring the bar up, and H highlights them
        // from there, as it does without the bar.
        QTest::mouseMove(window, away);
        QTRY_VERIFY(!note->property("visible").toBool());
        const int marks = backend.highlights().size();
        const int stairs = 27;
        QString chosen;
        QMetaObject::invokeMethod(prose, "getText", Q_RETURN_ARG(QString, chosen), Q_ARG(int, stairs), Q_ARG(int, stairs + 6));
        QCOMPARE(chosen, QString("stairs"));
        QRectF from, to;
        QMetaObject::invokeMethod(prose, "positionToRectangle", Q_RETURN_ARG(QRectF, from), Q_ARG(int, stairs));
        QMetaObject::invokeMethod(prose, "positionToRectangle", Q_RETURN_ARG(QRectF, to), Q_ARG(int, stairs + 6));
        const QPoint first = prose->mapToScene(QPointF(from.left() + 1, from.center().y())).toPoint();
        const QPoint last = prose->mapToScene(QPointF(to.left(), to.center().y())).toPoint();
        QTest::mousePress(window, Qt::LeftButton, {}, first);
        for (int step = 1; step <= 6; ++step)
            QTest::mouseMove(window, first + (last - first) * step / 6);
        QTest::mouseRelease(window, Qt::LeftButton, {}, last);
        QTRY_VERIFY(bar->property("visible").toBool());
        QCOMPARE(bar->property("highlight").toInt(), -1);
        QCOMPARE(prose->property("selectedText").toString(), QString("stairs"));
        QTest::keyClick(window, Qt::Key_H);
        QTRY_COMPARE(backend.highlights().size(), marks + 1);
        QTRY_VERIFY(!bar->property("visible").toBool());
        QStringList kept;
        for (const QVariant &mark : backend.highlights())
            kept << mark.toMap().value("text").toString();
        QVERIFY(kept.contains("stairs"));
        QCOMPARE(prose->property("selectedText").toString(), QString());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowReadsAComicPanelByPanel() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");
        const QString path = files.filePath("panels.cbz");
        QVERIFY(writeZip(path, {{"1.png", pngOf(panelPage())}, {"2.png", pngOf(panelPage())}}));
        backend.openFile(path);
        QTRY_VERIFY(backend.isOpen());
        // V reads panel by panel: zoomed in on the first, then on through them,
        // and on to the next page's first.
        QTest::keyClick(window, Qt::Key_V);
        QVERIFY(window->property("panelView").toBool());
        QTRY_COMPARE(window->property("panels").toList().size(), 3);
        QVERIFY(window->property("zoom").toDouble() > 1);
        auto *where = item(window->contentItem(), "where");
        QCOMPARE(where->property("place").toString(), QString("Panel 1 of 3  ·  Page 1 of 2"));
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(window->property("panelIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Space);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(backend.section(), 1);
        QTRY_COMPARE(window->property("panels").toList().size(), 3);
        QCOMPARE(window->property("panelIndex").toInt(), 0);
        // Back from a page's first panel is the last panel of the page before.
        QTest::keyClick(window, Qt::Key_Space, Qt::ShiftModifier);
        QCOMPARE(backend.section(), 0);
        QTRY_COMPARE(window->property("panelIndex").toInt(), 2);
        // Escape shows whole pages again.
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!window->property("panelView").toBool());
        QCOMPARE(window->property("zoom").toDouble(), 1.0);
        QVERIFY(backend.isOpen());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowShowsAWidePageAlone() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");
        // A comic that opens on a title strip, far wider than its pages, and
        // has a drawing across two pages further in.
        QImage strip(1200, 290, QImage::Format_RGB32), across(1200, 830, QImage::Format_RGB32);
        strip.fill(QColor("#2b4f86"));
        across.fill(QColor("#3d7a5a"));
        const QString path = files.filePath("strip.cbz");
        QVERIFY(writeZip(path, {{"0.png", pngOf(strip)}, {"1.png", pngOf(panelPage())}, {"2.png", pngOf(panelPage())},
                                {"3.png", pngOf(across)}, {"4.png", pngOf(panelPage())}, {"5.png", pngOf(panelPage())},
                                {"6.png", pngOf(panelPage())}}));
        backend.openFile(path);
        QTRY_VERIFY(backend.isOpen());
        QTRY_COMPARE(backend.sectionCount(), 7);
        backend.setSpread(true);
        const auto shown = [&] {
            QList<int> pages;
            for (const QVariant &page : window->property("shownPages").toList())
                pages << page.toInt();
            return pages;
        };
        // Two pages at a time, but for the wide ones, which stand alone: the
        // pages between them still go in twos, and the last has no partner.
        const QList<QList<int>> turns{{0}, {1, 2}, {3}, {4, 5}, {6}};
        auto *where = item(window->contentItem(), "where");
        QTRY_COMPARE(shown(), turns[0]);
        QCOMPARE(where->property("place").toString(), QString("Page 1 of 7"));
        QCOMPARE(backend.progress(), 1.0 / 7);
        // The strip, far shorter than the window, sits in its middle.
        auto *spread = item(window->contentItem(), "spread");
        auto *view = item(window->contentItem(), "view");
        QVERIFY(spread && view);
        QTRY_VERIFY(spread->height() > 48 && spread->height() < view->height() / 2);
        QTRY_VERIFY(qAbs(spread->y() + spread->height() / 2 - view->height() / 2) < 1);
        for (int i = 1; i < turns.size(); ++i) {
            QTest::keyClick(window, Qt::Key_Right);
            QTRY_COMPARE(shown(), turns[i]);
            QCOMPARE(backend.progress(), (turns[i].last() + 1) / 7.0);
        }
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(shown(), turns.last());
        // Back goes by the same pages.
        for (int i = turns.size() - 2; i >= 0; --i) {
            QTest::keyClick(window, Qt::Key_Left);
            QTRY_COMPARE(shown(), turns[i]);
        }
        // So do the keys that go a page on and back whatever the scroll.
        QTest::keyClick(window, Qt::Key_BracketRight);
        QTRY_COMPARE(shown(), turns[1]);
        QCOMPARE(where->property("place").toString(), QString("Pages 2\u20133 of 7"));
        QTest::keyClick(window, Qt::Key_BracketRight);
        QTest::keyClick(window, Qt::Key_BracketRight);
        QTRY_COMPARE(shown(), turns[3]);
        QTest::keyClick(window, Qt::Key_BracketLeft);
        QTRY_COMPARE(shown(), turns[2]);
        QTest::keyClick(window, Qt::Key_BracketLeft);
        QTRY_COMPARE(shown(), turns[1]);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowTrimsAndZoomsPages() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");
        backend.openFile(writePdf(files.path(), 2));
        QTRY_VERIFY(backend.paged());
        auto *spread = item(window->contentItem(), "spread");
        // The next page is drawn ahead and the last one kept: with the file away, neither is blank.
        QTRY_VERIFY(item(window->contentItem(), "pageAhead") && item(window->contentItem(), "pageAhead")->property("status").toInt() == 1);
        const QString pdf = files.filePath("paper.pdf");
        QVERIFY(QFile::rename(pdf, pdf + ".away"));
        for (const auto &[key, number] : {std::pair(Qt::Key_PageDown, 1), std::pair(Qt::Key_PageUp, 0)}) {
            QTest::keyClick(window, key);
            QTRY_COMPARE(backend.section(), number);
            QTRY_COMPARE(item(window->contentItem(), "pageImage")->property("status").toInt(), 1);
            QVERIFY(item(window->contentItem(), "pageImage")->implicitWidth() > 1);
        }
        QVERIFY(QFile::rename(pdf + ".away", pdf));
        const double whole = spread->width() / spread->height();
        // C trims the margins: the page shown is its content, a different shape.
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(backend.trimMargins());
        QTRY_VERIFY(qAbs(spread->width() / spread->height() - whole) > 0.01);
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(!backend.trimMargins());
        QTRY_COMPARE(item(window->contentItem(), "pageImage")->property("status").toInt(), 1);
        // It's drawn at just the pixels it covers, and on whole ones, whatever the scale.
        {
            const double scale = window->devicePixelRatio();
            auto *drawn = item(window->contentItem(), "pageImage");
            const QRectF covers = drawn->mapRectToScene(drawn->boundingRect());
            for (const double edge : {covers.left(), covers.top(), covers.width(), covers.height()})
                QVERIFY2(qAbs(edge * scale - qRound(edge * scale)) < 0.01, qPrintable(QString::number(edge * scale)));
            QCOMPARE(QSizeF(drawn->implicitWidth() * scale, drawn->implicitHeight() * scale).toSize(), (covers.size() * scale).toSize());
        }
        // The last page stays until the next is drawn: the window behind never shows.
        QTRY_COMPARE(item(window->contentItem(), "pageImage")->property("status").toInt(), 1);
        QTest::keyClick(window, Qt::Key_PageDown);
        QCOMPARE(window->grabWindow().pixelColor((spread->mapToScene(QPointF(9, 9)) * window->devicePixelRatio()).toPoint()), QColor(Qt::white));
        QTest::keyClick(window, Qt::Key_PageUp);
        // So does the page itself when zoomed, with a moving page turn chosen too.
        QTRY_COMPARE(item(window->contentItem(), "pageImage")->property("status").toInt(), 1);
        backend.setTransition("slide");
        window->setProperty("zoom", 1.5);
        QCOMPARE(window->grabWindow().pixelColor((spread->mapToScene(QPointF(9, 9)) * window->devicePixelRatio()).toPoint()), QColor(Qt::white));
        // A turn that stays on the page doesn't stop it from being drawn.
        QPointer<QQuickItem> sheet = item(window->contentItem(), "pageImage");
        QQmlExpression(qmlContext(window), window, "turn(1, () => {})").evaluate();
        QTRY_COMPARE(window->property("turnKind").toString(), QString("slide"));
        QTRY_VERIFY(!window->property("turning").toBool());
        QTRY_COMPARE(sheet->property("status").toInt(), 1);
        window->setProperty("zoom", 1.0);
        // One to the next page starts on a new sheet, so the last page isn't there to move in again.
        QTest::keyClick(window, Qt::Key_PageDown);
        QTRY_COMPARE(backend.section(), 1);
        QTRY_VERIFY(!sheet);
        QTRY_VERIFY(!window->property("turning").toBool());
        backend.setTransition("none");
        QTest::keyClick(window, Qt::Key_PageUp);
        QTRY_COMPARE(item(window->contentItem(), "pageImage")->property("status").toInt(), 1);
        // Going from one page to two and back keeps the sheet, and so its page, too.
        sheet = item(window->contentItem(), "pageImage");
        backend.setSpread(true);
        QCOMPARE(window->property("shownPages").value<QJSValue>().property("length").toInt(), 2);
        QCOMPARE(item(window->contentItem(), "pageImage"), sheet.data());
        backend.setSpread(false);
        QCOMPARE(item(window->contentItem(), "pageImage"), sheet.data());
        // Zooming around a point keeps what is under it there.
        auto *view = item(window->contentItem(), "view");
        // A point well inside the page, where the view can keep it in place.
        const QPointF at(spread->x() + spread->width() * 0.6 - view->property("contentX").toDouble(), view->height() * 0.4);
        const double before = (view->property("contentX").toDouble() + at.x() - spread->x()) / spread->width();
        // Three times as large, so the page is wide enough to scroll to it.
        QMetaObject::invokeMethod(window, "zoomAt", Q_ARG(QVariant, 3.0), Q_ARG(QVariant, at.x()), Q_ARG(QVariant, at.y()));
        QCOMPARE(window->property("zoom").toDouble(), 3.0);
        QTRY_VERIFY(spread->width() > 0);
        const double after = (view->property("contentX").toDouble() + at.x() - spread->x()) / spread->width();
        QVERIFY2(qAbs(after - before) < 0.02, qPrintable(QString("%1 -> %2").arg(before).arg(after)));
        // A drag across a page's words offers to highlight them; H does.
        // Back to the whole page, at its top.
        window->setProperty("zoom", 1.0);
        backend.setPosition(0);
        QMetaObject::invokeMethod(window, "restore");
        auto *page = item(window->contentItem(), "pageImage");
        QTRY_VERIFY(page && page->width() > 0);
        const auto onPage = [&](double x, double y) { return page->mapToScene(QPointF(x * page->width(), y * page->height())).toPoint(); };
        QTest::mousePress(window, Qt::LeftButton, {}, onPage(0.25, 0.1));
        for (int i = 1; i <= 5; ++i)
            QTest::mouseMove(window, onPage(0.25 + 0.1 * i, 0.1 + 0.06 * i));
        QTest::mouseRelease(window, Qt::LeftButton, {}, onPage(0.75, 0.4));
        QObject *bar = window->findChild<QObject *>("selectionBar");
        QTRY_VERIFY(bar->property("visible").toBool());
        QCOMPARE(bar->property("page").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!bar->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_H);
        QCOMPARE(backend.highlights().size(), 1);
        const QVariantMap mark = backend.highlights()[0].toMap();
        QCOMPARE(mark.value("text").toString(), QString("1"));
        QVERIFY(mark.value("width").toDouble() > 0.4);
        // A click on it brings the bar back, for its color or a note.
        QTest::mouseClick(window, Qt::LeftButton, {}, onPage(0.5, 0.25));
        QTRY_VERIFY(bar->property("visible").toBool());
        QCOMPARE(bar->property("highlight").toInt(), 0);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowShowsANoteInPlace() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        backend.openFile(writeNotedEpub(files.path()));
        QTRY_VERIFY(backend.isOpen());
        QVERIFY(backend.note("omaread:0").isEmpty());
        QVERIFY(backend.note("https://example.com/").isEmpty());

        // Choosing the note's number shows the note and stays on the page.
        auto *prose = item(window->contentItem(), "prose");
        QVERIFY(prose);
        // The number is in the theme's accent, every part of it.
        auto *document = prose->property("textDocument").value<QQuickTextDocument *>()->textDocument();
        const auto linkColors = [&] {
            QSet<QRgb> colors;
            for (QTextBlock block = document->begin(); block.isValid(); block = block.next())
                for (auto it = block.begin(); !it.atEnd(); ++it)
                    if (!it.fragment().charFormat().anchorHref().isEmpty())
                        colors << it.fragment().charFormat().foreground().color().rgb();
            return colors;
        };
        QTRY_COMPARE(linkColors(), QSet<QRgb>{theme.accent().rgb()});
        QMetaObject::invokeMethod(prose, "linkActivated", Q_ARG(QString, "omaread:1#note-1"));
        QObject *note = window->findChild<QObject *>("note");
        QVERIFY(note);
        QTRY_VERIFY(note->property("visible").toBool());
        QVERIFY(note->property("html").toString().contains("emancipation"));
        QCOMPARE(backend.section(), 0);
        // In a card at the number, not over the page's foot: just above it,
        // or below it near the top, and over it from side to side.
        QVERIFY(note->property("anchored").toBool());
        {
            const double y = note->property("y").toDouble(), h = note->property("height").toDouble();
            const double x = note->property("x").toDouble(), w = note->property("width").toDouble();
            const double top = note->property("anchorTop").toDouble(), bottom = note->property("anchorBottom").toDouble();
            const double at = note->property("anchorX").toDouble();
            QTRY_VERIFY(note->property("below").toBool() ? std::abs(y - bottom - 12) < 2 : std::abs(y + h + 12 - top) < 2);
            QVERIFY(x <= at && at <= x + w);
        }
        QVERIFY(!note->property("peek").toBool());
        if (!qEnvironmentVariableIsEmpty("OMAREAD_GRAB")) {
            QTest::qWait(400);
            window->grabWindow().save(qEnvironmentVariable("OMAREAD_GRAB"));
        }
        // Escape closes it, still on the page.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!note->property("visible").toBool());
        QCOMPARE(backend.section(), 0);
        QVERIFY(backend.isOpen());
        // Enter goes to the note itself.
        QMetaObject::invokeMethod(prose, "linkActivated", Q_ARG(QString, "omaread:1#note-1"));
        QTRY_VERIFY(note->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!note->property("visible").toBool());
        QCOMPARE(backend.section(), 1);

        // From the keyboard: Tab chooses the note's number, Enter opens it.
        QVERIFY(backend.goBack());
        QCOMPARE(backend.section(), 0);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(prose->property("selectedText").toString(), QString("1"));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(note->property("visible").toBool());
        QVERIFY(note->property("anchored").toBool());
        QCOMPARE(backend.section(), 0);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!note->property("visible").toBool());

        // Resting the pointer on the number peeks at the note, without taking
        // the keys; moving away closes it.
        QVariantList links;
        QMetaObject::invokeMethod(&backend, "linksIn", Q_RETURN_ARG(QVariantList, links),
                                  Q_ARG(QQuickTextDocument *, prose->property("textDocument").value<QQuickTextDocument *>()));
        QVERIFY(!links.isEmpty());
        QRectF number;
        QMetaObject::invokeMethod(prose, "positionToRectangle", Q_RETURN_ARG(QRectF, number),
                                  Q_ARG(int, links[0].toMap().value("start").toInt()));
        const QPoint onNumber = prose->mapToScene(number.center() + QPointF(2, 0)).toPoint();
        QTest::mouseMove(window, onNumber - QPoint(0, 40));
        QTest::mouseMove(window, onNumber);
        QTRY_VERIFY(note->property("visible").toBool());
        QVERIFY(note->property("peek").toBool());
        QVERIFY(!window->property("busy").toBool());
        // The keys still reach the page: P changes what the footer shows.
        const QString shows = backend.progressShows();
        QTest::keyClick(window, Qt::Key_P);
        QTRY_VERIFY(backend.progressShows() != shows);
        backend.setProgressShows(shows);
        QTest::mouseMove(window, onNumber + QPoint(0, 200));
        QTRY_VERIFY(!note->property("visible").toBool());
        // Moving to the card as a hand does, over the note's text to its
        // link, keeps it, and the link goes to the note.
        QTest::mouseMove(window, onNumber);
        QTRY_VERIFY(note->property("visible").toBool());
        auto *go = item(window->contentItem(), "goToNote");
        QTRY_VERIFY(go && go->isVisible() && go->width() > 0);
        QCOMPARE(go->property("text").toString(), QString("Go to note"));
        auto *noteBody = item(window->contentItem(), "noteText");
        const QPoint onBody = noteBody->mapToScene(QPointF(noteBody->width() / 2, noteBody->height() / 2)).toPoint();
        const QPoint onGo = go->mapToScene(QPointF(go->width() / 2, go->height() / 2)).toPoint();
        for (int step = 1; step <= 20; ++step) {
            QTest::mouseMove(window, onNumber + (onBody - onNumber) * step / 20);
            QTest::qWait(30);
        }
        for (int step = 1; step <= 10; ++step) {
            QTest::mouseMove(window, onBody + (onGo - onBody) * step / 10);
            QTest::qWait(30);
        }
        QTest::qWait(600);
        QVERIFY(note->property("visible").toBool());
        QTest::mouseClick(window, Qt::LeftButton, {}, onGo);
        QTRY_VERIFY(!note->property("visible").toBool());
        QCOMPARE(backend.section(), 1);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    // A text file opened after a book with a heading is set in the reading
    // type, not the heading's; and the note a highlight shows the resting
    // pointer gives way to the bar a click opens on it.
    void windowSetsATextFileInItsOwnType() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        backend.openFile(writeText(files.filePath("story.md"), "# Story\n\nA paragraph under the heading.\n"));
        QTRY_VERIFY(backend.isOpen());
        auto *prose = item(window->contentItem(), "prose");
        QVERIFY(prose);
        auto *document = prose->property("textDocument").value<QQuickTextDocument *>()->textDocument();
        const auto first = [&] { return document->firstBlock().begin().fragment().charFormat(); };
        QTRY_VERIFY(first().fontWeight() > QFont::Normal);

        const QString words = "Plain words, in a file with no type of its own, and enough of them to fill a line or two.";
        backend.openFile(writeText(files.filePath("plain.txt"), words.toUtf8() + "\n\nA second paragraph.\n"));
        QTRY_VERIFY(prose->property("text").toString().startsWith("Plain words"));
        QTRY_VERIFY(!first().hasProperty(QTextFormat::FontWeight));
        QVERIFY(!first().hasProperty(QTextFormat::FontSizeAdjustment));

        // A highlight on its first words keeps its paint through that.
        const int index = backend.addHighlight(0, 11, "Plain words", "yellow");
        backend.setHighlightNote(index, "A note");
        QTRY_VERIFY(first().background().style() != Qt::NoBrush);
        QMetaObject::invokeMethod(prose, "typeset");
        QVERIFY(first().background().style() != Qt::NoBrush);

        QRectF letter;
        QMetaObject::invokeMethod(prose, "positionToRectangle", Q_RETURN_ARG(QRectF, letter), Q_ARG(int, 3));
        const QPoint onWords = prose->mapToScene(letter.center()).toPoint();
        QTest::mouseMove(window, onWords + QPoint(0, 80));
        QTest::mouseMove(window, onWords);
        QObject *note = window->findChild<QObject *>("note");
        QVERIFY(note);
        QTRY_VERIFY(note->property("visible").toBool());
        QVERIFY(note->property("peek").toBool());
        QTest::mouseClick(window, Qt::LeftButton, {}, onWords);
        QObject *bar = window->findChild<QObject *>("selectionBar");
        QVERIFY(bar);
        QTRY_VERIFY(bar->property("visible").toBool());
        QTRY_VERIFY(!note->property("visible").toBool());
        // Another book opened meanwhile, as from a terminal, puts the bar away.
        backend.openFile(files.filePath("story.md"));
        QTRY_VERIFY(prose->property("text").toString().contains("Story"));
        QTRY_VERIFY(!bar->property("visible").toBool());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowShowsAChaptersImagesAfterAJump() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        // The second chapter's picture is first asked for after the jump to it.
        backend.openFile(writeEpub(files.path()));
        QTRY_VERIFY(backend.isOpen());
        backend.goTo(1);
        auto *prose = item(window->contentItem(), "prose");
        QVERIFY(prose);
        const QUrl wide(Book::resourceUrl(backend.bookId(), "OEBPS/images/wide.png"));
        QTRY_VERIFY(prose->property("text").toString().contains(wide.toString()));
        auto *document = prose->property("textDocument").value<QQuickTextDocument *>();
        QVERIFY(document);
        const QVariant image = document->textDocument()->resource(QTextDocument::ImageResource, wide);
        QVERIFY(image.isValid());
        QCOMPARE(image.value<QImage>().width(), 2000);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    // Qt draws only the part of a long chapter that's in view, and began a
    // short chapter that followed from where that part had started: its page
    // stood empty. The words are there whichever chapter was left, and
    // however far into it.
    void windowDrawsAShortChapterAfterALongOne() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        window->resize(900, 600);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        QByteArray book = "# Long\n\n";
        for (int i = 0; i < 400; ++i)
            book += "Paragraph " + QByteArray::number(i) + " of a chapter long enough that only a part of it is drawn at once.\n\n";
        book += "# Short\n\nOnly a few words stand on this page.\n";
        writeText(files.filePath("two.md"), book);
        backend.openFile(files.filePath("two.md"));
        QTRY_VERIFY(backend.isOpen());
        auto *prose = item(window->contentItem(), "prose");
        auto *view = item(window->contentItem(), "view");
        QVERIFY(prose && view);
        QTRY_VERIFY(prose->property("length").toInt() > 10000);

        // How much of the page is ink: the text's color where its lines stand.
        const auto ink = [&] {
            const QImage page = window->grabWindow();
            const QColor paper = theme.background();
            const QRectF area = prose->mapRectToScene(prose->boundingRect()).intersected(view->mapRectToScene(view->boundingRect()));
            const qreal scale = page.devicePixelRatio();
            int marks = 0;
            for (int y = int(area.top() * scale); y < int(area.bottom() * scale) && y < page.height(); y += 2)
                for (int x = int(area.left() * scale); x < int(area.right() * scale) && x < page.width(); x += 2)
                    if (qAbs(page.pixelColor(x, y).lightness() - paper.lightness()) > 60)
                        ++marks;
            return marks;
        };
        QTRY_VERIFY(ink() > 200);

        // Deep into the long chapter, and drawn there.
        QTRY_VERIFY(window->property("pageTops").toList().size() > 12);
        view->setProperty("contentY", window->property("pageTops").toList().at(12));
        QVERIFY(view->property("contentY").toDouble() > 3000);
        QTRY_VERIFY(ink() > 200);

        // Then the short one, as the contents or a note would go to it.
        backend.goTo(1);
        QTRY_VERIFY(prose->property("text").toString().contains("Only a few words"));
        QTRY_COMPARE(view->property("contentY").toDouble(), 0.0);
        // Looked at once, when its frames have been drawn: asked again and
        // again, the page would be drawn in the end by the asking.
        QTest::qWait(300);
        QVERIFY(ink() > 200);
    }

    // A chapter set in a table, as plays often are: Qt took the pages after
    // the one a book was reopened at for drawn, and they came up blank.
    void windowDrawsEveryPageOfATable() {
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        window->resize(900, 600);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTRY_VERIFY(window->property("settled").toBool());
        backend.setTransition("none");

        QByteArray rows;
        for (int i = 0; i < 300; ++i)
            rows += "<tr><td>" + QByteArray::number(i) + "</td><td><p>A speech long enough to run over more than one line of the "
                    "page, as they do when somebody in a play has a great deal to say.</p></td></tr>";
        backend.openFile(writeChapterEpub(files.filePath("play.epub"), "<table>" + rows + "</table>"));
        QTRY_VERIFY(backend.isOpen());
        auto *prose = item(window->contentItem(), "prose");
        auto *view = item(window->contentItem(), "view");
        QVERIFY(prose && view);
        QTRY_VERIFY(prose->property("length").toInt() > 10000);

        // How much of the page is ink: the text's color where its lines stand.
        const auto inkOf = [&](QQuickItem *text) {
            const QImage page = window->grabWindow();
            const QColor paper = theme.background();
            const QRectF area = text->mapRectToScene(text->boundingRect()).intersected(view->mapRectToScene(view->boundingRect()));
            const qreal scale = page.devicePixelRatio();
            int marks = 0;
            for (int y = int(area.top() * scale); y < int(area.bottom() * scale) && y < page.height(); y += 2)
                for (int x = int(area.left() * scale); x < int(area.right() * scale) && x < page.width(); x += 2)
                    if (qAbs(page.pixelColor(x, y).lightness() - paper.lightness()) > 60)
                        ++marks;
            return marks;
        };
        const auto ink = [&] { return inkOf(prose); };
        QTRY_VERIFY(ink() > 1000);

        backend.setPosition(0.5);
        QMetaObject::invokeMethod(window, "restore");
        QTRY_VERIFY(view->property("contentY").toDouble() > 3000);
        QTest::qWait(100);
        QVERIFY(ink() > 1000);
        for (const char *turn : {"forward", "forward", "forward", "backward", "backward", "backward", "backward", "backward"}) {
            const double from = view->property("contentY").toDouble();
            QMetaObject::invokeMethod(window, turn);
            QVERIFY(view->property("contentY").toDouble() != from);
            QTest::qWait(100);
            QVERIFY2(ink() > 1000, turn);
        }

        // Open at two, so is the page beside it: turned to, jumped to, and in
        // the book opened again partway.
        auto *facingPage = item(window->contentItem(), "facingPage");
        QVERIFY(facingPage);
        window->resize(1400, 600);
        backend.setFacingPages(true);
        QTRY_VERIFY(facingPage->isVisible());
        const QString path = files.filePath("play.epub");
        for (const char *turn : {"", "forward", "forward", "jump", "backward", "backward", "reopen", "forward", "backward", "backward"}) {
            if (turn == QByteArray("jump")) {
                backend.setPosition(0.8);
                QMetaObject::invokeMethod(window, "restore");
            } else if (turn == QByteArray("reopen")) {
                backend.close();
                QTRY_VERIFY(!backend.isOpen());
                backend.openFile(path);
                QTRY_VERIFY(backend.isOpen());
                QTRY_VERIFY(facingPage->isVisible() && view->property("contentY").toDouble() > 3000);
            } else if (*turn) {
                QMetaObject::invokeMethod(window, turn);
            }
            QTest::qWait(100);
            QVERIFY2(ink() > 1000, turn);
            QVERIFY2(inkOf(facingPage) > 1000, turn);
        }
    }

    // On a shelf, Space held takes a book out from the first moment, and
    // again once a book's been opened and put away: the library has the keys
    // whenever it's shown, not the window.
    void windowHoldsABookOutAtOnce() {
        QTemporaryDir dir, books;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        writeText(books.filePath("one.md"), "# One\nText.\n");
        writeText(books.filePath("two.md"), "# Two\nText.\n");
        backend.setFolders({books.path()});
        backend.setLibraryView("shelf");
        backend.setTransition("none");

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        auto *bookshelf = item(window->contentItem(), "bookshelf");
        QTRY_VERIFY(bookshelf->isVisible());

        QTest::keyPress(window, Qt::Key_Space);
        QCOMPARE(bookshelf->property("peeking").toInt(), bookshelf->property("currentIndex").toInt());
        QTest::keyRelease(window, Qt::Key_Space);
        QCOMPARE(bookshelf->property("peeking").toInt(), -1);

        backend.openFile(books.filePath("one.md"));
        QTRY_VERIFY(backend.isOpen());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!backend.isOpen());
        QTRY_VERIFY(window->property("browsing").toBool());
        QTest::keyPress(window, Qt::Key_Space);
        QCOMPARE(bookshelf->property("peeking").toInt(), bookshelf->property("currentIndex").toInt());
        QTest::keyRelease(window, Qt::Key_Space);
        QCOMPARE(bookshelf->property("peeking").toInt(), -1);
    }

    void windowPutsABookBackOnItsShelf() {
        QTemporaryDir dir, books;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        writeText(books.filePath("one.md"), "# One\nText.\n");
        writeText(books.filePath("two.md"), "# Two\nText.\n");
        writeText(books.filePath("three.md"), "# Two\nAgain.\n");
        backend.setFolders({books.path()});
        backend.setLibraryView("shelf");
        backend.setLibrarySort("title");
        backend.setTransition("slide");

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        auto *bookshelf = item(window->contentItem(), "bookshelf");
        auto *opening = item(window->contentItem(), "opening");
        QTRY_COMPARE(bookshelf->property("count").toInt(), 3);

        // Only books of the same title and author are told apart by file.
        const auto shares = [&](const QString &file) {
            QVariant result;
            for (const QVariant &book : backend.library())
                if (book.toMap().value("fileName").toString() == file)
                    QMetaObject::invokeMethod(window, "sharesTitle", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, book));
            return result.toBool();
        };
        // Once their titles have been read from the files, a moment after they're listed.
        QTRY_VERIFY(shares("two.md"));
        QVERIFY(shares("three.md"));
        QVERIFY(!shares("one.md"));

        // Filtering from the end of the shelf must leave a visible selection.
        // Don't refill the case behind the book while it's flying out of it.
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 2);
        QTest::keyClick(window, Qt::Key_Home);
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 0);
        QTest::keyClick(window, Qt::Key_End);
        QTest::keyClick(window, Qt::Key_Slash);
        auto *search = item(window->contentItem(), "shelfSearch");
        QTRY_VERIFY(search->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_T);
        QTRY_COMPARE(bookshelf->property("count").toInt(), 2);
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 1);
        const QString chosen = window->property("shelf").toList()[1].toMap().value("path").toString();

        // Opened from the shelf and closed, the book goes back to it, chosen.
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(opening->property("running").toBool());
        QCOMPARE(bookshelf->property("count").toInt(), 2);
        QCOMPARE(opening->property("book").toMap().value("path").toString(), chosen);
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.property("path").toString(), chosen);
        QTRY_COMPARE(bookshelf->property("count").toInt(), 3);
        QVERIFY(search->property("text").toString().isEmpty());
        QTRY_VERIFY(!opening->property("running").toBool());
        const QString path = backend.property("path").toString();
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(opening->property("running").toBool());
        QTRY_VERIFY(!backend.isOpen());
        QTRY_VERIFY(!opening->property("running").toBool());
        const QVariantList shelf = window->property("shelf").toList();
        const int at = bookshelf->property("currentIndex").toInt();
        QCOMPARE(shelf.value(at).toMap().value("path").toString(), path);
        QTRY_VERIFY(window->property("browsing").toBool());

        // Open a book directly from its preview. Letting go of Space
        // during the handoff mustn't drop it back on the shelf.
        QTest::keyPress(window, Qt::Key_Space);
        QCOMPARE(bookshelf->property("peeking").toInt(), at);
        QTest::keyClick(window, Qt::Key_Return);
        QTest::keyRelease(window, Qt::Key_Space);
        // Off once its spine is pictured, a frame or so.
        QTRY_VERIFY(opening->property("running").toBool());
        QVERIFY(bookshelf->property("takingPreview").toBool());
        // Esc while it's still opening isn't lost: open, it goes back.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(opening->property("closing").toBool());
        QTRY_VERIFY(!opening->property("running").toBool());
        QVERIFY(!bookshelf->property("takingPreview").toBool());
        QVERIFY(!backend.isOpen());

        // From the covers and the list, the book is carried as from the
        // shelf, and goes back to its place there, chosen.
        for (const char *view : {"grid", "list"}) {
            backend.setLibraryView(view);
            auto *shown = item(window->contentItem(), qstrcmp(view, "grid") == 0 ? "shelf" : "shelfList");
            QTRY_VERIFY(shown->isVisible());
            shown->setProperty("currentIndex", 1);
            QTest::keyClick(window, Qt::Key_Return);
            QVERIFY2(opening->property("running").toBool(), view);
            QTRY_VERIFY(backend.isOpen());
            QTRY_VERIFY(!opening->property("running").toBool());
            const QString opened = backend.property("path").toString();
            QTest::keyClick(window, Qt::Key_Escape);
            QVERIFY2(opening->property("running").toBool(), view);
            QTRY_VERIFY(!opening->property("running").toBool());
            const QVariantList books = window->property("shelf").toList();
            QCOMPARE(books.value(shown->property("currentIndex").toInt()).toMap().value("path").toString(), opened);
        }
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowShowsOneTypeAtATime() {
        QTemporaryDir dir, books;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        writeText(books.filePath("one.md"), "# One\nText.\n");
        writeText(books.filePath("two.md"), "# Two\nText.\n");
        backend.setFolders({books.path()});
        backend.setLibraryView("shelf");

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        auto *bookshelf = item(window->contentItem(), "bookshelf");
        auto *menu = window->findChild<QObject *>("sortMenu");
        QVERIFY(menu);
        const auto shown = [&] { return window->property("shelf").toList().size(); };
        const auto types = [&] { return window->property("shownTypes").toStringList(); };
        const auto toggle = [&](const QString &type) { QMetaObject::invokeMethod(window, "toggleType", Q_ARG(QVariant, type)); };
        // The menu's rows: the orders, and a row a type when there is a choice.
        const auto rows = [&] { return menu->property("count").toInt(); };
        QTRY_COMPARE(bookshelf->property("count").toInt(), 2);

        // Documents alone: no types to choose, and T does nothing.
        const int before = rows();
        QTest::keyClick(window, Qt::Key_T);
        QCOMPARE(backend.libraryHidden(), QStringList());

        // A book beside them, and there is a choice, in the order's menu.
        writeChapterEpub(books.filePath("novel.epub"), "<p>Once.</p>", {}, "Novel");
        QTRY_COMPARE(bookshelf->property("count").toInt(), 3);
        QTRY_COMPARE(rows(), before + 2);
        // The bar is as it was without them: the order still at its end.
        QTest::keyClick(window, Qt::Key_Slash);
        auto *order = item(window->contentItem(), "shelfOrder");
        auto *bar = item(window->contentItem(), "shelfFindBar");
        QTRY_VERIFY(bar->isVisible());
        backend.setLibraryHidden({"documents"});
        auto *status = item(bar, "shelfFindStatus");
        auto *filters = item(bar, "shelfFilters");
        QVERIFY(status && filters && order);
        QTest::keyClick(window, Qt::Key_E);
        QTRY_COMPARE(status->property("text").toString(), QString("1 book"));
        const auto rect = [bar](QQuickItem *child) { return child->mapRectToItem(bar, child->boundingRect()); };
        for (int width : {1300, 1000, 900, 760, 700, 560}) {
            window->setWidth(width);
            QTRY_COMPARE(int(bar->width()), width);
            for (auto *part : {status, filters, order}) {
                QTRY_VERIFY(part->isVisible() && part->width() >= part->implicitWidth() - 1);
                QTRY_VERIFY(bar->boundingRect().contains(rect(part)));
            }
            QTRY_VERIFY(!rect(status).intersects(rect(filters)) && !rect(filters).intersects(rect(order)));
            if (width == 560)
                QTRY_VERIFY(rect(status).bottom() <= rect(filters).top());
        }
        QTest::keyClick(window, Qt::Key_X);
        QTRY_COMPARE(status->property("text").toString(), QString("No matches"));
        QTRY_VERIFY(status->width() >= status->implicitWidth() - 1);
        auto *clear = item(window->contentItem(), "clearShelfFilters");
        QVERIFY(clear);
        QTRY_VERIFY(clear->isVisible() && clear->width() > 0);
        QTest::mouseClick(window, Qt::LeftButton, {}, clear->mapToScene(clear->boundingRect().center()).toPoint());
        QTRY_COMPARE(shown(), 3);
        QCOMPARE(backend.libraryHidden(), QStringList());
        QCOMPARE(backend.libraryFilter(), QString("all"));
        QTRY_VERIFY(!clear->isVisible());
        window->setWidth(1300);
        backend.setLibraryHidden({});
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!bar->isVisible());

        // A type is hidden and shown again, as the menu's rows do; the last
        // one shown stays.
        toggle("documents");
        QCOMPARE(backend.libraryHidden(), QStringList({"documents"}));
        QCOMPARE(shown(), 1);
        toggle("books");
        QCOMPARE(types(), QStringList({"books"}));
        QCOMPARE(shown(), 1);
        toggle("documents");
        QCOMPARE(backend.libraryHidden(), QStringList());
        QCOMPARE(shown(), 3);

        // T shows each type the library holds alone, and round to all.
        QTest::keyClick(window, Qt::Key_T);
        QCOMPARE(types(), QStringList({"books"}));
        QCOMPARE(shown(), 1);
        QTRY_COMPARE(bookshelf->property("count").toInt(), 1);
        // The shelf itself says nothing of it: no tag in its corner.
        QVERIFY(!item(window->contentItem(), "shelfShowingTag"));
        QCOMPARE(window->property("showingName").toString(), QString("Books"));
        QTest::keyClick(window, Qt::Key_T);
        QCOMPARE(types(), QStringList({"documents"}));
        QCOMPARE(shown(), 2);
        // With a filter too, both must hold, and both are named.
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(backend.libraryFilter(), QString("reading"));
        QCOMPARE(shown(), 0);
        QCOMPARE(window->property("showingName").toString(), QString("Documents · Reading"));
        QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(shown(), 2);
        QTest::keyClick(window, Qt::Key_T);
        QCOMPARE(backend.libraryHidden(), QStringList());
        QCOMPARE(shown(), 3);

        // A type the library doesn't hold stays hidden through all of it,
        // and hides nothing here.
        backend.setLibraryHidden({"comics"});
        QCOMPARE(shown(), 3);
        QVERIFY(!window->property("typesHidden").toBool());
        QTest::keyClick(window, Qt::Key_T);
        QCOMPARE(backend.libraryHidden(), QStringList({"comics", "documents"}));

        // Every type it holds hidden shows every book, not an empty shelf
        // with no way out; so does the last of two types going.
        backend.setLibraryHidden({"books", "documents"});
        QCOMPARE(shown(), 3);
        backend.setLibraryHidden({"documents"});
        QCOMPARE(shown(), 1);
        backend.forgetPath(books.filePath("novel.epub"));
        QCOMPARE(shown(), 2);
        QVERIFY(!window->property("typesHidden").toBool());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowShelfShowsMoreOrFewerShelves() {
        QTemporaryDir dir, books;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        for (int i = 0; i < 120; ++i)
            writeText(books.filePath(QString("book%1.md").arg(i, 3, 10, QChar('0'))),
                      QString("# Book %1\nText.\n").arg(i, 3, 10, QChar('0')).toUtf8());
        backend.setFolders({books.path()});
        backend.setLibraryView("shelf");
        backend.setLibrarySort("title");

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        window->resize(900, 700);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        auto *bookshelf = item(window->contentItem(), "bookshelf");
        QTRY_COMPARE(bookshelf->property("count").toInt(), 120);
        QTRY_VERIFY(bookshelf->property("lastRow").toInt() > 0);
        // Each read for its title, so the shelf stands still: a hundred and
        // twenty of them, which on a busy machine takes more than a moment.
        QTRY_VERIFY_WITH_TIMEOUT(std::all_of(backend.library().cbegin(), backend.library().cend(), [](const QVariant &book) {
            return book.toMap().value("title").toString().startsWith("Book ");
        }), 15000);

        // Where a book stands on the shelf, in the window.
        const auto centre = [&](int index) {
            const int was = bookshelf->property("currentIndex").toInt();
            bookshelf->setProperty("currentIndex", index);
            QQuickItem *slot = nullptr;
            QMetaObject::invokeMethod(bookshelf, "currentBook", Q_RETURN_ARG(QQuickItem *, slot));
            bookshelf->setProperty("currentIndex", was);
            return slot ? slot->mapToScene(QPointF(slot->width() / 2, slot->height() / 2)).toPoint() : QPoint();
        };

        // Z steps back until every shelf is in view: the case drawn smaller,
        // filling the window still, with nowhere left to scroll to.
        // Its shelves fill the window exactly, however large they're drawn.
        const auto filled = [&] {
            return qAbs(bookshelf->width() - window->width()) < 0.01
                && qAbs(bookshelf->property("perView").toInt() * bookshelf->property("rowHeight").toDouble() - window->height()) < 0.01;
        };
        const auto size = [&] { return bookshelf->property("unit").toDouble(); };
        const QPointF middle(window->width() / 2.0, window->height() / 2.0);
        QTest::keyClick(window, Qt::Key_Z);
        QTRY_VERIFY(window->property("overview").toBool());
        QVERIFY(size() < 1);
        QTRY_COMPARE(bookshelf->property("lastRow").toInt(), 0);
        QVERIFY(filled());
        // A book clicked there is chosen and gone up to, not opened: its
        // shelf in view, the view resting on a board.
        QTest::mouseClick(window, Qt::LeftButton, {}, centre(119));
        QTRY_VERIFY(!window->property("overview").toBool());
        QCOMPARE(size(), 1.0);
        QVERIFY(filled());
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 119);
        QTRY_VERIFY(bookshelf->property("contentY").toDouble() > 0);
        const double shelves = bookshelf->property("contentY").toDouble() / bookshelf->property("rowHeight").toDouble();
        QCOMPARE(shelves, double(qRound(shelves)));
        QVERIFY(QRectF(0, 0, window->width(), window->height()).contains(centre(119)));
        QVERIFY(!backend.isOpen());
        // Escape comes back from it too, and Enter there as a click does.
        QTest::keyClick(window, Qt::Key_Z);
        QTRY_VERIFY(window->property("overview").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!window->property("overview").toBool());
        QTest::keyClick(window, Qt::Key_Z);
        QTRY_VERIFY(window->property("overview").toBool());
        bookshelf->setProperty("currentIndex", 0);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!window->property("overview").toBool());
        QTRY_COMPARE(bookshelf->property("contentY").toDouble(), 0.0);
        QVERIFY(!backend.isOpen());
        // The window resized from further back, the case fills it still,
        // every shelf in view.
        QTest::keyClick(window, Qt::Key_Z);
        QTRY_VERIFY(window->property("far").toBool());
        for (const QSize &size : {QSize(1100, 620), QSize(760, 760), QSize(900, 700)}) {
            window->resize(size);
            QTRY_COMPARE(window->size(), size);
            QTRY_VERIFY(filled());
            QTRY_COMPARE(bookshelf->property("lastRow").toInt(), 0);
        }
        // A search that leaves books enough to see up close shows them so,
        // and Enter opens the one found at once.
        auto *search = item(window->contentItem(), "shelfSearch");
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(search->hasActiveFocus());
        for (const QChar c : QString("Book 007"))
            QTest::keyClick(window, c.toLatin1());
        QTRY_COMPARE(bookshelf->property("count").toInt(), 1);
        QVERIFY(!window->property("far").toBool());
        QCOMPARE(size(), 1.0);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.property("path").toString(), books.filePath("book007.md"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!backend.isOpen());
        QVERIFY(!window->property("overview").toBool());
        bookshelf->setProperty("currentIndex", 0);
        QMetaObject::invokeMethod(bookshelf, "showNow", Q_ARG(QVariant, 0));
        QTRY_COMPARE(bookshelf->property("contentY").toDouble(), 0.0);

        // - shows a shelf more at once, the case drawn smaller and filling
        // the window still, until every shelf is in view; + a shelf fewer,
        // down to one; 0 as many as stand there at the books' usual size.
        // Kept, but for the usual, which goes by the window.
        const auto perView = [&] { return bookshelf->property("perView").toInt(); };
        QCOMPARE(perView(), 3);
        QTest::keyClick(window, Qt::Key_Minus);
        QCOMPARE(backend.shelfHeight(), 175.0);
        QTRY_COMPARE(perView(), 4);
        QVERIFY(size() < 1);
        QVERIFY(filled());
        QCOMPARE(window->property("toast").toString(), QString("4 shelves"));
        QTRY_COMPARE(bookshelf->property("lastRow").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Minus);
        QCOMPARE(backend.shelfHeight(), 175.0);
        QCOMPARE(window->property("toast").toString(), QString("Every shelf is in view"));
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(backend.shelfHeight(), 0.0);
        QTRY_COMPARE(perView(), 3);
        QCOMPARE(size(), 1.0);
        for (int shelves : {2, 1}) {
            QTest::keyClick(window, Qt::Key_Plus);
            QCOMPARE(backend.shelfHeight(), 700.0 / shelves);
            QTRY_COMPARE(perView(), shelves);
            QVERIFY(size() > 1);
            QVERIFY(filled());
        }
        QCOMPARE(window->property("toast").toString(), QString("1 shelf"));
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(backend.shelfHeight(), 700.0);
        // It's the books' size that's kept, not a count: a taller window
        // shows a shelf more of books as large, and the same window the same.
        QCOMPARE(perView(), 1);
        window->resize(900, 1400);
        QTRY_COMPARE(perView(), 2);
        QVERIFY(filled());
        QCOMPARE(backend.shelfHeight(), 700.0);
        window->resize(900, 700);
        QTRY_COMPARE(perView(), 1);
        QTRY_VERIFY(filled());
        // From one shelf, Z still shows them all, and goes back to the one.
        QTest::keyClick(window, Qt::Key_Z);
        QTRY_VERIFY(window->property("far").toBool());
        QTRY_COMPARE(bookshelf->property("lastRow").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Z);
        QTRY_VERIFY(!window->property("far").toBool());
        QTRY_COMPARE(perView(), 1);
        QTest::keyClick(window, Qt::Key_0);
        QCOMPARE(backend.shelfHeight(), 0.0);
        QTRY_COMPARE(perView(), 3);
        QCOMPARE(size(), 1.0);
        QTRY_COMPARE(bookshelf->property("contentY").toDouble(), 0.0);

        // With pages set to turn, the books go to their new places and sizes
        // each on its own rather than all at once, and end where they would
        // have. Ctrl and the wheel step it too.
        const QString turn = backend.transition();
        backend.setTransition("fade");
        const auto still = [&] { return !bookshelf->property("resizingBooks").toBool(); };
        QTest::keyClick(window, Qt::Key_Minus);
        QTRY_COMPARE(backend.shelfHeight(), 175.0);
        QVERIFY(!still());
        QTRY_VERIFY_WITH_TIMEOUT(still(), 3000);
        {
            // Each book where its place says, at its size, once landed.
            QQuickItem *slot = nullptr;
            QMetaObject::invokeMethod(bookshelf, "currentBook", Q_RETURN_ARG(QQuickItem *, slot));
            QVERIFY(slot);
            const QVariantMap place = slot->property("place").toMap();
            QTRY_COMPARE(slot->height(), slot->property("place").toMap().value("h").toDouble());
            QCOMPARE(slot->width(), slot->property("place").toMap().value("span").toDouble());
            QTRY_VERIFY(!bookshelf->property("landing").toBool());
        }
        QTRY_COMPARE(perView(), 4);
        QVERIFY(filled());
        QWheelEvent nearer(middle, window->mapToGlobal(middle), QPoint(), QPoint(0, 120), Qt::NoButton,
                           Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &nearer);
        QTRY_COMPARE(backend.shelfHeight(), 0.0);
        QTRY_VERIFY(still());
        QCOMPARE(size(), 1.0);
        QCOMPARE(bookshelf->property("contentY").toDouble(), 0.0);
        QTest::keyClick(window, Qt::Key_Z);
        QTRY_VERIFY(window->property("far").toBool());
        QTRY_VERIFY(still());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!window->property("overview").toBool());
        QTRY_VERIFY(still());
        QTRY_COMPARE(bookshelf->property("contentY").toDouble(), 0.0);
        {
            // Asked again part way, it goes on from where it is: a shelf no
            // taller or shorter for the asking, and the books as they end.
            const auto row = [&] { return bookshelf->property("rowHeight").toDouble(); };
            const double usual = row();
            // Caught part way, which a busy machine can miss: then again.
            double partWay = 0;
            for (int attempt = 0; attempt < 8 && partWay == 0; ++attempt) {
                QTest::keyClick(window, Qt::Key_Minus);
                while (!still() && row() >= usual * 0.95)
                    QTest::qWait(1);
                if (!still() && row() > usual * 0.8) {
                    partWay = row();
                    break;
                }
                QTRY_VERIFY(still());
                QTest::keyClick(window, Qt::Key_0);
                QTRY_COMPARE(backend.shelfHeight(), 0.0);
                QTRY_VERIFY(still());
                QTRY_COMPARE(row(), usual);
            }
            QVERIFY(partWay > 0);
            QTest::keyClick(window, Qt::Key_Plus);
            // Not at once as tall as it will be, which is where starting
            // again from the first height would put it.
            QVERIFY(still() || row() < usual - 0.5);
            while (!still()) {
                QTest::qWait(5);
                QVERIFY(row() <= usual + 0.01);
            }
            QCOMPARE(backend.shelfHeight(), 0.0);
            QCOMPARE(size(), 1.0);
            QCOMPARE(row(), usual);
            QTRY_COMPARE(bookshelf->property("contentY").toDouble(), 0.0);
            QQuickItem *slot = nullptr;
            QMetaObject::invokeMethod(bookshelf, "currentBook", Q_RETURN_ARG(QQuickItem *, slot));
            QVERIFY(slot);
            QTRY_COMPARE(slot->height(), slot->property("place").toMap().value("h").toDouble());
            QTRY_VERIFY(!bookshelf->property("landing").toBool());
        }
        {
            // A pinch on a touchpad, as the window gets it: fingers apart
            // for a shelf fewer, each good part of it, and together for more.
            QPointingDevice pad("pad", 77, QInputDevice::DeviceType::TouchPad, QPointingDevice::PointerType::Finger,
                                QInputDevice::Capability::Position | QInputDevice::Capability::PixelScroll, 4, 1);
            const auto pinch = [&](Qt::NativeGestureType type, double value) {
                QNativeGestureEvent event(type, &pad, 2, middle, middle, window->mapToGlobal(middle), value, QPointF());
                QCoreApplication::sendEvent(window, &event);
                QCoreApplication::processEvents();
            };
            QCOMPARE(perView(), 3);
            pinch(Qt::BeginNativeGesture, 0);
            for (int i = 0; i < 4; ++i)
                pinch(Qt::ZoomNativeGesture, 0.1);
            QTRY_COMPARE(backend.shelfHeight(), 350.0);
            for (int i = 0; i < 20; ++i)
                pinch(Qt::ZoomNativeGesture, 0.1);
            pinch(Qt::EndNativeGesture, 0);
            QTRY_COMPARE(backend.shelfHeight(), 700.0);
            QTRY_VERIFY(still());
            QCOMPARE(perView(), 1);
            pinch(Qt::BeginNativeGesture, 0);
            for (int i = 0; i < 3; ++i)
                pinch(Qt::ZoomNativeGesture, -0.1);
            pinch(Qt::EndNativeGesture, 0);
            QTRY_COMPARE(backend.shelfHeight(), 350.0);
            QTRY_VERIFY(still());
            QTest::keyClick(window, Qt::Key_0);
            QTRY_COMPARE(backend.shelfHeight(), 0.0);
            QTRY_VERIFY(still());
            QTRY_VERIFY(!bookshelf->property("landing").toBool());
        }
        {
            // A double click from further back goes up to its book and no
            // more: its second click, with the books on their way under it,
            // opens none of them.
            QTest::keyClick(window, Qt::Key_Z);
            QTRY_VERIFY(window->property("far").toBool());
            QTRY_VERIFY(still());
            QQuickItem *slot = nullptr;
            QMetaObject::invokeMethod(bookshelf, "currentBook", Q_RETURN_ARG(QQuickItem *, slot));
            QVERIFY(slot);
            const QPoint on = slot->mapToScene(QPointF(slot->width() / 2, slot->height() / 2)).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, on);
            QVERIFY(!still());
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, on);
            QTRY_VERIFY(still());
            QTest::qWait(1200);
            QVERIFY(!backend.isOpen());
            QVERIFY(!window->property("overview").toBool());
        }
        backend.setTransition(turn);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowShelfWorksByMouseAlone() {
        QTemporaryDir dir, books;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        for (int i = 0; i < 120; ++i)
            writeText(books.filePath(QString("book%1.md").arg(i, 3, 10, QChar('0'))),
                      QString("# Book %1\nText.\n").arg(i, 3, 10, QChar('0')).toUtf8());
        backend.setFolders({books.path()});
        backend.setLibraryView("shelf");
        backend.setLibrarySort("title");

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        window->resize(900, 700);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        auto *bookshelf = item(window->contentItem(), "bookshelf");
        QTRY_COMPARE(bookshelf->property("count").toInt(), 120);
        QTRY_VERIFY(bookshelf->property("lastRow").toInt() > 0);
        // Each read for its title, so the shelf stands still: a hundred and
        // twenty of them, which on a busy machine takes more than a moment.
        QTRY_VERIFY_WITH_TIMEOUT(std::all_of(backend.library().cbegin(), backend.library().cend(), [](const QVariant &book) {
            return book.toMap().value("title").toString().startsWith("Book ");
        }), 15000);

        // Where a book stands on the shelf, in the window.
        const auto centre = [&](int index) {
            const int was = bookshelf->property("currentIndex").toInt();
            bookshelf->setProperty("currentIndex", index);
            QQuickItem *slot = nullptr;
            QMetaObject::invokeMethod(bookshelf, "currentBook", Q_RETURN_ARG(QQuickItem *, slot));
            bookshelf->setProperty("currentIndex", was);
            return slot ? slot->mapToScene(QPointF(slot->width() / 2, slot->height() / 2)).toPoint() : QPoint();
        };

        // A pointer lifts the spine without bringing up the keyboard caption.
        const QPoint third = centre(2);
        auto *caption = item(window->contentItem(), "shelfCaption");
        QVERIFY(caption);
        QTest::mouseMove(window, third);
        QTRY_COMPARE(bookshelf->property("pointed").toInt(), 2);
        QVERIFY(!caption->isVisible());
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 0);
        QTest::mouseMove(window, QPoint(window->width() - 4, 6));
        QTRY_VERIFY(!caption->isVisible());

        // Held, a book comes out to be looked at, chosen, and goes back when
        // let go, unopened.
        QTest::mousePress(window, Qt::LeftButton, {}, third);
        QTRY_COMPARE(bookshelf->property("peeking").toInt(), 2);
        QVERIFY(!caption->isVisible());
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 2);
        QTest::mouseRelease(window, Qt::LeftButton, {}, third);
        QTRY_COMPARE(bookshelf->property("peeking").toInt(), -1);
        QVERIFY(!backend.isOpen());

        // Scrolling past a still pointer shouldn't take the name away
        // from the book chosen by keyboard.
        QTest::mouseMove(window, third + QPoint(1, 0));
        QTRY_COMPARE(bookshelf->property("pointed").toInt(), 2);
        QTest::keyClick(window, Qt::Key_End);
        QTRY_COMPARE(bookshelf->property("currentIndex").toInt(), 119);
        QTRY_VERIFY(bookshelf->property("contentY").toDouble() > 0);
        QTRY_VERIFY(caption->isVisible());
        QCOMPARE(caption->property("text").toString(), "Book 119");
        auto *panel = caption->parentItem();
        const QPointF foot = panel->mapToScene(QPointF(panel->width() / 2, panel->height()));
        QVERIFY(qAbs(foot.x() - window->width() / 2.0) <= 1);
        QCOMPARE(foot.y(), window->height() - 12.0);
        QTest::keyClick(window, Qt::Key_PageUp);
        QVERIFY(bookshelf->property("currentIndex").toInt() < 119);
        QTest::keyClick(window, Qt::Key_Home);
        QTRY_COMPARE(bookshelf->property("currentIndex").toInt(), 0);
        QTRY_COMPARE(bookshelf->property("contentY").toDouble(), 0.0);
        QTRY_VERIFY(caption->isVisible());
        QCOMPARE(caption->property("text").toString(), "Book 000");

        // The wheel moves a shelf a notch, and back.
        const QPointF middle(window->width() / 2.0, window->height() / 2.0);
        QWheelEvent down(middle, window->mapToGlobal(middle), QPoint(), QPoint(0, -120), Qt::NoButton,
                         Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &down);
        const double rowHeight = bookshelf->property("rowHeight").toDouble();
        QTRY_COMPARE(bookshelf->property("contentY").toDouble(), rowHeight);
        QWheelEvent up(middle, window->mapToGlobal(middle), QPoint(), QPoint(0, 120), Qt::NoButton,
                       Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &up);
        QTRY_COMPARE(bookshelf->property("contentY").toDouble(), 0.0);

        // A right click on a book chooses it and shows its menu, which does
        // what its keys do: here, marks it finished.
        auto *menu = window->findChild<QObject *>("shelfMenu");
        QVERIFY(menu);
        QTest::mouseClick(window, Qt::RightButton, {}, centre(3));
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 3);
        QCOMPARE(menu->property("forBook").toBool(), true);
        QCOMPARE(bookshelf->property("peeking").toInt(), -1);
        // It opens beside the pointer, not under it: nothing in it is chosen yet.
        auto *menuItems = menu->property("contentItem").value<QQuickItem *>();
        QVERIFY(menuItems);
        QTRY_VERIFY(menu->property("opened").toBool());
        QVERIFY(bookshelf->mapToScene(QPointF(menu->property("x").toDouble(), 0)).x() > centre(3).x());
        QCOMPARE(menu->property("currentIndex").toInt(), -1);
        QObject *markFinished = nullptr;
        for (QObject *child : menu->findChildren<QObject *>())
            if (child->inherits("QQuickMenuItem") && child->property("text").toString() == "Mark as finished")
                markFinished = child;
        QVERIFY(markFinished);
        QMetaObject::invokeMethod(markFinished, "click");
        QTRY_VERIFY(!menu->property("visible").toBool());
        const auto entry = [&](const QString &name) {
            for (const QVariant &book : backend.library())
                if (book.toMap().value("path").toString() == books.filePath(name))
                    return book.toMap();
            return QVariantMap();
        };
        QVERIFY(entry("book003.md").value("finished").toBool());
        QVERIFY(!backend.isOpen());

        // On the wall past the last book in view, the shelf's own menu alone.
        const QPoint wall(window->width() - 6, 6);
        QTest::mouseClick(window, Qt::RightButton, {}, wall);
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(menu->property("forBook").toBool(), false);
        // With no room to the pointer's right, it opens to its left.
        QTRY_VERIFY(menu->property("opened").toBool());
        QVERIFY(menuItems->mapToScene(QPointF(menuItems->width(), 0)).x() < wall.x());
        QMetaObject::invokeMethod(menu, "close");
        QTRY_VERIFY(!menu->property("visible").toBool());

        // A click opens the book clicked.
        QTest::mouseClick(window, Qt::LeftButton, {}, centre(4));
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.property("path").toString(), books.filePath("book004.md"));
        // The way back is on the page, at its top: a click on it closes the book.
        auto *back = qobject_cast<QQuickItem *>(window->findChild<QObject *>("backToLibrary"));
        QVERIFY(back);
        QTRY_VERIFY(back->isVisible());
        QVERIFY(back->mapToScene(QPointF(0, 0)).y() < window->height() / 4);
        QTest::mouseClick(window, Qt::LeftButton, {}, back->mapToScene(QPointF(back->width() / 2, back->height() / 2)).toPoint());
        QTRY_VERIFY(!backend.isOpen());
        QTRY_VERIFY(!back->isVisible());
        // And the mouse's back button does the same.
        QTest::mouseClick(window, Qt::LeftButton, {}, centre(4));
        QTRY_VERIFY(backend.isOpen());
        QTest::mouseClick(window, Qt::BackButton, {}, QPoint(window->width() / 2, window->height() / 2));
        QTRY_VERIFY(!backend.isOpen());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void calibreListsWhatItCanRead() {
        QTemporaryDir folder;
        QVERIFY(writeCalibre(folder.path()));
        QList<Calibre::Item> items;
        // Read with its folder closed to writing, and left as it was.
        const auto state = [&] {
            QStringList all;
            QDirIterator it(folder.path(), QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QFileInfo info = it.nextFileInfo();
                all << info.filePath() + QString::number(info.size()) + info.lastModified().toString(Qt::ISODateWithMs);
            }
            all.sort();
            return all;
        };
        const QStringList before = state();
        QVERIFY(Calibre::read(folder.path(), &items));
        QCOMPARE(state(), before);
        // The one only in MOBI is left out.
        QCOMPARE(items.size(), 3);
        const Calibre::Item river = items[0], second = items[1];
        QCOMPARE(river.title, QString("The River"));
        QCOMPARE(river.author, QString("Ann Lee & Zed, Jr."));
        // The better of its two formats.
        QCOMPARE(river.path, folder.filePath("Ann Lee/River (1)/River - Ann Lee.md"));
        QVERIFY(river.exists);
        QCOMPARE(river.added, 1763342211000LL);
        QCOMPARE(river.cover, folder.filePath("Ann Lee/River (1)/cover.jpg"));
        QVERIFY(std::abs(river.aspect - 2.0 / 3) < 0.01);
        QVERIFY(river.series.isEmpty());
        QCOMPARE(second.series, QString("The Set"));
        QCOMPARE(second.seriesIndex, 2.0);
        QVERIFY(second.cover.isEmpty());
        // A folder without one has none made in it, and a broken one says so.
        QTemporaryDir empty;
        QVERIFY(!Calibre::isLibrary(empty.path()));
        QVERIFY(!Calibre::read(empty.path(), &items));
        QVERIFY(QDir(empty.path()).isEmpty());
        QVERIFY(write(empty.filePath("metadata.db"), "not a database at all, only words in a file"));
        QVERIFY(!Calibre::read(empty.path(), &items));
    }

    void calibreStaysInItsFolder() {
        // A database can name any file: one outside the library isn't listed.
        // A link in the library, as to another disk, is followed.
        QTemporaryDir dir;
        const QString folder = dir.filePath("library");
        QVERIFY(QDir().mkpath(folder) && QDir().mkpath(dir.filePath("outside")) && QDir().mkpath(dir.filePath("library-2")));
        QVERIFY(writeCalibre(folder));
        QVERIFY(write(dir.filePath("outside/secret.txt"), "Secret.\n") && write(dir.filePath("library-2/secret.txt"), "Secret.\n"));
        QVERIFY(QFile::copy(folder + "/Ann Lee/River (1)/cover.jpg", dir.filePath("outside/cover.jpg")));
        const auto titles = [&] {
            QList<Calibre::Item> items;
            QStringList out;
            if (Calibre::read(folder, &items))
                for (const Calibre::Item &item : items)
                    out << item.title;
            return out;
        };
        QCOMPARE(titles(), QStringList({"The River", "Second", "First"}));
        QVERIFY(calibreRuns(folder, {"UPDATE books SET path = '../outside' WHERE id = 2", "UPDATE data SET name = 'secret' WHERE book = 2"}));
        QCOMPARE(titles(), QStringList({"The River", "First"}));
        // Another folder whose name only begins as the library's does.
        QVERIFY(calibreRuns(folder, {"UPDATE books SET path = '../library-2' WHERE id = 2"}));
        QCOMPARE(titles(), QStringList({"The River", "First"}));
        QVERIFY(calibreRuns(folder, {"UPDATE books SET path = 'Bo' WHERE id = 2", "UPDATE data SET name = '../../outside/secret' WHERE book = 2"}));
        QCOMPARE(titles(), QStringList({"The River", "First"}));
        QVERIFY(QFile::link(dir.filePath("outside"), folder + "/Linked"));
        QVERIFY(calibreRuns(folder, {"UPDATE books SET path = 'Linked' WHERE id = 2", "UPDATE data SET name = 'secret' WHERE book = 2"}));
        QCOMPARE(titles(), QStringList({"The River", "Second", "First"}));
        // But not back out through it.
        QVERIFY(calibreRuns(folder, {"UPDATE books SET path = 'Linked/../../outside' WHERE id = 2"}));
        QCOMPARE(titles(), QStringList({"The River", "First"}));
        QVERIFY(QFile::remove(folder + "/Ann Lee/River (1)/cover.jpg"));
        QVERIFY(QFile::link(dir.filePath("outside/cover.jpg"), folder + "/Ann Lee/River (1)/cover.jpg"));
        QList<Calibre::Item> items;
        QVERIFY(Calibre::read(folder, &items));
        QCOMPARE(items[0].cover, folder + "/Ann Lee/River (1)/cover.jpg");
        // The library itself reached by a link is as good as any.
        QVERIFY(QFile::link(folder, dir.filePath("link")));
        QVERIFY(Calibre::read(dir.filePath("link"), &items));
        QCOMPARE(items.size(), 2);
        QCOMPARE(items[0].path, dir.filePath("link/Ann Lee/River (1)/River - Ann Lee.md"));
    }

    void calibreLeavesALogAlone() {
        // A database that keeps a log is read, with what's only in the log
        // so far, and no file is made or changed beside it.
        QTemporaryDir folder;
        QVERIFY(writeCalibre(folder.path()));
        const auto state = [&] {
            QStringList all;
            for (const QFileInfo &info : QDir(folder.path()).entryInfoList(QDir::Files | QDir::Hidden, QDir::Name))
                all << info.fileName() + QString::number(info.size()) + info.lastModified().toString(Qt::ISODateWithMs);
            return all;
        };
        const auto first = [&] {
            QList<Calibre::Item> items;
            return Calibre::read(folder.path(), &items) && !items.isEmpty() ? items[0].title : QString();
        };
        {
            QSqlDatabase database = QSqlDatabase::addDatabase("QSQLITE", "calibre-log");
            database.setDatabaseName(folder.filePath("metadata.db"));
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY(query.exec("PRAGMA journal_mode=WAL"));
            query.finish();
            QVERIFY(query.exec("UPDATE books SET title = 'In the log' WHERE id = 1"));
            QVERIFY(QFileInfo(folder.filePath("metadata.db-wal")).size() > 0);
            const QStringList before = state();
            QCOMPARE(first(), QString("In the log"));
            QCOMPARE(state(), before);
        }
        QSqlDatabase::removeDatabase("calibre-log");
        QVERIFY(!QFileInfo::exists(folder.filePath("metadata.db-wal")));
        const QStringList before = state();
        QCOMPARE(first(), QString("In the log"));
        QCOMPARE(state(), before);
    }

    void calibreFindsTheLibraryItOpens() {
        QTemporaryDir config, folder;
        QVERIFY(writeCalibre(folder.path()));
        qputenv("CALIBRE_CONFIG_DIRECTORY", config.path().toUtf8());
        const auto restore = qScopeGuard([] { qunsetenv("CALIBRE_CONFIG_DIRECTORY"); });
        QCOMPARE(Calibre::configuredFolder(), QString());
        QVERIFY(write(config.filePath("global.py.json"),
                      QJsonDocument(QJsonObject{{"library_path", folder.path()}}).toJson()));
        QCOMPARE(Calibre::configuredFolder(), folder.path());
        // Moved away since, it isn't offered.
        QVERIFY(QFile::remove(folder.filePath("metadata.db")));
        QCOMPARE(Calibre::configuredFolder(), QString());
    }

    void backendKeepsPlacesInCalibresBooks() {
        QTemporaryDir state, folder;
        FakePicker picker;
        QVERIFY(writeCalibre(folder.path()));
        const QString river = folder.filePath("Ann Lee/River (1)/River - Ann Lee.md");
        const QString moved = folder.filePath("Ann Lee/The Long River (1)/The Long River - Ann Lee.md");
        {
            Backend backend(state.path(), &picker);
            QCOMPARE(backend.calibreFolder(), QString());
            // Chosen by hand: a folder that isn't one is said to be none.
            QTemporaryDir other;
            QSignalSpy picked(&backend, &Backend::calibrePicked);
            backend.pickCalibre();
            QCOMPARE(picker.directoriesAsked, 1);
            emit picker.directorySelected(QUrl::fromLocalFile(other.path()));
            QVERIFY(!backend.error().isEmpty());
            QCOMPARE(picked.count(), 0);
            emit picker.directorySelected(QUrl::fromLocalFile(folder.path()));
            QVERIFY(backend.error().isEmpty());
            QCOMPARE(picked.count(), 1);
            QCOMPARE(backend.calibreFolder(), folder.path());
            // Not read until it's shown, and never put in the library.
            QVERIFY(!backend.calibreLoading());
            backend.readCalibre();
            QTRY_COMPARE(backend.calibreBooks().size(), 3);
            QVERIFY(backend.library().isEmpty());
            QVERIFY(!titled(backend.calibreBooks(), "The River").value("kept").toBool());

            // Opened, it's in both, called what calibre calls it.
            backend.openFile(river);
            QTRY_VERIFY(backend.isOpen());
            QCOMPARE(backend.title(), QString("The River"));
            backend.toggleBookmark(0, 1.0001, "Text");
            backend.close();
            QCOMPARE(backend.library().size(), 1);
            QCOMPARE(titled(backend.library(), "The River").value("author").toString(), QString("Ann Lee & Zed, Jr."));
            const QVariantMap listed = titled(backend.calibreBooks(), "The River");
            QVERIFY(listed.value("kept").toBool() && listed.value("started").toBool());
            QCOMPARE(listed.value("marks").toInt(), 1);
        }
        // Opened again without calibre's library read, it keeps its name.
        {
            Backend backend(state.path(), &picker);
            QCOMPARE(backend.calibreFolder(), folder.path());
            backend.openFile(river);
            QTRY_VERIFY(backend.isOpen());
            QCOMPARE(backend.title(), QString("The River"));
            QVERIFY(backend.calibreBooks().isEmpty());
        }
        // Renamed in calibre, which moves its file, while Omaread is closed:
        // the library finds it, with its bookmark.
        QVERIFY(QDir(folder.path()).rename("Ann Lee/River (1)", "Ann Lee/The Long River (1)"));
        QVERIFY(QFile::rename(folder.filePath("Ann Lee/The Long River (1)/River - Ann Lee.md"), moved));
        QVERIFY(calibreRuns(folder.path(), {"UPDATE books SET title = 'The Long River', path = 'Ann Lee/The Long River (1)' WHERE id = 1",
                                            "UPDATE data SET name = 'The Long River - Ann Lee' WHERE book = 1"}));
        Backend backend(state.path(), &picker);
        QTRY_COMPARE(titled(backend.library(), "The Long River").value("path").toString(), moved);
        QCOMPARE(backend.library().size(), 1);
        QCOMPARE(titled(backend.library(), "The Long River").value("marks").toInt(), 1);
        // And a change made while it's shown is followed.
        QVERIFY(calibreRuns(folder.path(), {"UPDATE books SET title = 'Volume One' WHERE id = 3"}));
        QTRY_VERIFY(!titled(backend.calibreBooks(), "Volume One").isEmpty());
        // One that can't be read again says so and keeps the books it had.
        QVERIFY(write(folder.filePath("metadata.db"), "not a database at all, only words in a file"));
        QTRY_VERIFY(backend.calibreFailed());
        QCOMPARE(backend.calibreBooks().size(), 3);
    }

    void backendKeepsPlacesWhenCalibreAddsAFormat() {
        // Read as text, then converted to a better format, then renamed: the
        // book goes on in the one its bookmark is in.
        QTemporaryDir state, folder;
        FakePicker picker;
        QVERIFY(writeCalibre(folder.path()));
        const QString text = folder.filePath("Bo/Second (2)/Second - Bo.txt");
        Backend backend(state.path(), &picker);
        backend.setCalibreFolder(folder.path());
        backend.readCalibre();
        QTRY_COMPARE(backend.calibreBooks().size(), 3);
        backend.openFile(text);
        QTRY_VERIFY(backend.isOpen());
        backend.toggleBookmark(0, 0.0, "The second");
        backend.close();
        QVERIFY(write(folder.filePath("Bo/Second (2)/Second - Bo.md"), "# Second\nThe second.\n"));
        QVERIFY(calibreRuns(folder.path(), {"INSERT INTO data (book, format, name) VALUES (2, 'MD', 'Second - Bo')",
                                            "UPDATE books SET title = 'Second, converted' WHERE id = 2"}));
        QTRY_VERIFY(!titled(backend.calibreBooks(), "Second, converted").isEmpty());
        QVariantMap listed = titled(backend.calibreBooks(), "Second, converted");
        QCOMPARE(listed.value("path").toString(), text);
        QVERIFY(listed.value("started").toBool());
        QCOMPARE(listed.value("marks").toInt(), 1);
        QVERIFY(QDir(folder.path()).rename("Bo/Second (2)", "Bo/Next (2)"));
        for (const QString suffix : {"txt", "md"})
            QVERIFY(QFile::rename(folder.filePath("Bo/Next (2)/Second - Bo." + suffix), folder.filePath("Bo/Next (2)/Next - Bo." + suffix)));
        QVERIFY(calibreRuns(folder.path(), {"UPDATE books SET title = 'Next', path = 'Bo/Next (2)' WHERE id = 2",
                                            "UPDATE data SET name = 'Next - Bo' WHERE book = 2"}));
        const QString moved = folder.filePath("Bo/Next (2)/Next - Bo.txt");
        QTRY_COMPARE(titled(backend.library(), "Next").value("path").toString(), moved);
        QCOMPARE(backend.library().size(), 1);
        listed = titled(backend.calibreBooks(), "Next");
        QCOMPARE(listed.value("path").toString(), moved);
        QCOMPARE(listed.value("marks").toInt(), 1);
        // One not begun opens in its best format still.
        QCOMPARE(titled(backend.calibreBooks(), "The River").value("fileName").toString(), QString("River - Ann Lee.md"));
    }

    void backendKeepsPlacesInAWatchedCalibreFolder() {
        // The library is in a watched folder too, whose scan finds a renamed
        // book as a new one first: there's one book after, with its bookmark.
        QTemporaryDir state, folder;
        FakePicker picker;
        QVERIFY(writeCalibre(folder.path()));
        const auto rename = [&](const QString &from, const QString &to) {
            return QDir(folder.path()).rename(QString("Bo/%1 (3)").arg(from), QString("Bo/%1 (3)").arg(to))
                && QFile::rename(folder.filePath(QString("Bo/%1 (3)/%2 - Bo.txt").arg(to, from)),
                                 folder.filePath(QString("Bo/%1 (3)/%1 - Bo.txt").arg(to)))
                && calibreRuns(folder.path(), {QString("UPDATE books SET title = '%1', path = 'Bo/%1 (3)' WHERE id = 3").arg(to),
                                               QString("UPDATE data SET name = '%1 - Bo' WHERE book = 3").arg(to)});
        };
        const auto check = [&](Backend &backend, const QString &title) {
            const QString path = folder.filePath(QString("Bo/%1 (3)/%1 - Bo.txt").arg(title));
            QTRY_COMPARE(titled(backend.library(), title).value("marks").toInt(), 1);
            QCOMPARE(titled(backend.library(), title).value("path").toString(), path);
            int there = 0, gone = 0;
            for (const QVariant &book : backend.library()) {
                there += book.toMap().value("path").toString() == path;
                gone += !book.toMap().value("exists").toBool();
            }
            QCOMPARE(there, 1);
            QCOMPARE(gone, 0);
        };
        {
            Backend backend(state.path(), &picker);
            backend.setCalibreFolder(folder.path());
            backend.setFolders({folder.path()});
            backend.readCalibre();
            QTRY_COMPARE(backend.calibreBooks().size(), 3);
            backend.openFile(folder.filePath("Bo/First (3)/First - Bo.txt"));
            QTRY_VERIFY(backend.isOpen());
            backend.toggleBookmark(0, 0.0, "The first");
            backend.close();
            // While Omaread runs, the scan coming first.
            QVERIFY(rename("First", "Begun"));
            backend.setFolders({folder.path()});
            check(backend, "Begun");
        }
        // And while it's closed.
        QVERIFY(rename("Begun", "Origin"));
        Backend backend(state.path(), &picker);
        check(backend, "Origin");
    }

    void backendJoinsABookOpenedWhereCalibreMovedIt() {
        // Renamed in calibre, then opened from its new place before calibre's
        // library has been read: one book after, with the notes of both.
        QTemporaryDir state, folder;
        FakePicker picker;
        QVERIFY(writeCalibre(folder.path()));
        {
            Backend backend(state.path(), &picker);
            backend.setCalibreFolder(folder.path());
            backend.readCalibre();
            QTRY_COMPARE(backend.calibreBooks().size(), 3);
            backend.openFile(folder.filePath("Bo/First (3)/First - Bo.txt"));
            QTRY_VERIFY(backend.isOpen());
            backend.toggleBookmark(0, 0.0, "The first");
            QVERIFY(backend.addHighlight(0, 3, "The", "yellow") >= 0);
            backend.setHighlightNote(0, "Old");
            backend.close();
        }
        QVERIFY(QDir(folder.path()).rename("Bo/First (3)", "Bo/Begun (3)"));
        const QString moved = folder.filePath("Bo/Begun (3)/Begun - Bo.txt");
        QVERIFY(QFile::rename(folder.filePath("Bo/Begun (3)/First - Bo.txt"), moved));
        QVERIFY(calibreRuns(folder.path(), {"UPDATE books SET title = 'Begun', path = 'Bo/Begun (3)' WHERE id = 3",
                                            "UPDATE data SET name = 'Begun - Bo' WHERE book = 3"}));
        const auto check = [&](Backend &backend) {
            QCOMPARE(backend.library().size(), 1);
            const QVariantMap book = titled(backend.library(), "Begun");
            QCOMPARE(book.value("path").toString(), moved);
            QCOMPARE(book.value("marks").toInt(), 3);
        };
        {
            // Its database out of reach until the book is open, as it's read
            // at the start when a book of its is missing.
            const QString database = folder.filePath("metadata.db"), away = folder.filePath("away.db");
            QVERIFY(QFile::rename(database, away));
            Backend backend(state.path(), &picker);
            backend.readCalibre();
            QTRY_VERIFY(backend.calibreFailed() && !backend.calibreLoading());
            backend.openFile(moved);
            QTRY_VERIFY(backend.isOpen());
            QVERIFY(backend.addHighlight(0, 3, "The", "yellow") >= 0);
            backend.setHighlightNote(0, "New");
            QVERIFY(backend.addHighlight(4, 9, "first", "blue") >= 0);
            QVERIFY(QFile::rename(away, database));
            // Left as it is while it's being read.
            backend.readCalibre();
            QTRY_COMPARE(backend.calibreBooks().size(), 3);
            QCOMPARE(backend.library().size(), 2);
            backend.close();
            check(backend);
        }
        Backend backend(state.path(), &picker);
        check(backend);
        backend.openFile(moved);
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.highlights().size(), 2);
        QCOMPARE(backend.highlights().first().toMap().value("note").toString(), QString("Old\n\nNew"));
    }

    void windowShowsTheCalibreLibrary() {
        QTemporaryDir dir, books, folder;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        QVERIFY(writeCalibre(folder.path()));
        Backend backend(dir.path() + "/state", &picker);
        for (int i = 0; i < 4; ++i)
            writeText(books.filePath(QString("own%1.md").arg(i)), QString("# Own %1\nText.\n").arg(i).toUtf8());
        backend.setFolders({books.path()});
        backend.setLibrarySort("title");
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        auto *window = readerWindow(engine, translator, theme, backend);
        QVERIFY(window);
        QTRY_VERIFY(window->property("shelfKeys").toBool());
        auto *bookcase = window->findChild<QQuickItem *>("bookshelf");
        auto *covers = window->findChild<QQuickItem *>("shelf");
        auto *list = window->findChild<QQuickItem *>("shelfList");
        QVERIFY(bookcase && covers && list);
        const auto titles = [&] {
            QStringList out;
            for (const QVariant &book : window->property("shelf").toList())
                out << book.toMap().value("title").toString();
            return out;
        };
        QTRY_COMPARE(titles().size(), 4);
        QTest::keyClick(window, Qt::Key_Right);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(bookcase->property("currentIndex").toInt(), 2);

        // The bookcase has the whole window, with no switch, until calibre's
        // books have been shown, even with a library known.
        auto *sides = window->findChild<QQuickItem *>("librarySwitch");
        QVERIFY(sides && !sides->isVisible());
        backend.setCalibreFolder(folder.path());
        QVERIFY(!sides->isVisible());
        QCOMPARE(bookcase->mapToScene(QPointF(0, 0)).y(), 0.0);
        backend.setCalibreFolder({});
        QCOMPARE(backend.calibreFolder(), QString());

        // Without one known, C asks for it; chosen, it's shown, as covers.
        QTest::keyClick(window, Qt::Key_C);
        QCOMPARE(picker.directoriesAsked, 1);
        QVERIFY(!window->property("calibreShown").toBool());
        auto *findBar = window->findChild<QQuickItem *>("shelfFindBar");
        auto *search = window->findChild<QQuickItem *>("shelfSearch");
        QVERIFY(findBar && search && !findBar->isVisible());
        emit picker.directorySelected(QUrl::fromLocalFile(folder.path()));
        QVERIFY(window->property("calibreShown").toBool());
        // By title, a series stands together where its name would.
        QTRY_COMPARE(titles(), QStringList({"The River", "First", "Second"}));
        QVERIFY(covers->isVisible() && !bookcase->isVisible());
        // The bookcase, which draws every book it holds, isn't given them.
        QCOMPARE(bookcase->property("count").toInt(), 4);
        // Covers and a list are its two views, and the library's own is kept.
        QTest::keyClick(window, Qt::Key_V);
        QVERIFY(list->isVisible());
        QTest::keyClick(window, Qt::Key_V);
        QVERIFY(covers->isVisible());
        QCOMPARE(backend.libraryView(), QString("shelf"));
        // A series is found by its name.
        QTest::keyClick(window, Qt::Key_Slash);
        typeInto(window, "the set");
        QTRY_COMPARE(titles(), QStringList({"First", "Second"}));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_COMPARE(titles().size(), 3);
        // The find bar stays under calibre's books, without taking their
        // keys: a click in it is enough to search, and Escape gives them back.
        QVERIFY(findBar->isVisible() && !search->hasActiveFocus());
        QTest::mouseClick(window, Qt::LeftButton, {}, search->mapToScene(QPointF(search->width() / 2, search->height() / 2)).toPoint());
        QVERIFY(search->hasActiveFocus());
        typeInto(window, "river");
        QTRY_COMPARE(titles(), QStringList({"The River"}));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_COMPARE(titles().size(), 3);
        QVERIFY(findBar->isVisible() && !search->hasActiveFocus());
        // The order's menu, closed with no search begun, leaves them too.
        auto *sortMenu = window->findChild<QObject *>("sortMenu");
        QVERIFY(sortMenu && QMetaObject::invokeMethod(sortMenu, "open"));
        QTRY_VERIFY(sortMenu->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(sortMenu, "close"));
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        QTRY_VERIFY(window->property("shelfKeys").toBool());

        // It isn't the library's to forget, nor, unopened, to mark.
        QTest::keyClick(window, Qt::Key_Delete);
        QTest::keyClick(window, Qt::Key_M);
        QCOMPARE(titles().size(), 3);
        QVERIFY(titled(backend.calibreBooks(), "The River").value("finished") == false);

        // Opened and closed, it goes back to calibre's books, and is in both.
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.title(), QString("The River"));
        QTRY_VERIFY(!window->findChild<QObject *>("opening")->property("running").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("shelfKeys").toBool());
        QVERIFY(window->property("calibreShown").toBool());
        QCOMPARE(titles().size(), 3);
        QTest::keyClick(window, Qt::Key_M);
        QTRY_VERIFY(titled(backend.library(), "The River").value("finished").toBool());

        // C again: the library's own, at the book it was on.
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(!window->property("calibreShown").toBool());
        QTRY_COMPARE(titles(), QStringList({"Own 0", "Own 1", "Own 2", "Own 3", "The River"}));
        QVERIFY(bookcase->isVisible() && !findBar->isVisible());
        QCOMPARE(bookcase->property("currentIndex").toInt(), 2);
        QCOMPARE(picker.directoriesAsked, 1);
        // The switch stands above the books, not over them.
        QVERIFY(sides->isVisible());
        QTRY_VERIFY(bookcase->mapToScene(QPointF(0, 0)).y() >= sides->mapToScene(QPointF(0, sides->height())).y());
        if (qEnvironmentVariableIsSet("OMAREAD_GRAB"))
            window->grabWindow().save(qEnvironmentVariable("OMAREAD_GRAB"));

        // The switch does the same by mouse, by the bookcase and the covers,
        // and leaves the keys to the library.
        const auto click = [&](const char *side) {
            auto *at = item(window->contentItem(), side);
            QVERIFY2(at && at->isVisible(), side);
            QTest::mouseClick(window, Qt::LeftButton, {}, at->mapToScene(QPointF(at->width() / 2, at->height() / 2)).toPoint());
        };
        click("showsCalibre");
        QTRY_VERIFY(window->property("calibreShown").toBool());
        QTRY_COMPARE(titles().size(), 3);
        click("showsLibrary");
        QTRY_VERIFY(!window->property("calibreShown").toBool());
        QVERIFY(bookcase->isVisible() && !backend.isOpen());
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(window->property("calibreShown").toBool());
        // One of the library's own, opened from here, closes as a book does.
        backend.openFile(books.filePath("own1.md"));
        QTRY_VERIFY(backend.isOpen());
        auto *opening = window->findChild<QObject *>("opening");
        QTRY_VERIFY(window->property("reading").toBool());
        backend.setTransition("slide");
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(opening->property("running").toBool());
        QTRY_VERIFY(!backend.isOpen() && !opening->property("running").toBool());
        // The library chosen by hand let go: with none of calibre's own, the
        // reader's is shown.
        QVERIFY(backend.calibreChosen());
        auto *usual = window->findChild<QObject *>("usualCalibreItem");
        QVERIFY(usual && QMetaObject::invokeMethod(usual, "triggered"));
        QVERIFY(!backend.calibreChosen() && !window->property("calibreShown").toBool());
        QVERIFY(!sides->isVisible());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowCoversAndListHaveTheMenuToo() {
        QTemporaryDir dir, books;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.filePath("theme/colors.toml"), "background = '#282828'\nforeground = '#d4be98'\nselection = '#504945'\n"));
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        for (int i = 0; i < 6; ++i)
            writeText(books.filePath(QString("book%1.md").arg(i)), QString("# Book %1\nText.\n").arg(i).toUtf8());
        backend.setFolders({books.path()});
        backend.setLibraryView("grid");
        backend.setLibrarySort("title");

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        window->resize(900, 700);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());
        auto *menu = window->findChild<QObject *>("shelfMenu");
        QVERIFY(menu);

        // A right click on a book in either view chooses it and asks its menu;
        // one past the books asks the library's.
        for (const char *name : {"grid", "list"}) {
            backend.setLibraryView(name);
            auto *view = qobject_cast<QQuickItem *>(window->findChild<QObject *>(QString(name) == "grid" ? "shelf" : "shelfList"));
            QVERIFY2(view, name);
            QTRY_COMPARE(view->property("count").toInt(), 6);
            QQuickItem *second = nullptr;
            QMetaObject::invokeMethod(view, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, second), Q_ARG(int, 1));
            QVERIFY2(second, name);
            QTest::mouseClick(window, Qt::RightButton, {}, second->mapToScene(QPointF(second->width() / 2, second->height() / 2)).toPoint());
            QTRY_VERIFY2(menu->property("visible").toBool(), name);
            QCOMPARE(view->property("currentIndex").toInt(), 1);
            if (QString(name) == "list") {
                for (const auto &label : {"shelfAuthor", "shelfProgress"}) {
                    auto *text = item(second, label);
                    QVERIFY(text);
                    QCOMPARE(text->property("color").value<QColor>(), theme.foreground());
                }
            }
            QVERIFY2(menu->property("forBook").toBool(), name);
            QVERIFY(!backend.isOpen());
            QMetaObject::invokeMethod(menu, "close");
            QTRY_VERIFY(!menu->property("visible").toBool());
            QTest::mouseClick(window, Qt::RightButton, {}, view->mapToScene(QPointF(view->width() - 4, view->height() - 4)).toPoint());
            QTRY_VERIFY2(menu->property("visible").toBool(), name);
            QVERIFY2(!menu->property("forBook").toBool(), name);
            QMetaObject::invokeMethod(menu, "close");
            QTRY_VERIFY(!menu->property("visible").toBool());
            // A double click opens the book clicked, and Escape puts it back.
            QQuickItem *third = nullptr;
            QMetaObject::invokeMethod(view, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, third), Q_ARG(int, 2));
            QVERIFY2(third, name);
            const QString wanted = window->property("shelf").toList()[2].toMap().value("path").toString();
            QTest::mouseDClick(window, Qt::LeftButton, {}, third->mapToScene(QPointF(third->width() / 2, third->height() / 2)).toPoint());
            QTRY_VERIFY2(backend.isOpen(), name);
            QCOMPARE(backend.path(), wanted);
            QTRY_VERIFY(!window->findChild<QObject *>("opening")->property("running").toBool());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(window->property("browsing").toBool());
            QTRY_VERIFY(!window->findChild<QObject *>("opening")->property("running").toBool());
        }

        // A search that matches nothing says so, in the words searched for.
        QTest::keyClick(window, Qt::Key_Slash);
        typeInto(window, "zzz");
        QTRY_COMPARE(window->property("shelf").toList().size(), 0);
        // Through the items as drawn: a view's items aren't all its children.
        const std::function<bool(QQuickItem *, const QString &)> shownIn = [&](QQuickItem *at, const QString &text) {
            if (!at->isVisible())
                return false;
            if (at->property("text").toString() == text)
                return true;
            for (QQuickItem *child : at->childItems())
                if (shownIn(child, text))
                    return true;
            return false;
        };
        const auto shown = [&](const QString &text) { return shownIn(window->contentItem(), text); };
        QTRY_VERIFY(shown(QString::fromUtf8("No books match \u201czzz\u201d.")));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_COMPARE(window->property("shelf").toList().size(), 6);

        // A file dropped on the window opens.
        QTemporaryDir elsewhere;
        const QString dropped = writeText(elsewhere.filePath("dropped.md"), "# Dropped\nText.\n");
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(dropped)});
        const QPointF middle(window->width() / 2, window->height() / 2);
        QDragEnterEvent enter(middle, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &enter);
        QDropEvent drop(middle, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &drop);
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.title(), QString("Dropped"));
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowFollowsATouchpad() {
        // A touchpad's two-finger swipe, as Qt on Wayland sends it: a begin,
        // many small steps (a few pixels each with Omarchy's scroll factor),
        // and an end when the fingers lift. Every view moves a whole row for
        // an ordinary swipe, and for a mouse's notch, never freely.
        QTemporaryDir dir, books;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        // Enough that even the narrow spines fill more shelves than show.
        for (int i = 0; i < 160; ++i)
            writeText(books.filePath(QString("book%1.md").arg(i, 3, 10, QChar('0'))), QString("# Book %1\nText.\n").arg(i).toUtf8());
        backend.setFolders({books.path()});
        backend.setLibraryView("grid");

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        window->resize(1176, 625);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());

        const QList<QPair<QString, QString>> views{{"grid", "shelf"}, {"list", "shelfList"}, {"shelf", "bookshelf"}};
        for (const auto &[kind, name] : views) {
            backend.setLibraryView(kind);
            auto *view = item(window->contentItem(), name);
            QVERIFY2(view, qPrintable(name));
            QTRY_VERIFY(view->isVisible());
            QTRY_VERIFY(view->property("count").toInt() == 160);
            const auto top = [&] { return view->property("contentY").toDouble() - view->property("originY").toDouble(); };
            const auto still = [&] { return !view->property("moving").toBool() && !view->property("flicking").toBool(); };
            QTRY_VERIFY(still());
            // A row's height, read when wanted: the view lays out again as it's shown.
            const auto row = [&] {
                return kind == "grid" ? view->property("cellHeight").toDouble()
                     : kind == "list" ? view->property("rowStep").toDouble()
                                      : view->property("rowHeight").toDouble();
            };
            QTest::qWait(200);
            const double start = top();
            const auto rowsDown = [&] { return (top() - start) / row(); };
            const QPointF at = view->mapToScene(QPointF(view->width() / 2, view->height() / 2));
            // An ordinary swipe down, a hundred pixels or so: one row.
            swipe(window, at, 30, -3);
            QTRY_COMPARE_WITH_TIMEOUT(rowsDown(), 1.0, 2000);
            QTest::qWait(400);
            QCOMPARE(rowsDown(), 1.0);
            // A mouse's notch, which on Wayland comes from a "touchpad" too: a row.
            sendScroll(window, at, 15, 120, Qt::NoScrollPhase);
            QTRY_COMPARE_WITH_TIMEOUT(rowsDown(), 0.0, 2000);
            // A long swipe: more than one.
            swipe(window, at, 110, -3);
            QTest::qWait(400);
            const double far = rowsDown();
            QVERIFY2(far >= 2.0 && std::fmod(far + 0.001, 1.0) < 0.01, qPrintable(QString("%1: %2").arg(kind).arg(far)));
            // And a swipe back up: a row.
            swipe(window, at, 30, 3);
            QTRY_COMPARE_WITH_TIMEOUT(rowsDown(), far - 1, 2000);
            QTest::qWait(400);
            QCOMPARE(rowsDown(), far - 1);
        }
    }

    void windowScrollsCoversByWholeRows() {
        QTemporaryDir dir, books;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        for (int i = 0; i < 40; ++i)
            writeText(books.filePath(QString("book%1.md").arg(i, 2, 10, QChar('0'))), QString("# Book %1\nText.\n").arg(i).toUtf8());
        backend.setFolders({books.path()});
        backend.setLibraryView("grid");

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        window->resize(900, 700);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(window->property("settled").toBool());

        for (const char *name : {"shelf", "shelfList"}) {
            auto *view = item(window->contentItem(), name);
            QTRY_VERIFY(view->isVisible());
            QTRY_COMPARE(view->property("count").toInt(), 40);
            const double step = QString(name) == "shelf" ? view->property("cellHeight").toDouble()
                                                         : view->property("rowStep").toDouble();
            const auto whole = [&] {
                const double top = view->property("contentY").toDouble() - view->property("originY").toDouble();
                return std::fmod(top + 0.5, step) < 1.0;
            };
            // By the keys, down a row at a time and on to the last.
            for (int i = 0; i < 40; ++i) {
                QTest::keyClick(window, Qt::Key_Down);
                QVERIFY2(whole(), qPrintable(QString("%1 after %2 down").arg(name).arg(i + 1)));
            }
            QVERIFY(view->property("contentY").toDouble() > 0);
            // By the wheel, settling on a row.
            const QPointF at = view->mapToScene(QPointF(view->width() / 2, view->height() / 2));
            QWheelEvent wheel(at, window->mapToGlobal(at), QPoint(), QPoint(0, 90), Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(window, &wheel);
            QTRY_VERIFY2(whole() && !view->property("moving").toBool(), name);
            backend.setLibraryView("list");
        }
    }

    void windowReadsFromTheKeyboard() {
        // A temp language, theme and library, so the test never depends on the desktop's.
        QTemporaryDir dir, files;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(dir.path() + "/state", &picker);
        // A new library opens on the shelf, in the order books were last read.
        QCOMPARE(backend.libraryView(), QString("shelf"));
        QCOMPARE(backend.librarySort(), QString("recent"));
        // This walk starts in the grid of covers, and goes round the views from there.
        backend.setLibraryView("grid");

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.addImageProvider("omaread", backend.createPageProvider());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        // The contents appear, and take keys, once the window's size is in.
        QTRY_VERIFY(window->property("settled").toBool());
        // Pages turn at once here; the turns themselves are tested below.
        backend.setTransition("none");

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        const auto firstGroup = [help] {
            return help->property("helpGroups").value<QJSValue>().property(0).property("title").toString();
        };
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QCOMPARE(firstGroup(), QString("Library"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        // An empty library says how to start, and O asks for a file.
        QVERIFY(item(window->contentItem(), "empty")->isVisible());
        auto *helpButton = item(window->contentItem(), "emptyHelp");
        QVERIFY(helpButton && helpButton->isVisible());
        QTest::mouseClick(window, Qt::LeftButton, {}, helpButton->mapToScene(helpButton->boundingRect().center()).toPoint());
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_O);
        QCOMPARE(picker.asked, 1);

        QString markdown = "# Long\n";
        for (int i = 0; i < 400; ++i)
            markdown += QString("Line %1 of the first chapter.\n\n").arg(i);
        markdown += "## Second\nShort.\n## Third\nShorter.\n";
        backend.openFile(writeText(files.filePath("long.md"), markdown.toUtf8()));
        QTRY_VERIFY(backend.isOpen());
        auto *where = item(window->contentItem(), "where");
        QVERIFY(where);
        // The footer tells the time left in the chapter at 250 words a minute,
        // and P steps through the rest, ending back where it started.
        QCOMPARE(where->property("place").toString(), QString("10 min left in chapter"));
        // The chapter isn't named when it only repeats the book's title.
        QCOMPARE(item(window->contentItem(), "chapter")->property("text").toString(), QString());
        QTRY_VERIFY(backend.pageCount() > 0);
        const QStringList shown = {"10 min left in book", "Page 1 of " + QString::number(backend.pageCount()), "0%",
                                   "10 min left in chapter"};
        for (const QString &text : shown) {
            QTest::keyClick(window, Qt::Key_P);
            QCOMPARE(where->property("place").toString(), text);
        }

        // The page's text stands as far from the top as from the footer:
        // what a page of whole lines leaves over is shared above and below.
        auto *text = item(window->contentItem(), "prose");
        QTRY_VERIFY(window->property("pageBalance").toDouble() > 0);
        QCOMPARE(text->y(), 40 + window->property("pageBalance").toDouble());

        // Space pages down a screen within the chapter, then on to the next.
        auto *view = item(window->contentItem(), "view");
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(view->property("contentY").toDouble() > 100);
        QVERIFY(backend.position() > 0);
        QCOMPARE(backend.section(), 0);
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(backend.section(), 2);
        QCOMPARE(item(window->contentItem(), "chapter")->property("text").toString(), QString("Third"));
        QTest::keyClick(window, Qt::Key_BracketLeft);
        QCOMPARE(backend.section(), 1);
        QTest::keyClick(window, Qt::Key_Home);
        QCOMPARE(backend.section(), 0);

        // T opens the contents in a dialog over the page, which stays put;
        // Down and Enter choose a chapter and close it.
        auto *contents = window->findChild<QObject *>("contents");
        auto *column = item(window->contentItem(), "prose");
        const double columnWidth = column->width(), columnX = column->x();
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(contents->property("opened").toBool());
        QCOMPARE(column->x(), columnX);
        // Home and End move in the list, not the book.
        auto *chapters = window->findChild<QObject *>("chapters");
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(backend.section(), 0);
        QCOMPARE(chapters->property("currentIndex").toInt(), chapters->property("count").toInt() - 1);
        QTest::keyClick(window, Qt::Key_Home);
        QCOMPARE(chapters->property("currentIndex").toInt(), 0);
        // The page's keys wait while it's open.
        const double scale = backend.textScale();
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(backend.textScale(), scale);
        QVERIFY(contents->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.section(), 2);
        QTRY_VERIFY(!contents->property("visible").toBool());
        QCOMPARE(column->width(), columnWidth);
        QTRY_COMPARE(column->x(), columnX);
        // One dialog at a time: T waits while the notebook is open.
        auto *notebook = window->findChild<QObject *>("notebook");
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(notebook->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_T);
        QVERIFY(!contents->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!notebook->property("visible").toBool());
        QCOMPARE(column->x(), columnX);
        // The chapter's name, at the start of the footer, opens it by mouse,
        // and a click outside closes it.
        auto *chapter = item(window->contentItem(), "chapter");
        QVERIFY(chapter);
        QVERIFY(!chapter->property("text").toString().isEmpty());
        const auto onChapter = [&] { return chapter->mapToScene(QPointF(chapter->width() / 2, chapter->height() / 2)).toPoint(); };
        // It starts the footer's line, as far in as the time left ends it.
        auto *corner = item(window->contentItem(), "where");
        const auto aligned = [&] {
            auto *bar = chapter->parentItem();
            const double start = chapter->mapToItem(bar, QPointF(0, 0)).x();
            const double end = bar->width() - corner->mapToItem(bar, QPointF(corner->width(), 0)).x();
            return std::abs(start) <= 1 && std::abs(end) <= 1;
        };
        QTRY_VERIFY(aligned());
        QTest::mouseClick(window, Qt::LeftButton, {}, onChapter());
        QTRY_VERIFY(contents->property("opened").toBool());
        QTRY_VERIFY(aligned());
        QTest::mouseClick(window, Qt::LeftButton, {}, onChapter());
        QTRY_VERIFY(!contents->property("visible").toBool());
        // T puts it away as it brought it.
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(contents->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(!contents->property("visible").toBool());
        // Opened again, Escape puts it away and gives the page its keys back.
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(contents->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!contents->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_BracketLeft);
        QCOMPARE(backend.section(), 1);
        QTest::keyClick(window, Qt::Key_BracketRight);
        QCOMPARE(backend.section(), 2);

        // The text size grows from the desktop's, and 0 puts it back.
        auto *prose = item(window->contentItem(), "prose");
        QCOMPARE(prose->property("font").value<QFont>().pixelSize(), 18);
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(backend.textScale(), 1.6);
        QTRY_COMPARE(prose->property("font").value<QFont>().pixelSize(), 19);
        QTest::keyClick(window, Qt::Key_0);
        QCOMPARE(backend.textScale(), Backend::defaultTextScale);

        // A turned page animates, and lands where it should. A key pressed
        // during a turn ends it and turns again.
        backend.setTransition("slide");
        backend.goTo(0);
        QTest::keyClick(window, Qt::Key_BracketRight);
        QVERIFY(window->property("turning").toBool());
        QTRY_COMPARE(backend.section(), 1);
        QTRY_COMPARE(window->property("turnKind").toString(), QString("slide"));
        QTest::keyClick(window, Qt::Key_BracketRight);
        QTRY_COMPARE(backend.section(), 2);
        QTRY_VERIFY(!window->property("turning").toBool());
        // A picks the next kind of turn, and says which.
        QTest::keyClick(window, Qt::Key_A);
        QCOMPARE(backend.transition(), QString("flip"));
        QCOMPARE(window->property("toast").toString(), QString("Page turn: Flip"));
        QTest::keyClick(window, Qt::Key_BracketLeft);
        QTRY_COMPARE(backend.section(), 1);
        QTRY_VERIFY(!window->property("turning").toBool());
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(window, Qt::Key_A);
        QCOMPARE(backend.transition(), QString("none"));
        QTest::keyClick(window, Qt::Key_BracketLeft);
        QCOMPARE(backend.section(), 0);
        QVERIFY(!window->property("turning").toBool());

        // G skims the book: Right looks a page on and Escape stays put; a typed
        // page number and Enter go there.
        QTRY_VERIFY(backend.pageCount() > 0);
        auto *skim = window->findChild<QObject *>("skim");
        QVERIFY(skim);
        const int section = backend.section();
        QTest::keyClick(window, Qt::Key_G);
        QTRY_VERIFY(skim->property("visible").toBool());
        const int here = skim->property("here").toInt();
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(skim->property("page").toInt(), here + 1);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!skim->property("visible").toBool());
        QCOMPARE(backend.section(), section);
        QTest::keyClick(window, Qt::Key_G);
        QTRY_VERIFY(skim->property("visible").toBool());
        typeInto(window, QString::number(backend.pageAt(1, 0)));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!skim->property("visible").toBool());
        QCOMPARE(backend.section(), 1);

        // / searches; the match is selected, and Ctrl+C copies it.
        QTest::keyClick(window, Qt::Key_Slash);
        auto *findField = item(window->contentItem(), "findField");
        QTRY_VERIFY(findField->hasActiveFocus());
        typeInto(window, "shorter");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.hitCount(), 1);
        QCOMPARE(backend.section(), 2);
        QTRY_COMPARE(prose->property("selectedText").toString(), QString("Shorter"));
        // Escape puts the bar away and keeps the match, for N to come back
        // to; Escape again forgets it, and the book stays open.
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!findField->hasActiveFocus());
        QCOMPARE(backend.hitCount(), 1);
        QTRY_COMPARE(prose->property("selectedText").toString(), QString());
        QTest::keyClick(window, Qt::Key_N);
        QTRY_COMPARE(prose->property("selectedText").toString(), QString("Shorter"));
        QCOMPARE(findField->property("text").toString(), QString("shorter"));
        // Settings opened and closed leave the keys with the page, not the hidden field.
        QTest::keyClick(window, Qt::Key_S);
        QTRY_VERIFY(window->property("busy").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("reading").toBool());
        QVERIFY(!findField->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_COMPARE(backend.hitCount(), 0);
        QVERIFY(backend.isOpen());
        // With several matches, N and Shift+N step through them from the page.
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(findField->hasActiveFocus());
        typeInto(window, "line");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(backend.hitCount() >= 3);
        auto *hints = item(window->contentItem(), "findKeys");
        QVERIFY(hints);
        QTRY_VERIFY(hints->isVisible());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(window->property("reading").toBool());
        const int first = backend.hitIndex();
        QTest::keyClick(window, Qt::Key_N);
        QTRY_COMPARE(backend.hitIndex(), first + 1);
        QVERIFY(window->property("reading").toBool());
        QTest::keyClick(window, Qt::Key_N);
        QTRY_COMPARE(backend.hitIndex(), first + 2);
        QVERIFY(window->property("reading").toBool());
        QTest::keyClick(window, Qt::Key_N, Qt::ShiftModifier);
        QTRY_COMPARE(backend.hitIndex(), first + 1);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_COMPARE(backend.hitCount(), 0);
        QVERIFY(backend.isOpen());
        backend.goTo(2);
        QTRY_COMPARE(backend.section(), 2);
        QTRY_VERIFY(window->property("reading").toBool());
        prose->setProperty("cursorPosition", 0);
        QMetaObject::invokeMethod(prose, "select", Q_ARG(int, 0), Q_ARG(int, 5));
        QTest::keySequence(window, QKeySequence::Copy);
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("Third"));
        // The word that it was copied sits in the footer, where the place was.
        QCOMPARE(where->property("text").toString(), QString("Copied"));

        // A PDF turns its pages with the arrows.
        backend.openFile(writePdf(files.path(), 3));
        QTRY_VERIFY(backend.paged());
        QTRY_COMPARE(item(window->contentItem(), "pageImage")->property("status").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(backend.section(), 1);
        // A PDF has no words to time, so it shows its pages.
        QCOMPARE(where->property("place").toString(), QString("Page 2 of 3"));
        QTest::keyClick(window, Qt::Key_I);
        QVERIFY(backend.tintPages());
        QCOMPARE(where->property("text").toString(), QString("Pages in the theme's colors"));
        // The disc in the footer does the same.
        auto *disc = item(window->contentItem(), "tintButton");
        QVERIFY(disc && disc->isVisible());
        // It stays put under the pointer while the footer says so.
        const QPointF discAt = disc->mapToScene(QPointF());
        QTRY_COMPARE_WITH_TIMEOUT(where->property("text").toString(), QString("Page 2 of 3"), 8000);
        QCOMPARE(disc->mapToScene(QPointF()), discAt);
        QTest::mouseClick(window, Qt::LeftButton, {}, disc->mapToScene(QPointF(disc->width() / 2, disc->height() / 2)).toPoint());
        QVERIFY(!backend.tintPages());
        // D shows two pages side by side, and turns two at a time.
        QTest::keyClick(window, Qt::Key_D);
        QVERIFY(backend.spread());
        QTRY_COMPARE(item(window->contentItem(), "spread")->childItems().size(), 3);
        QCOMPARE(where->property("place").toString(), QString("Pages 2–3 of 3"));
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(backend.section(), 0);
        QTest::keyClick(window, Qt::Key_D);
        QVERIFY(!backend.spread());
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(backend.section(), 1);

        // A locked PDF asks for its password in the window.
        auto *passwordDialog = window->findChild<QObject *>("passwordDialog");
        // The previous PDF may still be rendering from files/paper.pdf.
        backend.openFile(lockPdf(writePdf(dir.path(), 2), "sesame"));
        QTRY_VERIFY(passwordDialog->property("opened").toBool());
        typeInto(window, "sesame");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.sectionCount(), 2);
        QCOMPARE(backend.title(), QString("Paper"));
        QTRY_VERIFY(!passwordDialog->property("visible").toBool());

        // Escape goes back to the library, where both books wait.
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!backend.isOpen());
        auto *shelf = item(window->contentItem(), "shelf");
        QTRY_COMPARE(shelf->property("count").toInt(), 3);
        // A screen reader hears each book as its title and how far it's read,
        // and each filter as a choice, said to be chosen or not.
        QQuickItem *card = shelf->property("currentItem").value<QQuickItem *>();
        QVERIFY(card);
        QAccessibleInterface *cardAccess = QAccessible::queryAccessibleInterface(card);
        QVERIFY(cardAccess);
        QVERIFY(cardAccess->text(QAccessible::Name).contains("%"));
        QCOMPARE(cardAccess->role(), QAccessible::ListItem);
        // The covers go left to right; Right twice is the third book.
        QTest::keyClick(window, Qt::Key_Right);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(shelf->property("currentIndex").toInt(), 2);
        // M marks the book finished, or not, and says which it now is.
        const auto finishedNow = [&] {
            const QString path = window->property("shelf").toList()[2].toMap().value("path").toString();
            for (const QVariant &book : backend.library())
                if (book.toMap().value("path").toString() == path)
                    return book.toMap().value("finished").toBool();
            return false;
        };
        for (int i = 0; i < 2; ++i) {
            QTest::keyClick(window, Qt::Key_M);
            QCOMPARE(window->property("toast").toString(), QString(finishedNow() ? "Finished" : "Not finished"));
        }
        // V shows a list, S another order, Tab other books, / a search.
        QTest::keyClick(window, Qt::Key_V);
        QCOMPARE(backend.libraryView(), QString("list"));
        // V again stands the books on a shelf, where the arrows go along it.
        QTest::keyClick(window, Qt::Key_V);
        QCOMPARE(backend.libraryView(), QString("shelf"));
        // L changes how the spines look, printed round the spine first, and round.
        QCOMPARE(backend.spineStyle(), QString("printed"));
        for (const char *style : {"cover", "wash", "cloth", "printed"}) {
            QTest::keyClick(window, Qt::Key_L);
            QCOMPARE(backend.spineStyle(), QString(style));
        }
        auto *bookshelf = item(window->contentItem(), "bookshelf");
        QTRY_VERIFY(bookshelf->isVisible());
        QCOMPARE(bookshelf->property("count").toInt(), 3);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 1);
        auto *caption = item(window->contentItem(), "shelfCaption");
        QVERIFY(caption);
        QTRY_VERIFY(caption->isVisible());
        QVERIFY(caption->property("text").toString().contains(window->property("shelf").toList()[1].toMap().value("title").toString()));
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(bookshelf->property("currentIndex").toInt(), 0);
        // Space held takes the chosen book out to look at; let go, it goes back.
        QCOMPARE(bookshelf->property("peeking").toInt(), -1);
        QTest::keyPress(window, Qt::Key_Space);
        QCOMPARE(bookshelf->property("peeking").toInt(), 0);
        QVERIFY(!caption->isVisible());
        QTest::keyRelease(window, Qt::Key_Space);
        QCOMPARE(bookshelf->property("peeking").toInt(), -1);
        auto *opening = item(window->contentItem(), "opening");
        // So does the mouse, held on a book, and the held press opens nothing.
        {
            QQuickItem *held = nullptr;
            QMetaObject::invokeMethod(bookshelf, "currentBook", Q_RETURN_ARG(QQuickItem *, held));
            QVERIFY(held);
            const QPoint at = held->mapToScene(QPointF(held->width() / 2, held->height() / 2)).toPoint();
            QTest::mousePress(window, Qt::LeftButton, {}, at);
            QTRY_COMPARE(bookshelf->property("peeking").toInt(), 0);
            QTest::mouseRelease(window, Qt::LeftButton, {}, at);
            QCOMPARE(bookshelf->property("peeking").toInt(), -1);
            QVERIFY(!backend.isOpen());
            // One click takes it down and opens it.
            backend.setTransition("slide");
            QTest::mouseClick(window, Qt::LeftButton, {}, at);
            QTRY_VERIFY(opening->property("running").toBool());
            QTRY_VERIFY_WITH_TIMEOUT(!opening->property("running").toBool(), 5000);
            QTRY_VERIFY(backend.isOpen() || window->findChild<QObject *>("passwordDialog")->property("visible").toBool());
            backend.setTransition("none");
            if (!backend.isOpen()) {
                QTest::keyClick(window, Qt::Key_Escape);
                QTRY_VERIFY(!window->findChild<QObject *>("passwordDialog")->property("visible").toBool());
            } else {
                QTest::keyClick(window, Qt::Key_Escape);
                QTRY_VERIFY(!backend.isOpen());
            }
        }
        // With pages that move, Enter takes a book down and opens it: one
        // that asks no password.
        const QVariantList onShelf = bookshelf->property("model").toList();
        for (int i = 0; i < onShelf.size() && onShelf.at(i).toMap().value("kind") != "markdown"; ++i)
            QTest::keyClick(window, Qt::Key_Right);
        backend.setTransition("slide");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(opening->property("running").toBool());
        QTRY_VERIFY(backend.isOpen());
        QTRY_VERIFY_WITH_TIMEOUT(!opening->property("running").toBool(), 5000);
        QCOMPARE(backend.kind(), QString("markdown"));
        backend.setTransition("none");
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!backend.isOpen());
        // V again turns the books' covers to the room, on the same shelf.
        QTest::keyClick(window, Qt::Key_V);
        QCOMPARE(backend.libraryView(), QString("display"));
        QVERIFY(bookshelf->property("faceOut").toBool());
        // Round to the covers, and on to the list.
        QTest::keyClick(window, Qt::Key_V);
        QCOMPARE(backend.libraryView(), QString("grid"));
        QTest::keyClick(window, Qt::Key_V);
        QCOMPARE(backend.libraryView(), QString("list"));
        QTest::keyClick(window, Qt::Key_S);
        QCOMPARE(backend.librarySort(), QString("title"));
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(backend.libraryFilter(), QString("reading"));
        // With the bar that holds the filters put away, the title says the
        // shelf holds only some books.
        QTRY_VERIFY(item(window->contentItem(), "shelfShowing")->isVisible());
        QCOMPARE(item(window->contentItem(), "shelfShowing")->property("text").toString(), QString("Reading"));
        // Shift+Tab, as a keyboard sends it.
        QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(backend.libraryFilter(), QString("all"));
        // The order's menu lists every order, the one chosen ticked.
        auto *sortMenu = window->findChild<QObject *>("sortMenu");
        QVERIFY(sortMenu);
        QMetaObject::invokeMethod(sortMenu, "open");
        QTRY_VERIFY(sortMenu->property("opened").toBool());
        // Four orders, and the rule before the types, hidden with one type.
        QCOMPARE(sortMenu->property("count").toInt(), 5);
        QQuickItem *rule = nullptr;
        QMetaObject::invokeMethod(sortMenu, "itemAt", Q_RETURN_ARG(QQuickItem *, rule), Q_ARG(int, 4));
        QVERIFY(rule && !rule->isVisible());
        QQuickItem *byAuthor = nullptr;
        QMetaObject::invokeMethod(sortMenu, "itemAt", Q_RETURN_ARG(QQuickItem *, byAuthor), Q_ARG(int, 2));
        QVERIFY(byAuthor);
        QMetaObject::invokeMethod(byAuthor, "triggered");
        QCOMPARE(backend.librarySort(), QString("author"));
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        // The library is searched as a book is: / brings a bar up along
        // the foot, and Escape puts it away again.
        auto *shelfSearch = item(window->contentItem(), "shelfSearch");
        auto *shelfFindBar = item(window->contentItem(), "shelfFindBar");
        QVERIFY(!shelfFindBar->isVisible());
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(shelfSearch->hasActiveFocus());
        QVERIFY(shelfFindBar->isVisible());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!shelfFindBar->isVisible());
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(shelfSearch->hasActiveFocus());
        // The filters and the order are on the bar: Tab steps through the
        // filters from the field, and the bar stays up.
        QVERIFY(!item(window->contentItem(), "shelfShowing")->isVisible());
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(backend.libraryFilter(), QString("reading"));
        QVERIFY(shelfSearch->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Tab, Qt::ShiftModifier);
        QCOMPARE(backend.libraryFilter(), QString("all"));
        QTest::keyClick(window, Qt::Key_Tab);
        QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(backend.libraryFilter(), QString("all"));
        QVERIFY(item(window->contentItem(), "shelfOrder")->isVisible());
        // Choosing an order keeps the bar up, the words' place ready.
        QMetaObject::invokeMethod(sortMenu, "open");
        QTRY_VERIFY(sortMenu->property("opened").toBool());
        QVERIFY(shelfFindBar->isVisible());
        QMetaObject::invokeMethod(sortMenu, "close");
        QTRY_VERIFY(!sortMenu->property("visible").toBool());
        QVERIFY(shelfFindBar->isVisible());
        QTRY_VERIFY(shelfSearch->hasActiveFocus());
        // Typed into the search, a letter is a letter, not a key's action.
        typeInto(window, "long");
        auto *shelfList = item(window->contentItem(), "shelfList");
        QTRY_COMPARE(shelfList->property("count").toInt(), 1);
        // The bar says how many books the words find.
        QCOMPARE(item(window->contentItem(), "shelfFindStatus")->property("text").toString(), QString("1 book"));
        QVERIFY(backend.libraryView() == "list");
        // Enter opens the one found.
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(backend.isOpen());
        QCOMPARE(backend.kind(), QString("markdown"));
        QCOMPARE(backend.section(), 2);

        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QCOMPARE(firstGroup(), QString("Reading"));
        // ? puts it away as it brought it.
        QTest::keyClick(window, '?');
        QTRY_VERIFY(!help->property("visible").toBool());
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        // Escape closes it even when something behind it has the keys.
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(window, "giveKeysBack"));
        QTRY_VERIFY(!help->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        QVERIFY(backend.isOpen());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(OmareadTests)
#include "omaread_tests.moc"
