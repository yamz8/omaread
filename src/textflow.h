#pragma once

#include <QList>
#include <QPointer>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QRectF>
#include <QVariantList>

class QTextDocument;

// A page set anew, as when a book open at one page is opened at two: the words
// go from where they stood to where they now stand, rather than jump. Words
// that keep to one line in both settings go together, as a run, and those that
// were on no page come from beyond its edge, where they would have been.
//
// The runs are cut from two pictures of the reading area, before and after, at
// their own size, so they are the very letters the pages show at either end.
class TextFlow : public QQuickItem {
    Q_OBJECT
    // The pictures: items that provide a texture, as ShaderEffectSource does.
    Q_PROPERTY(QQuickItem *before MEMBER m_before WRITE setBefore)
    Q_PROPERTY(QQuickItem *after MEMBER m_after WRITE setAfter)
    // How far the words have gone, from 0 to 1.
    Q_PROPERTY(qreal progress MEMBER m_progress WRITE setProgress)
public:
    // A line as it's set: its characters and its place in the reading area.
    struct Line {
        int start = 0, end = 0;
        QRectF box;              // where the line is, as tall as its spacing
        QList<double> edges;     // the left or right edge of each character, and the last's other
        QList<int> words;        // where its words start
        QList<int> gaps;         // where the space after each of them starts
        double marker = 0;       // room before it for a list's bullet or number
        double column = 0;       // the left of its page's text
        bool shown = false;      // on one of the pages, not beyond their edges
    };
    // Words that go together, from one place to the other.
    struct Run {
        int start = 0, end = 0;
        QRectF from, to;
        bool left = false, arrives = false;   // shown before, shown after
        // How far it goes across the others, from 0, keeping its place along
        // the line, to 1, as words that go from a line's end to the next's start.
        double across = 0;
    };
    // A page on view: where its text starts in the reading area, and the part
    // of the chapter it holds, by height.
    struct Page {
        QPointF at;
        double from = 0, to = 0;
    };

    explicit TextFlow(QQuickItem *parent = nullptr);
    static void registerType();

    // The lines on the pages, and enough of those before and after them to
    // know where words that come to the pages come from.
    static QList<Line> linesOf(const QTextDocument &document, const QList<Page> &pages, double height);
    static QList<Run> runsBetween(const QList<Line> &before, const QList<Line> &after, double height);

    // Called with the pages on view before the text is set anew, and after.
    // Each page is {x, y, from, to}.
    Q_INVOKABLE void leave(QQuickTextDocument *document, const QVariantList &pages);
    Q_INVOKABLE void arrive(QQuickTextDocument *document, const QVariantList &pages);
    Q_INVOKABLE void clear();

    void setBefore(QQuickItem *item);
    void setAfter(QQuickItem *item);
    void setProgress(qreal progress);

protected:
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override;

private:
    QPointer<QQuickItem> m_before, m_after;
    qreal m_progress = 0;
    QList<Line> m_left;
    QList<Run> m_runs;
};
