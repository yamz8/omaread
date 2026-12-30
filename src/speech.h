#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

// What is read aloud, apart from the voice that reads it: a chapter's text cut
// into pieces to say, and when each word is said in the sound that comes back.
namespace Speech {

// One word: where it stands in the chapter's text, where in what is said, and
// when it is said, in milliseconds from the start of the piece's sound.
struct Word {
    int start = 0;
    int end = 0;
    int from = 0;
    int to = 0;
    int at = 0;
    int until = 0;
};

// A piece said in one breath: a sentence, or a part of a long one. The
// sentence is where it stands whole, which the page marks.
struct Piece {
    int start = 0;
    int end = 0;
    QString say;
    QList<Word> words;
    // The silence after it, in milliseconds: longer after a paragraph.
    int rest = 0;
};

// A stretch of the text left unsaid, such as a footnote's number.
struct Skip {
    int start = 0;
    int end = 0;
};

// The text cut into pieces, as QTextDocument::toRawText() gives it, so places
// count as the document's do. Headings are not told apart from paragraphs.
QList<Piece> split(const QString &text, const QList<Skip> &skips = {});

// The same piece in two, the first short, so its sound is ready sooner: parted
// at a comma, or where a reader would take a breath when none comes soon. The
// piece alone when it's short, or has neither.
QList<Piece> openShort(const Piece &piece);

// Sound without the silence around it: 16-bit mono samples.
QByteArray trim(const QByteArray &pcm, int rate);

// Sets when each word is said. The voice doesn't tell, so it's worked out:
// the pauses heard are matched to the commas and stops, and the words between
// two of them share the time by how long they are to say.
void timeWords(Piece *piece, const QByteArray &pcm, int rate);

// How loud the sound is, from 0 to 1, a value for each 20 milliseconds.
QList<float> loudness(const QByteArray &pcm, int rate);

} // namespace Speech
