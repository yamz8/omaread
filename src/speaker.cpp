#include "speaker.h"

#include <utility>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace {

struct Voice {
    const char *id;
    const char *name;
};
// Four of Kokoro's voices, its best in American and British English. Names,
// so not translated.
constexpr Voice englishVoices[] = {
    {"af_heart", "Heart"}, {"bf_emma", "Emma"}, {"am_michael", "Michael"}, {"bm_george", "George"}};
constexpr double allSpeeds[] = {0.8, 0.9, 1.0, 1.1, 1.25, 1.5};

// The mark runs a touch ahead of the sound: seen late, it feels broken.
constexpr int leadMs = 50;
// How far ahead sound is made, in milliseconds of listening.
constexpr int aheadMs = 30000;
constexpr int soonMs = 6000;
constexpr int soundsKept = 60;

QJsonObject readJson(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QString baseLanguage(const QString &language) {
    return language.section('-', 0, 0).section('_', 0, 0).toLower();
}

} // namespace

Speaker::Speaker(QObject *parent) : QObject(parent) {
    m_stateDirectory = QDir::homePath() + "/.local/state/omarchy/agent-local";
    m_configDirectory = QDir::homePath() + "/.config/omarchy/agent-local";
    m_voice = englishVoices[0].id;
    m_network.setProxy(QNetworkProxy::NoProxy);
    m_tick.setInterval(16);
    m_tick.setTimerType(Qt::PreciseTimer);
    connect(&m_tick, &QTimer::timeout, this, &Speaker::tick);
    m_retry.setSingleShot(true);
    m_retry.setInterval(400);
    connect(&m_retry, &QTimer::timeout, this, &Speaker::fetch);
    m_sleepTimer.setSingleShot(true);
    m_sleepTimer.setInterval(120000);
    connect(&m_sleepTimer, &QTimer::timeout, this, &Speaker::sleep);
    m_longPause.setSingleShot(true);
    m_longPause.setInterval(20000);
    connect(&m_longPause, &QTimer::timeout, this, [this] {
        m_stale = true;
        output()->close();
        m_sleepTimer.start(600000);
    });
}

Speaker::~Speaker() {
    dropRequest();
    inhibitIdle(false);
    if (m_ownOutput)
        delete m_output;
    m_output = nullptr;
    sleep();
}

void Speaker::setPlaces(const QString &stateDirectory, const QString &configDirectory, const QString &command) {
    m_stateDirectory = stateDirectory;
    m_configDirectory = configDirectory;
    m_command = command;
}

void Speaker::setOutput(VoiceOutput *output) {
    m_output = output;
    connect(output, &VoiceOutput::failed, this, [this] { fail(tr("There is no sound output.")); });
}

VoiceOutput *Speaker::output() {
    if (!m_output) {
        setOutput(new SpeakerOutput);
        m_ownOutput = true;
    }
    return m_output;
}

QString Speaker::stateName() const {
    switch (m_state) {
    case State::Off: return "off";
    case State::Waking: return "waking";
    case State::Playing: return "playing";
    case State::Paused: return "paused";
    }
    return {};
}

QVariantList Speaker::voices() const {
    QVariantList list;
    for (const Voice &voice : englishVoices)
        list << QVariantMap{{"id", voice.id}, {"name", voice.name}};
    return list;
}

QStringList Speaker::voiceIds() {
    QStringList ids;
    for (const Voice &voice : englishVoices)
        ids << voice.id;
    return ids;
}

QVariantList Speaker::speeds() const {
    QVariantList list;
    for (double speed : allSpeeds)
        list << speed;
    return list;
}

bool Speaker::isSpeed(double speed) {
    return std::any_of(std::begin(allSpeeds), std::end(allSpeeds), [&](double s) { return qFuzzyCompare(s, speed); });
}

void Speaker::setLanguage(const QString &language) {
    if (language == m_language)
        return;
    stop();
    m_language = language;
    // Another language may be another voice's.
    m_awake = false;
}

void Speaker::setVoice(const QString &voice) {
    if (voice == m_voice)
        return;
    m_voice = voice;
    // Heard at once, from the start of the sentence, to compare the two.
    if (active() && !m_pieces.isEmpty())
        goToPiece(pieceAt(m_sentenceStart));
}

void Speaker::setSpeed(double speed) {
    if (qFuzzyCompare(speed, m_speed))
        return;
    m_speed = speed;
    if (!active() || m_pieces.isEmpty())
        return;
    // The sentence being said is said to its end, and the next is at the new speed.
    dropRequest();
    if (!m_chunks.contains(m_heardChunk)) {
        goToPiece(m_current);
        return;
    }
    output()->clear(true);
    const Chunk current = m_chunks.value(m_heardChunk);
    m_chunks = {{m_heardChunk, current}};
    m_next = m_current + 1;
    fetch();
}

void Speaker::read(const QString &text, const QList<Speech::Skip> &skips, int from) {
    m_pieces = Speech::split(text, skips);
    m_finished = false;
    m_sleepTimer.stop();
    if (m_state == State::Off)
        setState(m_awake ? State::Playing : State::Waking);
    if (m_pieces.isEmpty() || from >= m_pieces.last().end) {
        // Nothing here to say, as on a page that's all picture.
        m_pieces.clear();
        m_held = -1;
        m_chunks.clear();
        output()->clear();
        showSentence(-1);
        m_finished = true;
        QMetaObject::invokeMethod(this, [this] { if (active()) emit finished(); }, Qt::QueuedConnection);
        return;
    }
    moveTo(from, true);
    if (!m_awake)
        wake();
}

int Speaker::pieceAt(int place) const {
    // The parts of one sentence share its bounds: the first of them.
    for (int i = 0; i < m_pieces.size(); ++i)
        if (m_pieces[i].end > place)
            return i;
    return int(m_pieces.size()) - 1;
}

void Speaker::moveTo(int place, bool exactly) {
    if (m_pieces.isEmpty())
        return;
    int at = pieceAt(place);
    if (exactly) {
        // The part of the sentence that holds the word, and only from it on.
        while (at + 1 < m_pieces.size() && m_pieces[at].words.last().end <= place)
            ++at;
        Speech::Piece &piece = m_pieces[at];
        qsizetype first = 0;
        while (first + 1 < piece.words.size() && piece.words[first].end <= place)
            ++first;
        if (first > 0) {
            const int from = piece.words[first].from;
            Speech::Piece rest = piece;
            rest.say = piece.say.mid(from);
            rest.words = piece.words.mid(first);
            for (Speech::Word &word : rest.words) {
                word.from -= from;
                word.to -= from;
            }
            piece = rest;
        }
    }
    goToPiece(at);
}

void Speaker::openShort(int piece) {
    if (m_sounds.contains(soundKey(piece)))
        return;
    const QList<Speech::Piece> parts = Speech::openShort(m_pieces[piece]);
    if (parts.size() == 2) {
        m_pieces[piece] = parts[0];
        m_pieces.insert(piece + 1, parts[1]);
    }
}

void Speaker::goToPiece(int piece) {
    // The voice finishes a sound even when it's let go of, so one still wanted is kept.
    if (!requestServes(piece))
        dropRequest();
    m_finished = false;
    m_stale = false;
    m_held = -1;
    m_chunks.clear();
    m_heardChunk = -1;
    m_heardMs = 0;
    m_current = std::clamp(piece, 0, int(m_pieces.size()) - 1);
    m_next = m_current;
    output()->clear();
    showSentence(m_current);
    // Shown where it will begin, before it's heard.
    showWord(m_pieces[m_current].words.first().start, m_pieces[m_current].words.first().end);
    fetch();
}

void Speaker::pause() {
    if (m_state != State::Playing)
        return;
    output()->setPaused(true);
    setState(State::Paused);
    m_longPause.start();
}

void Speaker::resume() {
    if (m_state != State::Paused)
        return;
    m_longPause.stop();
    m_sleepTimer.stop();
    setState(m_awake ? State::Playing : State::Waking);
    output()->setPaused(false);
    if (m_stale)
        goToPiece(pieceAt(m_sentenceStart));
    if (!m_awake)
        wake();
}

void Speaker::stop() {
    if (m_state == State::Off)
        return;
    dropRequest();
    m_retry.stop();
    m_longPause.stop();
    m_stale = false;
    m_held = -1;
    m_pieces.clear();
    m_chunks.clear();
    m_heardChunk = -1;
    // Faded, then the device is given back.
    output()->clear();
    output()->setPaused(false);
    QTimer::singleShot(250, this, [this] {
        if (m_state == State::Off && m_output)
            m_output->close();
    });
    setState(State::Off);
    setWaiting(false);
    showSentence(-1);
    m_sleepTimer.start(120000);
}

void Speaker::nextSentence() {
    if (m_pieces.isEmpty())
        return;
    for (int i = m_current; i < m_pieces.size(); ++i)
        if (m_pieces[i].start > m_pieces[m_current].start)
            return goToPiece(i);
    if (m_state == State::Playing && !m_finished) {
        m_finished = true;
        output()->clear();
        emit finished();
    }
}

void Speaker::previousSentence() {
    if (m_pieces.isEmpty())
        return;
    int first = pieceAt(m_pieces[m_current].start);
    // Well into a sentence, back is to its own start, as a player's button does.
    const bool wellIn = m_current > first || m_heardMs > 1500;
    if (!wellIn && first > 0)
        first = pieceAt(m_pieces[first - 1].start);
    goToPiece(first);
}

void Speaker::setState(State state) {
    if (state == m_state)
        return;
    m_state = state;
    const bool playing = state == State::Playing;
    playing ? m_tick.start() : m_tick.stop();
    if (!playing && m_level != 0) {
        m_level = 0;
        emit levelChanged();
    }
    inhibitIdle(playing);
    emit stateChanged();
}

void Speaker::setWaiting(bool waiting) {
    if (waiting == m_waiting)
        return;
    m_waiting = waiting;
    emit waitingChanged();
}

void Speaker::showSentence(int piece) {
    const int start = piece < 0 ? -1 : m_pieces[piece].start, end = piece < 0 ? -1 : m_pieces[piece].end;
    if (piece < 0)
        showWord(-1, -1);
    if (start == m_sentenceStart && end == m_sentenceEnd)
        return;
    m_sentenceStart = start;
    m_sentenceEnd = end;
    emit sentenceChanged();
}

void Speaker::showWord(int start, int end) {
    if (start == m_wordStart && end == m_wordEnd)
        return;
    m_wordStart = start;
    m_wordEnd = end;
    emit wordChanged();
}

void Speaker::tick() {
    const VoiceOutput::Heard heard = output()->heard();
    const auto it = m_chunks.constFind(heard.chunk);
    double level = 0;
    if (it == m_chunks.cend()) {
        setWaiting(!m_finished);
    } else {
        m_heardChunk = heard.chunk;
        m_heardMs = heard.milliseconds;
        const bool over = heard.milliseconds >= it->length - 20;
        if (it->piece != m_current) {
            m_current = it->piece;
            fetch();
        }
        showSentence(m_current);
        const Speech::Word *said = nullptr;
        for (const Speech::Word &word : it->words)
            if (!said || word.at <= heard.milliseconds + leadMs)
                said = &word;
        if (said)
            showWord(said->start, said->end);
        level = it->levels.value(heard.milliseconds / 20, 0);
        // Said to its end, with the next not made yet.
        setWaiting(over && m_current + 1 < m_pieces.size() && m_next == m_current + 1);
        if (over && m_current + 1 == m_pieces.size() && !m_finished) {
            m_finished = true;
            emit finished();
        }
    }
    // Rises at once and falls a little slower, as a meter does.
    level = std::max(level, m_level * 0.86);
    if (level < 0.01)
        level = 0;
    if (level != m_level) {
        m_level = level;
        emit levelChanged();
    }
}

// The voices Omarchy has set up, as its own voice reads them: one that's
// running before one that would have to be woken.
Speaker::Found Speaker::find() const {
    const QJsonObject models = readJson(m_stateDirectory + "/status.json").value("models").toObject();
    const QString wanted = m_language.isEmpty() ? "en" : baseLanguage(m_language);
    Found found;
    for (auto it = models.begin(); it != models.end(); ++it) {
        const QJsonObject model = it->toObject();
        const QString unit = model.value("unit").toString();
        if (model.value("kind").toString() != "voice" || unit == "installing" || unit == "removing")
            continue;
        QStringList languages;
        for (const QJsonValue &language : model.value("voice_languages").toArray())
            languages << baseLanguage(language.toString());
        if (languages.isEmpty())
            languages << "en";
        if (!languages.contains(wanted))
            continue;
        // The book's words go to this computer and no other.
        const QUrl endpoint(model.value("endpoint").toString());
        if (endpoint.scheme() != "http" || (endpoint.host() != "127.0.0.1" && endpoint.host() != "localhost"))
            continue;
        const bool active = unit == "active";
        if (found.recipe.isEmpty() || (active && !found.active))
            found = {it.key(), endpoint.toString(QUrl::StripTrailingSlash), active};
    }
    return found;
}

void Speaker::wake() {
    if (m_starting)
        return;
    m_triedStart = false;
    m_retries = 0;
    const Found found = find();
    if (found.recipe.isEmpty()) {
        stop();
        emit voiceMissing();
        return;
    }
    found.active ? awake(found) : startModel(found.recipe);
}

void Speaker::startModel(const QString &recipe) {
    m_triedStart = true;
    m_awake = false;
    if (m_state == State::Playing)
        setState(State::Waking);
    auto *process = new QProcess(this);
    m_starting = process;
    process->setProcessChannelMode(QProcess::MergedChannels);
    connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        m_starting = nullptr;
        const QString said = QString::fromUtf8(process->readAll()).trimmed().section('\n', -1);
        const Found found = find();
        if (status != QProcess::NormalExit || code != 0 || found.recipe.isEmpty()) {
            fail(said);
            return;
        }
        m_woke = true;
        awake(found);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        m_starting = nullptr;
        fail({});
    });
    process->start(m_command, {"start", recipe});
}

void Speaker::awake(const Found &found) {
    m_awake = true;
    m_recipe = found.recipe;
    m_endpoint = found.endpoint;
    QFile key(m_configDirectory + "/key");
    m_key = key.open(QIODevice::ReadOnly) ? key.readAll().trimmed() : QByteArray();
    if (!m_hold) {
        // Kept from being stopped as unused while a book is read.
        m_hold = new QProcess(this);
        connect(m_hold, &QProcess::errorOccurred, m_hold, &QObject::deleteLater);
        m_hold->start(m_command, {"hold", m_recipe});
    }
    if (m_state == State::Off) {
        m_sleepTimer.start(120000);
        return;
    }
    if (m_state == State::Waking)
        setState(State::Playing);
    fetch();
}

void Speaker::sleep() {
    m_awake = false;
    if (m_hold) {
        m_hold->disconnect(this);
        m_hold->closeWriteChannel();
        if (!m_hold->waitForFinished(1000))
            m_hold->kill();
        delete m_hold;
    }
    // One that was running before is left as it was, and so is one that
    // something else has begun to use.
    if (m_woke)
        QProcess::startDetached(m_command, {"stop", "--unless-used", m_recipe});
    m_woke = false;
}

void Speaker::fail(const QString &reason) {
    stop();
    m_awake = false;
    emit failed(reason);
}

QString Speaker::soundKey(int piece) const {
    return m_voice + '|' + QString::number(m_speed) + '|' + m_pieces[piece].say;
}

bool Speaker::requestServes(int piece) const {
    if (!m_reply)
        return false;
    for (int i = std::max(0, piece); i < m_pieces.size(); ++i)
        if (const QString key = soundKey(i); !m_sounds.contains(key))
            return key == m_replyKey;
    return false;
}

void Speaker::dropRequest() {
    if (!m_reply)
        return;
    m_reply->disconnect(this);
    m_reply->abort();
    m_reply->deleteLater();
    m_reply = nullptr;
}

void Speaker::fetch() {
    if (!m_awake || m_state == State::Off)
        return;
    while (m_next < m_pieces.size()) {
        int ahead = m_chunks.contains(m_heardChunk) ? std::max(0, m_chunks[m_heardChunk].length - m_heardMs) : 0;
        for (const Chunk &chunk : std::as_const(m_chunks))
            if (chunk.piece > m_current)
                ahead += chunk.length;
        if (ahead > aheadMs)
            return;
        // With little left to hear, the next words are wanted soon.
        if (ahead < soonMs && !m_reply)
            openShort(m_next);
        const int piece = m_next;
        const QString key = soundKey(piece);
        if (m_sounds.contains(key)) {
            ++m_next;
            enqueue(piece, m_sounds.value(key));
            continue;
        }
        if (m_reply)
            return;
        QNetworkRequest request(QUrl(m_endpoint + "/audio/speech"));
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        request.setRawHeader("Authorization", "Bearer " + m_key);
        request.setTransferTimeout(60000);
        QJsonObject body{{"input", m_pieces[piece].say}, {"speed", m_speed}, {"response_format", "pcm"}};
        const QString language = m_language.isEmpty() ? "en" : baseLanguage(m_language);
        // The voices named are English ones; another language has its own.
        body.insert("voice", language == "en" ? m_voice : m_voice.at(1) == 'm' ? QString("man") : QString("woman"));
        if (language != "en")
            body.insert("language", language);
        m_replyKey = key;
        m_reply = m_network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
        connect(m_reply, &QNetworkReply::finished, this,
                [this, reply = m_reply.data(), key] { receive(reply, key); });
    }
}

void Speaker::receive(QNetworkReply *reply, const QString &key) {
    reply->deleteLater();
    m_reply = nullptr;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 0 || status == 503) {
        // Said to be running, and isn't, or not quite yet.
        if (!m_triedStart && status == 0)
            startModel(m_recipe);
        else if (++m_retries < 25)
            m_retry.start();
        else
            fail({});
        return;
    }
    const QByteArray pcm = reply->readAll();
    if (status != 200) {
        fail(QJsonDocument::fromJson(pcm).object().value("error").toString());
        return;
    }
    m_retries = 0;
    Sound sound;
    sound.rate = reply->rawHeader("X-Sample-Rate").toInt();
    if (sound.rate < 8000 || sound.rate > 96000)
        sound.rate = 24000;
    sound.pcm = Speech::trim(pcm.left(pcm.size() - pcm.size() % 2), sound.rate);
    m_sounds.insert(key, sound);
    m_soundOrder.removeOne(key);
    m_soundOrder << key;
    while (m_soundOrder.size() > soundsKept)
        m_sounds.remove(m_soundOrder.takeFirst());
    // Queued now, unless what comes before it isn't yet.
    if (m_next < m_pieces.size() && soundKey(m_next) == key) {
        const int piece = m_next++;
        enqueue(piece, sound);
    }
    fetch();
}

void Speaker::enqueue(int piece, const Sound &sound) {
    const int next = piece + 1;
    if (m_held < 0 && m_chunks.isEmpty() && next < m_pieces.size() && m_pieces[piece].words.size() <= 3
        && !m_sounds.contains(soundKey(next))) {
        m_held = piece;
        m_heldSound = sound;
        return;
    }
    if (m_held >= 0)
        play(std::exchange(m_held, -1), m_heldSound);
    play(piece, sound);
}

void Speaker::play(int piece, const Sound &sound) {
    Speech::Piece timed = m_pieces[piece];
    Speech::timeWords(&timed, sound.pcm, sound.rate);
    QByteArray pcm = sound.pcm;
    pcm.append(qsizetype(sound.rate * (timed.rest / m_speed) / 1000) * 2, '\0');
    const int id = ++m_lastChunk;
    m_chunks.insert(id, {piece, timed.words, Speech::loudness(sound.pcm, sound.rate),
                         int(pcm.size() / 2 * 1000 / sound.rate)});
    output()->queue(id, pcm, sound.rate);
    // What has been heard is let go of.
    m_chunks.removeIf([this](const std::pair<const int &, Chunk &> &chunk) {
        return chunk.second.piece < m_current - 1 && chunk.first != m_heardChunk;
    });
}

void Speaker::setUp() {
    if (m_setup)
        return;
    m_setup = new QProcess(this);
    // As Omarchy's own voice sets itself up: without a terminal, asking for a
    // password in a window should it need one.
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("OMARCHY_GRAPHICAL_AUTH", "1");
    m_setup->setProcessEnvironment(environment);
    m_setup->setProcessChannelMode(QProcess::MergedChannels);
    m_setup->setStandardInputFile(QProcess::nullDevice());
    auto done = [this](bool ready, const QString &said) {
        m_setup->deleteLater();
        m_setup = nullptr;
        emit settingUpChanged();
        if (ready)
            emit voiceReady();
        else
            emit failed(said);
    };
    connect(m_setup, &QProcess::finished, this, [this, done](int code, QProcess::ExitStatus status) {
        const QString said = QString::fromUtf8(m_setup->readAll()).trimmed().section('\n', -1);
        const bool ready = status == QProcess::NormalExit && code == 0 && !find().recipe.isEmpty();
        // Setting a voice up starts it: that was for Omaread too.
        m_woke = m_woke || ready;
        done(ready, said);
    });
    connect(m_setup, &QProcess::errorOccurred, this, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            done(false, {});
    });
    emit settingUpChanged();
    QStringList arguments{"use", "best", "voice"};
    if (const QString language = baseLanguage(m_language); !language.isEmpty() && language != "en")
        arguments << "--language" << language;
    m_setup->start(m_command, arguments);
}

// The screen stays on while a book is read aloud: no key is pressed for
// chapters on end. Only with the real sound output, not in the tests.
void Speaker::inhibitIdle(bool inhibit) {
    if (inhibit == m_idleHeld || (inhibit && !m_ownOutput))
        return;
    m_idleHeld = inhibit;
    const auto call = [](const char *method) {
        return QDBusMessage::createMethodCall("org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver",
                                              "org.freedesktop.ScreenSaver", method);
    };
    if (!inhibit) {
        if (m_idleCookie)
            QDBusConnection::sessionBus().send(call("UnInhibit") << m_idleCookie);
        m_idleCookie = 0;
        return;
    }
    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(call("Inhibit") << "omaread" << "Reading a book aloud"), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, call, watcher] {
        watcher->deleteLater();
        const QDBusPendingReply<uint> reply = *watcher;
        if (reply.isError())
            return;
        if (m_idleHeld)
            m_idleCookie = reply.value();
        else
            QDBusConnection::sessionBus().send(call("UnInhibit") << reply.value());
    });
}
