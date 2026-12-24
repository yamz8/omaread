#include "textflow.h"

#include <QAbstractTextDocumentLayout>
#include <QQmlEngine>
#include <QSGGeometryNode>
#include <QSGTextureMaterial>
#include <QSGTextureProvider>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTextList>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace {

// The line a character is on, or none.
const TextFlow::Line *lineWith(const QList<TextFlow::Line> &lines, int character) {
    auto it = std::upper_bound(lines.begin(), lines.end(), character,
                               [](int c, const TextFlow::Line &line) { return c < line.start; });
    if (it == lines.begin())
        return nullptr;
    --it;
    return character < it->end ? &*it : nullptr;
}

// The place of a stretch of a line's characters.
QRectF placeOf(const TextFlow::Line &line, int start, int end) {
    const double a = line.edges[start - line.start], b = line.edges[end - line.start];
    return QRectF(std::min(a, b), line.box.y(), std::abs(b - a), line.box.height());
}

// Words crossing the others are fainter the further they go across, in this
// many steps, each drawn over the one before.
constexpr int steps = 5;

// Pieces of one picture, each drawn at a place of its own.
class PiecesNode : public QSGGeometryNode {
public:
    PiecesNode() : m_geometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 0) {
        m_geometry.setDrawingMode(QSGGeometry::DrawTriangles);
        setGeometry(&m_geometry);
        setMaterial(&m_material);
        m_material.setFlag(QSGMaterial::Blending);
        m_material.setFiltering(QSGTexture::Linear);
        setFlag(QSGNode::UsePreprocess);
    }
    void preprocess() override {
        if (auto *live = qobject_cast<QSGDynamicTexture *>(m_material.texture()); live && live->updateTexture())
            markDirty(QSGNode::DirtyMaterial);
    }
    // Each piece: where it is in the picture, and where it's drawn.
    void set(QSGTexture *texture, const QList<std::pair<QRectF, QRectF>> &pieces, const QSizeF &picture) {
        const bool drawn = texture && !picture.isEmpty();
        if (drawn && m_material.texture() != texture) {
            m_material.setTexture(texture);
            markDirty(QSGNode::DirtyMaterial);
        }
        m_geometry.allocate(drawn ? int(pieces.size()) * 6 : 0);
        auto *v = m_geometry.vertexDataAsTexturedPoint2D();
        const QRectF whole = drawn ? texture->normalizedTextureSubRect() : QRectF();
        for (int i = 0; drawn && i < pieces.size(); ++i, v += 6) {
            const auto &[from, to] = pieces[i];
            const float l = whole.x() + from.left() / picture.width() * whole.width();
            const float r = whole.x() + from.right() / picture.width() * whole.width();
            const float t = whole.y() + from.top() / picture.height() * whole.height();
            const float b = whole.y() + from.bottom() / picture.height() * whole.height();
            v[0].set(to.left(), to.top(), l, t);
            v[1].set(to.right(), to.top(), r, t);
            v[2].set(to.left(), to.bottom(), l, b);
            v[3] = v[1];
            v[4].set(to.right(), to.bottom(), r, b);
            v[5] = v[2];
        }
        markDirty(QSGNode::DirtyGeometry);
    }

private:
    QSGGeometry m_geometry;
    QSGTextureMaterial m_material;
};

QList<TextFlow::Page> pagesFrom(const QVariantList &pages) {
    QList<TextFlow::Page> list;
    for (const QVariant &page : pages) {
        const QVariantMap p = page.toMap();
        list << TextFlow::Page{QPointF(p["x"].toDouble(), p["y"].toDouble()), p["from"].toDouble(), p["to"].toDouble()};
    }
    return list;
}

} // namespace

TextFlow::TextFlow(QQuickItem *parent) : QQuickItem(parent) { setFlag(ItemHasContents); }

void TextFlow::registerType() { qmlRegisterType<TextFlow>("Omaread", 1, 0, "TextFlow"); }

QList<TextFlow::Line> TextFlow::linesOf(const QTextDocument &document, const QList<Page> &pages, double height) {
    QList<Line> lines;
    if (pages.isEmpty())
        return lines;
    const Page &first = pages.first(), &last = pages.last();
    auto *layout = document.documentLayout();
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QRectF box = layout->blockBoundingRect(block);
        if (box.bottom() < first.from - 2 * height || box.top() > last.to + 3 * height)
            continue;
        const QTextLayout *set = block.layout();
        const QString text = block.text();
        for (int i = 0; set && i < set->lineCount(); ++i) {
            const QTextLine line = set->lineAt(i);
            if (line.textLength() <= 0)
                continue;
            Line l;
            l.start = block.position() + line.textStart();
            l.end = l.start + line.textLength();
            const double top = box.top() + line.y();
            // Before the pages a line is above the reading area, after them
            // below it, on from the last page: the first line that is on none
            // is just out of sight.
            QPointF at(first.at.x(), top - first.from);
            if (top >= first.from - 0.5) {
                const auto page = std::find_if(pages.begin(), pages.end(), [&](const Page &p) { return top < p.to; });
                l.shown = page != pages.end();
                at = l.shown ? page->at + QPointF(0, top - page->from) : QPointF(last.at.x(), height + top - last.to);
            }
            l.column = at.x();
            l.box = QRectF(at.x() + box.left() + line.x(), at.y(), line.width(), line.height());
            for (int c = line.textStart(); c <= line.textStart() + line.textLength(); ++c)
                l.edges << at.x() + box.left() + line.cursorToX(c);
            bool space = true;
            for (int c = line.textStart(); c < line.textStart() + line.textLength(); ++c) {
                const bool here = text[c].isSpace();
                if (space && !here)
                    l.words << block.position() + c;
                else if (!space && here)
                    l.gaps << block.position() + c;
                space = here;
            }
            if (i == 0 && block.textList())
                l.marker = 2.2 * line.height();
            lines << l;
        }
    }
    return lines;
}

QList<TextFlow::Run> TextFlow::runsBetween(const QList<Line> &before, const QList<Line> &after, double height) {
    // Every place a run can end: a word's start, or a line's, in either.
    QList<int> cuts;
    for (const QList<Line> *lines : {&before, &after})
        for (const Line &line : *lines) {
            if (line.shown)
                cuts << line.words;
            cuts << line.start << line.end;
        }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

    QList<Run> runs;
    const Line *lastFrom = nullptr, *lastTo = nullptr;
    for (int i = 0; i + 1 < cuts.size(); ++i) {
        const int start = cuts[i], end = cuts[i + 1];
        const Line *from = lineWith(before, start), *to = lineWith(after, start);
        if (!(from && from->shown) && !(to && to->shown)) {
            lastFrom = lastTo = nullptr;
            continue;
        }
        // The space a line ends with has no width there, so it is no part of
        // the run; elsewhere it is, for a highlight to run on across it.
        int stop = end;
        for (const Line *line : {from, to})
            if (line && end == line->end && !line->gaps.isEmpty() && line->gaps.last() > start
                && (line->words.isEmpty() || line->words.last() < line->gaps.last()))
                stop = std::min(stop, line->gaps.last());
        Run run{start, end, {}, {}, from && from->shown, to && to->shown};
        if (from)
            run.from = placeOf(*from, start, stop);
        if (to)
            run.to = placeOf(*to, start, stop);
        // From further off than was looked at: from beyond the nearer edge.
        if (!from)
            run.from = run.to.translated(0, before.isEmpty() || start >= before.last().end ? height : -height);
        if (!to)
            run.to = run.from.translated(0, after.isEmpty() || start >= after.last().end ? height : -height);
        // A whole line going as it is, as a heading does, has nothing in its way.
        if (from && to && !(start == from->start && start == to->start && end == from->end && end == to->end)) {
            const double along = (run.to.x() - to->column) - (run.from.x() - from->column);
            run.across = std::min(1.0, std::abs(along) / (3 * from->box.height()));
        }
        for (const Line *line : {from, to})
            if (line && line->marker > 0 && start == line->start) {
                run.from.setLeft(run.from.left() - line->marker);
                run.to.setLeft(run.to.left() - line->marker);
                break;
            }
        // Along with the words before, when they keep to a line together.
        if (!runs.isEmpty() && from == lastFrom && to == lastTo && runs.last().end == start && from && to) {
            Run &last = runs.last();
            const QPointF went = run.to.topLeft() - run.from.topLeft(), lastWent = last.to.topLeft() - last.from.topLeft();
            if (std::abs(went.x() - lastWent.x()) < 0.5 && std::abs(run.from.width() - run.to.width()) < 1) {
                last.end = end;
                last.from |= run.from;
                last.to |= run.to;
                continue;
            }
        }
        lastFrom = from;
        lastTo = to;
        runs << run;
    }
    return runs;
}

void TextFlow::leave(QQuickTextDocument *document, const QVariantList &pages) {
    m_runs.clear();
    m_left = document ? linesOf(*document->textDocument(), pagesFrom(pages), height()) : QList<Line>();
    // Until the text is set anew, the page stays as it was.
    m_runs = runsBetween(m_left, m_left, height());
    update();
}

void TextFlow::arrive(QQuickTextDocument *document, const QVariantList &pages) {
    if (!document)
        return;
    m_runs = runsBetween(m_left, linesOf(*document->textDocument(), pagesFrom(pages), height()), height());
    update();
}

void TextFlow::clear() {
    m_left.clear();
    m_runs.clear();
    update();
}

void TextFlow::setBefore(QQuickItem *item) {
    m_before = item;
    update();
}

void TextFlow::setAfter(QQuickItem *item) {
    m_after = item;
    update();
}

void TextFlow::setProgress(qreal progress) {
    if (progress == m_progress)
        return;
    m_progress = progress;
    update();
}

QSGNode *TextFlow::updatePaintNode(QSGNode *old, UpdatePaintNodeData *) {
    if (m_runs.isEmpty()) {
        delete old;
        return nullptr;
    }
    if (!old) {
        old = new QSGNode;
        for (int i = 0; i < steps; ++i) {
            auto *step = new QSGOpacityNode;
            step->appendChildNode(new PiecesNode);
            step->appendChildNode(new PiecesNode);
            old->appendChildNode(step);
        }
    }
    // Words on both pages change from the one picture to the other on the way,
    // so at either end they are, to the pixel, what the page shows.
    const bool late = m_progress >= 0.5;
    QList<std::pair<QRectF, QRectF>> pieces[steps][2];
    for (const Run &run : m_runs) {
        const bool useAfter = run.arrives && (late || !run.left);
        // A letter that leans out of its own width is drawn whole.
        const double lean = run.from.height() * 0.06;
        QRectF from = useAfter ? run.to : run.from;
        QSizeF size = from.size();
        // A picture in the text is as wide as its column lets it be.
        if (std::abs(run.from.width() - run.to.width()) >= 1 || std::abs(run.from.height() - run.to.height()) >= 1)
            size = run.from.size() + (run.to.size() - run.from.size()) * m_progress;
        QRectF at(run.from.topLeft() + (run.to.topLeft() - run.from.topLeft()) * m_progress, size);
        if (at.bottom() < 0 || at.top() > height())
            continue;
        from.adjust(-lean, 0, 0, 0);
        at.adjust(-lean, 0, 0, 0);
        pieces[steps - 1 - int(std::lround(run.across * (steps - 1)))][useAfter] << std::pair(from, at);
    }
    const auto texture = [](const QPointer<QQuickItem> &item) {
        return item && item->isTextureProvider() ? item->textureProvider()->texture() : nullptr;
    };
    // Lines cross as soon as they set off, and are clear of each other only as
    // they land, so the faint ones are faint for most of the way.
    const double crossing = std::min(1.0, 1.8 * std::sin(m_progress * M_PI));
    auto *step = static_cast<QSGOpacityNode *>(old->firstChild());
    for (int i = 0; i < steps; ++i, step = static_cast<QSGOpacityNode *>(step->nextSibling())) {
        const double across = double(steps - 1 - i) / (steps - 1);
        step->setOpacity(1 - 0.85 * across * crossing);
        static_cast<PiecesNode *>(step->firstChild())->set(texture(m_before), pieces[i][0], size());
        static_cast<PiecesNode *>(step->lastChild())->set(texture(m_after), pieces[i][1], size());
    }
    return old;
}
