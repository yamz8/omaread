#include "speech.h"

#include <QRegularExpression>
#include <QSet>
#include <QTextBoundaryFinder>

#include <algorithm>
#include <cmath>
#include <limits>

namespace Speech {

namespace {

// About nine seconds of speech. The voice makes one sound at a time and finishes
// what it has begun even when nobody waits for it any more, so a longer piece
// would keep a reader who goes elsewhere waiting.
constexpr int longSentence = 140;

// Where a paragraph, a table's cell or a picture ends the words before it.
bool breaks(QChar c) {
    return c == QChar::ParagraphSeparator || c == u'\n' || c == QChar(0xfdd0) || c == QChar(0xfdd1);
}

// Said as nothing: a picture's place, soft hyphens and joiners.
bool silent(QChar c) {
    return c == QChar::ObjectReplacementCharacter || c == QChar(0x00ad) || c == QChar(0x200b) || c == QChar(0x2060)
           || c == QChar(0xfeff);
}

// Whether a stop at the end of these words only shortens the last of them, as
// in "Mr." or "K.", so the sentence goes on.
bool shortened(QStringView words) {
    static const QSet<QString> known{"mr",  "mrs", "ms",  "dr",   "st",   "prof", "rev",  "hon", "capt", "col", "gen", "lt",
                                     "sgt", "sr",  "jr",  "messrs", "mme", "mlle", "vs",  "viz", "cf",   "no",  "vol",
                                     "pp",  "ch",  "fig", "ed",   "esq",  "etc",  "e.g",  "i.e", "a.m",  "p.m"};
    qsizetype end = words.size();
    while (end > 0 && words[end - 1].isSpace())
        --end;
    if (end == 0 || words[end - 1] != u'.')
        return false;
    --end;
    qsizetype start = end;
    while (start > 0 && !words[start - 1].isSpace() && words[start - 1] != QChar(0x2014))
        --start;
    while (start < end && !words[start].isLetterOrNumber())
        ++start;
    const QStringView word = words.mid(start, end - start);
    // An initial, but not the pronoun, which ends many a sentence.
    if (word.size() == 1 && word[0].isUpper())
        return word[0] != u'I';
    return known.contains(word.toString().toLower());
}

// The words of a stretch, as said: spaces drawn together, silent marks left
// out, each word keeping its place in the text.
Piece take(const QString &text, int from, int to, const QList<bool> &skipped) {
    Piece piece;
    int i = from;
    while (i < to) {
        while (i < to && (text[i].isSpace() || silent(text[i]) || skipped[i]))
            ++i;
        if (i >= to)
            break;
        Word word;
        word.start = i;
        QString said;
        bool spoken = false;
        while (i < to && !text[i].isSpace()) {
            if (!silent(text[i]) && !skipped[i]) {
                said += text[i];
                spoken = spoken || text[i].isLetterOrNumber() || text[i].isSurrogate();
                word.end = i + 1;
                // Words a dash joins are said, and marked, apart.
                if (text[i] == QChar(0x2014) && spoken) {
                    ++i;
                    break;
                }
            }
            ++i;
        }
        // A mark alone belongs to the word before it: "word —".
        if (!piece.say.isEmpty() && !piece.say.endsWith(QChar(0x2014)))
            piece.say += ' ';
        word.from = int(piece.say.size());
        piece.say += said;
        word.to = int(piece.say.size());
        if (spoken)
            piece.words << word;
        else if (!piece.words.isEmpty())
            piece.words.last().to = word.to;
    }
    if (!piece.words.isEmpty()) {
        piece.start = piece.words.first().start;
        piece.end = piece.words.last().end;
    }
    return piece;
}

// How strong a pause the word ends with: 0 for none, up to 3 for a full stop.
int pauseAfter(const QString &say, const Word &word) {
    for (int i = word.to - 1; i >= word.from; --i) {
        const QChar c = say[i];
        if (QStringView(u".!?…。！？").contains(c))
            return 3;
        if (QStringView(u";:—–；：").contains(c))
            return 2;
        if (QStringView(u",，、)").contains(c))
            return 1;
        if (c.isLetterOrNumber())
            return 0;
    }
    return 0;
}

Piece part(const Piece &whole, qsizetype first, qsizetype last) {
    Piece piece;
    piece.start = whole.start;
    piece.end = whole.end;
    const int from = first == 0 ? 0 : whole.words[first].from;
    const int to = last + 1 < whole.words.size() ? whole.words[last + 1].from : int(whole.say.size());
    piece.say = whole.say.mid(from, to - from).trimmed();
    for (qsizetype i = first; i <= last; ++i) {
        Word word = whole.words[i];
        word.from -= from;
        word.to = std::min(word.to - from, int(piece.say.size()));
        piece.words << word;
    }
    // The pause its comma would have had, were it said in one.
    piece.rest = last + 1 < whole.words.size() ? 110 * std::min(2, pauseAfter(whole.say, whole.words[last])) : whole.rest;
    return piece;
}

// Cut at the pause nearest the middle, again and again, until every part is short enough.
void shorten(const Piece &piece, QList<Piece> *out) {
    if (piece.say.size() <= longSentence) {
        *out << piece;
        return;
    }
    const int middle = int(piece.say.size()) / 2;
    qsizetype best = -1;
    int least = std::numeric_limits<int>::max();
    for (qsizetype i = 0; i + 1 < piece.words.size(); ++i) {
        const int strength = pauseAfter(piece.say, piece.words[i]);
        // A word's end will do only where there's no comma anywhere near.
        const int cost = std::abs(piece.words[i].to - middle) + (strength == 0 ? longSentence : strength == 1 ? 30 : 0);
        if (cost < least) {
            least = cost;
            best = i;
        }
    }
    if (best < 0) {
        *out << piece;
        return;
    }
    shorten(part(piece, 0, best), out);
    shorten(part(piece, best + 1, piece.words.size() - 1), out);
}

// About how long a word takes to say, in any unit: its letters, a little for
// itself, and more for a number, which is said in words.
double length(const QString &say, const Word &word) {
    // Small words are hurried over, in English most of all.
    static const QSet<QString> small{"a",   "an",  "the", "of",   "to",   "in",  "on",   "at",  "and", "or",  "but", "as",
                                     "is",  "was", "are", "were", "be",   "been", "it",  "its", "he",  "she", "him", "his",
                                     "her", "i",   "am",  "that", "with", "for", "from", "by",  "had", "has", "have", "not",
                                     "you", "we",  "they", "them", "this", "so",  "if",  "than", "which", "who", "into"};
    QString plain;
    for (int i = word.from; i < word.to; ++i)
        if (say[i].isLetter())
            plain += say[i].toLower();
    double weight = 0.8;
    bool vowelBefore = false;
    for (int i = word.from; i < word.to; ++i) {
        const QChar c = say[i].toLower();
        if (c.isDigit()) {
            weight += 4;
        } else if (c.isLetter()) {
            const bool vowel = QStringView(u"aeiouyáéíóúàèìòùäëïöüâêîôûæœøåаеёиоуыэюя").contains(c);
            // A beat for each syllable, and less for the letters around it.
            weight += vowel && !vowelBefore ? 1.7 : 0.65;
            // Scripts written without letters' run: each sign a syllable.
            if (c.script() == QChar::Script_Han || c.script() == QChar::Script_Hiragana
                || c.script() == QChar::Script_Katakana || c.script() == QChar::Script_Hangul)
                weight += 1.5;
            vowelBefore = vowel;
        }
    }
    if (small.contains(plain))
        weight *= 0.72;
    // And the last word before a pause is drawn out.
    if (pauseAfter(say, word) > 0)
        weight *= 1.3;
    return weight;
}

QList<float> levels(const QByteArray &pcm, int samples) {
    const auto *data = reinterpret_cast<const qint16 *>(pcm.constData());
    const qsizetype count = pcm.size() / 2;
    QList<float> levels;
    levels.reserve(count / samples + 1);
    for (qsizetype i = 0; i < count; i += samples) {
        const qsizetype end = std::min(count, i + samples);
        double sum = 0;
        for (qsizetype j = i; j < end; ++j)
            sum += double(data[j]) * data[j];
        levels << float(std::sqrt(sum / double(end - i)) / 32768);
    }
    return levels;
}

// What counts as silence beside this sound's loud parts.
float hush(QList<float> levels) {
    if (levels.isEmpty())
        return 0;
    const auto loud = levels.begin() + (levels.size() - 1) * 9 / 10;
    std::nth_element(levels.begin(), loud, levels.end());
    return std::max(0.0015f, *loud * 0.05f);
}

// A chapter's number is said as one: "VII" alone is read out as "Roman seven".
void sayNumeral(Piece *heading) {
    static const QRegularExpression numbered(
        "^(?:(?:chapter|part|book|volume|act|scene|canto|section|letter)\\s+)?((C{0,3})(XC|XL|L?X{0,3})(IX|IV|V?I{0,3}))\\.?$");
    static const QRegularExpression named("^(chapter|part|book|volume|act|scene|canto|section|letter)\\b", QRegularExpression::CaseInsensitiveOption);
    // The word before it in any case, the numeral in capitals only.
    QString said = heading->say;
    if (const auto name = named.match(said); name.hasMatch())
        said.replace(0, name.capturedLength(), name.captured().toLower());
    const auto match = numbered.match(said);
    const QString numeral = match.captured(1);
    // "C" or "L" alone is a letter, as over the names in an index.
    if (numeral.isEmpty() || numeral == "C" || numeral == "L")
        return;
    int number = 0, before = 0;
    for (qsizetype i = numeral.size() - 1; i >= 0; --i) {
        const QChar c = numeral[i];
        const int value = c == u'C' ? 100 : c == u'L' ? 50 : c == u'X' ? 10 : c == u'V' ? 5 : 1;
        number += value < before ? -value : value;
        before = std::max(before, value);
    }
    Word &word = heading->words.last();
    const QString digits = QString::number(number);
    const int from = int(match.capturedStart(1));
    heading->say.replace(from, numeral.size(), digits);
    word.from = from;
    word.to = int(heading->say.size());
}

} // namespace

QList<Piece> split(const QString &text, const QList<Skip> &skips) {
    QList<bool> skipped(text.size(), false);
    for (const Skip &skip : skips)
        for (int i = std::max(0, skip.start); i < std::min(int(text.size()), skip.end); ++i)
            skipped[i] = true;

    QList<Piece> pieces;
    int from = 0;
    while (from < text.size()) {
        int to = from;
        while (to < text.size() && !breaks(text[to]))
            ++to;
        // A note's number hides the sentence's end: "quickly.1 The".
        QString paragraph = text.mid(from, to - from);
        for (int i = from; i < to; ++i)
            if (skipped[i])
                paragraph[i - from] = u' ';
        QTextBoundaryFinder finder(QTextBoundaryFinder::Sentence, paragraph);
        QList<Piece> sentences;
        int start = 0;
        while (start < paragraph.size()) {
            const int end = int(finder.toNextBoundary());
            if (end < 0)
                break;
            if (end < paragraph.size()) {
                // "Mr. Smith" is one sentence, and so is "“What?” he asked."
                qsizetype next = end;
                while (next < paragraph.size() && !paragraph[next].isLetterOrNumber())
                    ++next;
                const QStringView words = QStringView(paragraph).mid(start, end - start);
                if (shortened(words) || (next < paragraph.size() && paragraph[next].isLower()))
                    continue;
            }
            Piece piece = take(text, from + start, from + end, skipped);
            piece.rest = 220;
            if (!piece.words.isEmpty())
                sentences << piece;
            start = end;
        }
        if (!sentences.isEmpty()) {
            Piece &last = sentences.last();
            const bool ended = pauseAfter(last.say, last.words.last()) == 3;
            // A heading ends in no stop. Said with one, the voice comes to rest on it.
            if (!ended && last.say.back().isLetterOrNumber())
                last.say += '.';
            last.rest = ended ? 480 : 750;
            if (sentences.size() == 1)
                sayNumeral(&last);
        }
        for (const Piece &sentence : std::as_const(sentences))
            shorten(sentence, &pieces);
        from = to + 1;
    }
    return pieces;
}

QList<Piece> openShort(const Piece &piece) {
    if (piece.words.size() < 12)
        return {piece};
    constexpr qsizetype soon = 16;
    static const QSet<QString> breath{"and", "but", "which", "who", "whom", "when", "while", "where", "because", "until", "though", "although"};
    const auto word = [&](qsizetype i) { return piece.say.mid(piece.words[i].from, piece.words[i].to - piece.words[i].from).toLower(); };
    qsizetype comma = -1, breathed = -1;
    for (qsizetype i = 2; i + 3 < piece.words.size() && comma < 0; ++i) {
        if (pauseAfter(piece.say, piece.words[i]) > 0)
            comma = i;
        // "The garret in which he lodged" is parted before "in".
        const bool pair = word(i + 2) == "which" || word(i + 2) == "whom";
        if (breathed < 0 && i >= 5 && i < soon && (breath.contains(word(i + 1)) || pair))
            breathed = i;
    }
    const qsizetype at = comma >= 0 && (comma < soon || breathed < 0) ? comma : breathed;
    if (at < 0)
        return {piece};
    return {part(piece, 0, at), part(piece, at + 1, piece.words.size() - 1)};
}

QByteArray trim(const QByteArray &pcm, int rate) {
    const int frame = rate / 100;
    const QList<float> heard = levels(pcm, frame);
    const float quiet = hush(heard);
    qsizetype first = 0, last = heard.size();
    while (first < last && heard[first] < quiet)
        ++first;
    while (last > first && heard[last - 1] < quiet)
        --last;
    if (first >= last)
        return {};
    // A little is kept, so no soft consonant loses its start or its end.
    first = std::max<qsizetype>(0, first - 4);
    last = std::min(heard.size(), last + 8);
    return pcm.mid(first * frame * 2, (last - first) * frame * 2);
}

void timeWords(Piece *piece, const QByteArray &pcm, int rate) {
    if (piece->words.isEmpty() || rate <= 0)
        return;
    constexpr int step = 10;
    const QList<float> heard = levels(pcm, rate * step / 1000);
    const float quiet = hush(heard);
    qsizetype first = 0, last = heard.size();
    while (first < last && heard[first] < quiet)
        ++first;
    while (last > first && heard[last - 1] < quiet)
        --last;

    struct Gap {
        qsizetype from, to;
    };
    QList<Gap> gaps;
    // How much was said by each moment, silences left out, to share by.
    QList<int> voiced(heard.size() + 1, 0);
    for (qsizetype i = 0; i < heard.size();) {
        qsizetype j = i;
        while (j < heard.size() && heard[j] < quiet)
            ++j;
        const bool gap = i >= first && j <= last && j - i >= 5;
        if (gap)
            gaps << Gap{i, j};
        const qsizetype to = std::max(j, i + 1);
        for (qsizetype k = i; k < to; ++k)
            voiced[k + 1] = voiced[k] + (gap || k < first || k >= last ? 0 : 1);
        i = to;
    }

    const qsizetype count = piece->words.size();
    QList<double> weight{0};
    for (const Word &word : std::as_const(piece->words))
        weight << weight.last() + length(piece->say, word);
    const double total = std::max(1, voiced.last());

    // The words a pause may follow, matched in order to the silences heard:
    // each close to where its words' length puts it, long ones to stops.
    struct Stop {
        qsizetype word;
        int strength;
        double expected;
    };
    QList<Stop> stops;
    for (qsizetype i = 0; i + 1 < count; ++i)
        if (const int strength = pauseAfter(piece->say, piece->words[i]))
            stops << Stop{i, strength, weight[i + 1] / weight.last() * total};
    const qsizetype rows = stops.size(), columns = gaps.size();
    QList<QList<double>> cost(rows + 1, QList<double>(columns + 1, 0));
    QList<QList<bool>> matched(rows + 1, QList<bool>(columns + 1, false));
    const double reach = std::max(35.0, total * 0.16);
    for (qsizetype r = 1; r <= rows; ++r)
        cost[r][0] = cost[r - 1][0] + 0.35 * stops[r - 1].strength;
    for (qsizetype c = 1; c <= columns; ++c)
        cost[0][c] = cost[0][c - 1] + std::min(1.0, double(gaps[c - 1].to - gaps[c - 1].from) / 25);
    for (qsizetype r = 1; r <= rows; ++r)
        for (qsizetype c = 1; c <= columns; ++c) {
            const Gap &gap = gaps[c - 1];
            const Stop &stop = stops[r - 1];
            const double silence = std::min(1.0, double(gap.to - gap.from) / 25);
            const double off = std::abs(voiced[gap.from] - stop.expected) / reach;
            const double unsaid = cost[r - 1][c] + 0.35 * stop.strength;
            const double unwritten = cost[r][c - 1] + silence;
            const double both = off > 1 ? std::numeric_limits<double>::max() : cost[r - 1][c - 1] + off * 0.8;
            cost[r][c] = std::min({unsaid, unwritten, both});
            matched[r][c] = both <= unsaid && both <= unwritten;
        }
    struct Anchor {
        qsizetype words;
        qsizetype before, after;
    };
    QList<Anchor> anchors{{count, last, last}};
    for (qsizetype r = rows, c = columns; r > 0 && c > 0;) {
        if (matched[r][c]) {
            anchors.prepend({stops[r - 1].word + 1, gaps[c - 1].from, gaps[c - 1].to});
            --r;
            --c;
        } else if (cost[r][c] == cost[r - 1][c] + 0.35 * stops[r - 1].strength) {
            --r;
        } else {
            --c;
        }
    }
    anchors.prepend({0, first, first});

    for (qsizetype a = 0; a + 1 < anchors.size(); ++a) {
        const Anchor &from = anchors[a], &to = anchors[a + 1];
        const double span = voiced[to.before] - voiced[from.after];
        const double share = weight[to.words] - weight[from.words];
        qsizetype at = from.after;
        auto moment = [&](qsizetype word) {
            const double due = voiced[from.after] + span * (weight[word] - weight[from.words]) / std::max(0.001, share);
            while (at < to.before && voiced[at + 1] <= due)
                ++at;
            return int(at) * step;
        };
        for (qsizetype i = from.words; i < to.words; ++i) {
            piece->words[i].at = i == from.words ? int(from.after) * step : moment(i);
            piece->words[i].until = i + 1 == to.words ? int(to.before) * step : moment(i + 1);
        }
    }
}

QList<float> loudness(const QByteArray &pcm, int rate) {
    QList<float> heard = levels(pcm, rate / 50);
    float peak = 0.05f;
    for (float level : std::as_const(heard))
        peak = std::max(peak, level);
    // As the ear hears it: a voice half as loud is far more than half there.
    for (float &level : heard)
        level = std::sqrt(level / peak);
    return heard;
}

} // namespace Speech
