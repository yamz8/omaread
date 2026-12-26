#pragma once

#include <QByteArray>
#include <QObject>
#include <QThread>

#include <memory>

class VoiceStream;

// Where the voice is heard. Sound is queued in chunks and played one after
// another; which chunk is being heard, and how far into it, is told at any
// moment, so the page can follow the words. The tests give the speaker one
// that makes no sound.
class VoiceOutput : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    struct Heard {
        int chunk = -1;
        int milliseconds = 0;
    };

    // Adds 16-bit mono sound at the end of what's queued.
    virtual void queue(int chunk, const QByteArray &pcm, int rate) = 0;
    // Lets go of everything queued, softly; or of all but what is being heard.
    virtual void clear(bool keepCurrent = false) = 0;
    virtual void setPaused(bool paused) = 0;
    // Gives the sound device back.
    virtual void close() = 0;
    virtual Heard heard() const = 0;

signals:
    void failed();
};

// The computer's own sound output. It's fed on a thread of its own, so a
// page being laid out never makes the voice stutter.
class SpeakerOutput : public VoiceOutput {
    Q_OBJECT
public:
    explicit SpeakerOutput(QObject *parent = nullptr);
    ~SpeakerOutput() override;

    void queue(int chunk, const QByteArray &pcm, int rate) override;
    void clear(bool keepCurrent) override;
    void setPaused(bool paused) override;
    void close() override;
    Heard heard() const override;

private:
    QThread m_thread;
    VoiceStream *m_stream;
};
