#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

#include "speech.h"
#include "voiceoutput.h"

class QNetworkReply;

// Reads a chapter aloud, in the voice Omarchy runs on this computer, and
// tells which sentence and which word is being said. The words go to that
// voice, at an address on this machine, and nowhere else.
//
// The voice is woken when it's first needed, held while it reads, and put
// back to sleep some time after, when it was Omaread that woke it.
class Speaker : public QObject {
    Q_OBJECT
    // "off", "waking" while the voice loads, "playing" or "paused".
    Q_PROPERTY(QString state READ stateName NOTIFY stateChanged)
    Q_PROPERTY(bool active READ active NOTIFY stateChanged)
    // Meant to be speaking, but the sound isn't ready yet.
    Q_PROPERTY(bool waiting READ waiting NOTIFY waitingChanged)
    // The sentence and the word being said, as places in the text; -1 for none.
    Q_PROPERTY(int sentenceStart READ sentenceStart NOTIFY sentenceChanged)
    Q_PROPERTY(int sentenceEnd READ sentenceEnd NOTIFY sentenceChanged)
    Q_PROPERTY(int wordStart READ wordStart NOTIFY wordChanged)
    Q_PROPERTY(int wordEnd READ wordEnd NOTIFY wordChanged)
    // How loud the voice is right now, from 0 to 1.
    Q_PROPERTY(double level READ level NOTIFY levelChanged)
    // The voices to choose from, each an id and a name.
    Q_PROPERTY(QVariantList voices READ voices CONSTANT)
    Q_PROPERTY(QVariantList speeds READ speeds CONSTANT)
    // Whether a voice is being set up.
    Q_PROPERTY(bool settingUp READ settingUp NOTIFY settingUpChanged)

public:
    enum class State { Off, Waking, Playing, Paused };

    explicit Speaker(QObject *parent = nullptr);
    ~Speaker() override;

    // Where Omarchy keeps what it knows of its models and their key, and the
    // command that runs them. The tests have their own, and a silent output.
    void setPlaces(const QString &stateDirectory, const QString &configDirectory, const QString &command);
    void setOutput(VoiceOutput *output);

    QString stateName() const;
    bool active() const { return m_state != State::Off; }
    bool waiting() const { return m_waiting; }
    int sentenceStart() const { return m_sentenceStart; }
    int sentenceEnd() const { return m_sentenceEnd; }
    int wordStart() const { return m_wordStart; }
    int wordEnd() const { return m_wordEnd; }
    double level() const { return m_level; }
    QVariantList voices() const;
    QVariantList speeds() const;
    static QStringList voiceIds();
    static bool isSpeed(double speed);
    bool settingUp() const { return m_setup != nullptr; }

    // The book's language, as "en" or "pt-BR"; empty when it doesn't say.
    void setLanguage(const QString &language);
    void setVoice(const QString &voice);
    void setSpeed(double speed);

    // Reads this text from the word at a place on.
    void read(const QString &text, const QList<Speech::Skip> &skips, int from);

    // Goes to the sentence at a place, or, exactly, to the word there.
    Q_INVOKABLE void moveTo(int place, bool exactly = false);
    Q_INVOKABLE void pause();
    Q_INVOKABLE void resume();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void nextSentence();
    Q_INVOKABLE void previousSentence();
    // Has Omarchy fetch a voice for the book's language.
    Q_INVOKABLE void setUp();

signals:
    void stateChanged();
    void waitingChanged();
    void sentenceChanged();
    void wordChanged();
    void levelChanged();
    void settingUpChanged();
    // The text has been read to its end.
    void finished();
    // No voice for the book's language is set up on this computer.
    void voiceMissing();
    // A voice has been set up, and can read.
    void voiceReady();
    // It can't read, and why, as Omarchy says it; empty when it doesn't.
    void failed(const QString &reason);

private:
    struct Found {
        QString recipe;
        QString endpoint;
        bool active = false;
    };
    struct Sound {
        QByteArray pcm;
        int rate = 24000;
    };
    struct Chunk {
        int piece = 0;
        QList<Speech::Word> words;
        QList<float> levels;
        int length = 0;
    };

    Found find() const;
    void wake();
    void startModel(const QString &recipe);
    void awake(const Found &found);
    void sleep();
    void fail(const QString &reason);
    void setState(State state);
    void setWaiting(bool waiting);
    void showSentence(int piece);
    void showWord(int start, int end);
    void goToPiece(int piece);
    int pieceAt(int place) const;
    // Asks for the sounds next needed, one at a time.
    void fetch();
    void receive(QNetworkReply *reply, const QString &key);
    void enqueue(int piece, const Sound &sound);
    void play(int piece, const Sound &sound);
    // Parts a long piece in two when its sound is wanted soon and isn't made.
    void openShort(int piece);
    QString soundKey(int piece) const;
    void dropRequest();
    // Whether the sound being made is the next one missing from here on.
    bool requestServes(int piece) const;
    void tick();
    void inhibitIdle(bool inhibit);
    VoiceOutput *output();

    QString m_stateDirectory;
    QString m_configDirectory;
    QString m_command = "omarchy-models";
    QString m_language;
    QString m_voice;
    double m_speed = 1;

    State m_state = State::Off;
    bool m_waiting = false;
    int m_sentenceStart = -1, m_sentenceEnd = -1;
    int m_wordStart = -1, m_wordEnd = -1;
    double m_level = 0;

    QList<Speech::Piece> m_pieces;
    // The piece being said, and the next one to ask for.
    int m_current = 0;
    int m_next = 0;
    bool m_finished = false;
    // A word or two that opens the reading, kept until what follows is made, so
    // a chapter's number isn't said and followed by a long silence.
    int m_held = -1;
    QString m_replyKey;
    Sound m_heldSound;
    QHash<int, Chunk> m_chunks;
    int m_lastChunk = 0;
    int m_heardChunk = -1;
    int m_heardMs = 0;
    // Sound already made, so going back a sentence is immediate.
    QHash<QString, Sound> m_sounds;
    QStringList m_soundOrder;

    VoiceOutput *m_output = nullptr;
    bool m_ownOutput = false;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    QTimer m_tick;
    QTimer m_retry;
    int m_retries = 0;
    QTimer m_sleepTimer;
    // A pause this long gives the sound device back.
    QTimer m_longPause;
    bool m_stale = false;

    bool m_awake = false;
    bool m_triedStart = false;
    // Whether Omaread woke the voice, and so puts it back to sleep.
    bool m_woke = false;
    QString m_recipe;
    QString m_endpoint;
    QByteArray m_key;
    QPointer<QProcess> m_starting;
    QPointer<QProcess> m_hold;
    QProcess *m_setup = nullptr;
    uint m_idleCookie = 0;
    bool m_idleHeld = false;
};
