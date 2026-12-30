#include "voiceoutput.h"

#include <QAudioFormat>
#include <QAudioSink>
#include <QElapsedTimer>
#include <QIODevice>
#include <QList>
#include <QMediaDevices>
#include <QMutex>

#include <algorithm>
#include <functional>

namespace {
// Short enough that a pause is heard at once, long enough to ride out a busy moment.
constexpr int bufferMs = 120;
// A sound cut off in the middle clicks: it's faded over this long.
constexpr int fadeMs = 12;
} // namespace

// What the sound device reads from: the queue, or silence when it has run
// out, so the device never stops and starts between two sentences.
class VoiceStream : public QIODevice {
public:
    void add(int chunk, const QByteArray &pcm, int rate) {
        {
            QMutexLocker lock(&m_mutex);
            m_queue << Chunk{chunk, pcm};
            m_rate = rate;
        }
        QMetaObject::invokeMethod(this, [this] { start(); });
    }
    void drop(bool keepCurrent) {
        QMutexLocker lock(&m_mutex);
        if (keepCurrent) {
            // One not begun is still to come, not being heard.
            const bool begun = !m_queue.isEmpty() && m_at > 0;
            m_queue = begun ? QList<Chunk>{m_queue.first()} : QList<Chunk>{};
            return;
        }
        // What was being heard ends in a moment instead of at once.
        QByteArray tail;
        if (!m_queue.isEmpty() && m_at > 0 && m_gain > 0) {
            tail = m_queue.first().pcm.mid(m_at, fadeBytes());
            auto *samples = reinterpret_cast<qint16 *>(tail.data());
            const qsizetype count = tail.size() / 2;
            for (qsizetype i = 0; i < count; ++i)
                samples[i] = qint16(samples[i] * m_gain * double(count - i) / count);
        }
        m_queue.clear();
        m_at = 0;
        if (!tail.isEmpty())
            m_queue << Chunk{-1, tail};
    }
    void pause(bool paused) {
        {
            QMutexLocker lock(&m_mutex);
            m_paused = paused;
        }
        if (!paused)
            QMetaObject::invokeMethod(this, [this] { start(); });
    }
    VoiceOutput::Heard heard() const {
        QMutexLocker lock(&m_mutex);
        if (m_marks.isEmpty())
            return {};
        // The device takes sound a buffer ahead of what is heard, and asks
        // for it in lumps: between two, time itself tells how far it is.
        const qint64 since = m_clock.isValid() ? m_clock.elapsed() : 0;
        const qint64 at = std::min(m_given, m_given + (since - bufferMs) * m_rate * 2 / 1000);
        for (qsizetype i = m_marks.size() - 1; i >= 0; --i)
            if (m_marks[i].from <= at)
                return {m_marks[i].chunk, milliseconds(m_marks[i].already + std::min(at, m_marks[i].to) - m_marks[i].from)};
        return {};
    }
    void stop() {
        if (m_sink) {
            m_sink->stop();
            delete m_sink;
            m_sink = nullptr;
        }
        if (isOpen())
            QIODevice::close();
        QMutexLocker lock(&m_mutex);
        m_queue.clear();
        m_marks.clear();
        m_at = 0;
        m_given = 0;
        m_paused = false;
        m_gain = 1;
    }
    std::function<void()> failed;

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return 1 << 20; }

protected:
    qint64 readData(char *data, qint64 size) override {
        QMutexLocker lock(&m_mutex);
        size -= size % 2;
        auto *out = reinterpret_cast<qint16 *>(data);
        const qint64 count = size / 2;
        const double step = 1000.0 / (fadeMs * m_rate);
        qint64 i = 0;
        while (i < count) {
            if (m_queue.isEmpty() || (m_paused && m_gain <= 0)) {
                std::fill(out + i, out + count, qint16(0));
                break;
            }
            Chunk &chunk = m_queue.first();
            // Where this run of the chunk starts among all the sound given.
            m_marks << Mark{chunk.id, m_given + i * 2, 0, m_at};
            const auto *in = reinterpret_cast<const qint16 *>(chunk.pcm.constData());
            const qsizetype samples = chunk.pcm.size() / 2;
            qsizetype at = m_at / 2;
            while (i < count && at < samples && !(m_paused && m_gain <= 0)) {
                m_gain = std::clamp(m_gain + (m_paused ? -step : step), 0.0, 1.0);
                out[i++] = qint16(in[at++] * m_gain);
            }
            m_marks.last().to = m_given + i * 2;
            m_at = int(at) * 2;
            if (at >= samples) {
                m_queue.removeFirst();
                m_at = 0;
            }
        }
        m_given += size;
        m_clock.restart();
        while (m_marks.size() > 64)
            m_marks.removeFirst();
        return size;
    }
    qint64 writeData(const char *, qint64) override { return -1; }

private:
    struct Chunk {
        int id;
        QByteArray pcm;
    };
    struct Mark {
        int chunk;
        qint64 from, to;
        qint64 already;
    };

    int milliseconds(qint64 bytes) const { return int(bytes * 1000 / (m_rate * 2)); }
    int fadeBytes() const { return m_rate * fadeMs / 1000 * 2; }
    void start() {
        if (m_sink)
            return;
        QAudioFormat format;
        format.setSampleRate(m_rate);
        format.setChannelCount(1);
        format.setSampleFormat(QAudioFormat::Int16);
        const QAudioDevice device = QMediaDevices::defaultAudioOutput();
        if (device.isNull()) {
            if (failed)
                failed();
            return;
        }
        m_sink = new QAudioSink(device, format);
        m_sink->setBufferSize(m_rate * 2 * bufferMs / 1000);
        open(QIODevice::ReadOnly);
        m_sink->start(this);
        if (m_sink->error() != QtAudio::NoError && failed)
            failed();
    }

    mutable QMutex m_mutex;
    QList<Chunk> m_queue;
    QList<Mark> m_marks;
    QElapsedTimer m_clock;
    QAudioSink *m_sink = nullptr;
    qint64 m_given = 0;
    int m_at = 0;
    int m_rate = 24000;
    bool m_paused = false;
    double m_gain = 1;
};

SpeakerOutput::SpeakerOutput(QObject *parent) : VoiceOutput(parent), m_stream(new VoiceStream) {
    m_stream->failed = [this] { emit failed(); };
    m_stream->moveToThread(&m_thread);
    m_thread.setObjectName("voice");
    m_thread.start(QThread::TimeCriticalPriority);
}

SpeakerOutput::~SpeakerOutput() {
    close();
    m_thread.quit();
    m_thread.wait();
    delete m_stream;
}

void SpeakerOutput::queue(int chunk, const QByteArray &pcm, int rate) { m_stream->add(chunk, pcm, rate); }
void SpeakerOutput::clear(bool keepCurrent) { m_stream->drop(keepCurrent); }
void SpeakerOutput::setPaused(bool paused) { m_stream->pause(paused); }
void SpeakerOutput::close() {
    QMetaObject::invokeMethod(m_stream, [this] { m_stream->stop(); }, Qt::BlockingQueuedConnection);
}
VoiceOutput::Heard SpeakerOutput::heard() const { return m_stream->heard(); }
