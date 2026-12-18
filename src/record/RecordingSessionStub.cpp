// ─────────────────────────────────────────────────────────────────────────
// STUB — NOT THE ENGINE. DO NOT MERGE INTO quewi_record.
//
// A made-up record::RecordingSession so the Recording window (src/ui/
// RecordingWindow.*) can be built, tested and rendered while the real engine
// (src/record/RecordingSession.cpp) is being written. It is compiled ONLY into
// tests/test_recording_window (see tests/CMakeLists.txt) and never into the app.
//
// What it fakes:
//   • open("stub:<stems>[:<minutes>]") — a take with that many stems, synthetic
//     markers (GO cues, manual, panic, fade all), two dropouts, time-of-day
//     timecode at 25 fps starting 19:30:00:00. Any other path: 6 stems, 151 min.
//   • peaks() — a deterministic made-up envelope per stem (no audio anywhere).
//   • play() — a timer moves the playhead in real time; takeLevels() follows
//     the made-up envelope.
//   • openStemInEditor / startExport / startMakeCueFile — report progress on a
//     timer and finish; nothing is read or written.
//
// What a test can set / read, as dynamic properties on the session object (so
// the contract header stays untouched):
//   set  "stub.peakProgress"  double 0..1   (< 1 = the peak cache is "building")
//   set  "stub.whyNot"        QString       (whyNotExport returns it when set)
//   set  "stub.exportHold"    bool          (an export never finishes by itself)
//   set  "stub.editorFails"   bool          (openStemInEditor hands back null)
//   read "stub.export.count / kind / from / to / stems / folder / path /
//         applyEdits / float32"             (the last startExport request)
//   read "stub.editor.count / stem / from / to"
//   read "stub.cue.count / from / to / path"
//   read "stub.loop.from / to", "stub.play.from", "stub.save.count"
// ─────────────────────────────────────────────────────────────────────────

// Before the contract header: it says `class QUndoStack *undoStack()` inside the
// namespace, which would otherwise declare a new quewi::record::QUndoStack.
#include <QUndoStack>

#include "record/RecordingSession.h"

#include "audio/AudioEditorModel.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QPointer>
#include <QTimer>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace quewi::record {

namespace {

const StemMix &nullStem()
{
    static const StemMix s;
    return s;
}

// 0..1, the same every run.
double hash01(quint32 a, quint32 b)
{
    quint32 h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return double(h & 0xFFFFFFu) / double(0xFFFFFFu);
}

QStringList stemNames()
{
    return {QStringLiteral("Lead Vox"), QStringLiteral("Baker"), QStringLiteral("Baker's Wife"),
            QStringLiteral("Witch"), QStringLiteral("Cinderella"), QStringLiteral("Jack"),
            QStringLiteral("Jack's Mother"), QStringLiteral("Little Red"), QStringLiteral("Rapunzel"),
            QStringLiteral("Cinderella's Prince"), QStringLiteral("Rapunzel's Prince"), QStringLiteral("Narrator"),
            QStringLiteral("Stepmother"), QStringLiteral("Florinda"), QStringLiteral("Lucinda"),
            QStringLiteral("Granny"), QStringLiteral("Ensemble L"), QStringLiteral("Ensemble R"),
            QStringLiteral("Keys 1 L"), QStringLiteral("Keys 1 R"), QStringLiteral("Keys 2 L"),
            QStringLiteral("Keys 2 R"), QStringLiteral("Violin"), QStringLiteral("Cello"),
            QStringLiteral("Reeds"), QStringLiteral("Horn"), QStringLiteral("Bass DI"),
            QStringLiteral("Kick"), QStringLiteral("Snare"), QStringLiteral("OH L"),
            QStringLiteral("OH R"), QStringLiteral("Audience L")};
}

QStringList cueNames()
{
    return {QStringLiteral("Preshow music"), QStringLiteral("House to half"), QStringLiteral("Prologue: Into the Woods"),
            QStringLiteral("Cinderella at the Grave"), QStringLiteral("Hello, Little Girl"),
            QStringLiteral("I Guess This Is Goodbye"), QStringLiteral("Maybe They're Magic"),
            QStringLiteral("I Know Things Now"), QStringLiteral("A Very Nice Prince"), QStringLiteral("First Midnight"),
            QStringLiteral("Giants in the Sky"), QStringLiteral("Agony"), QStringLiteral("It Takes Two"),
            QStringLiteral("Stay with Me"), QStringLiteral("On the Steps of the Palace"),
            QStringLiteral("Ever After"), QStringLiteral("Interval music"), QStringLiteral("So Happy"),
            QStringLiteral("Agony (reprise)"), QStringLiteral("Lament"), QStringLiteral("Any Moment"),
            QStringLiteral("Moments in the Woods"), QStringLiteral("Your Fault"), QStringLiteral("Last Midnight"),
            QStringLiteral("No More"), QStringLiteral("No One Is Alone"), QStringLiteral("Children Will Listen"),
            QStringLiteral("Bows"), QStringLiteral("Playout")};
}

struct StubState {
    bool open = false;
    TakeMeta meta;
    QVector<StemMix> stems;
    bool dirty = false;
    bool playing = false;
    qint64 playhead = 0;
    qint64 playFrom = 0;
    qint64 loopFrom = 0, loopTo = -1;
    QElapsedTimer clock;
    QTimer *playTimer = nullptr;
    QTimer *exportTimer = nullptr;
    int exportStep = 0;
    bool exporting = false;
    ExportRequest exportRequest;
    QUndoStack *undo = nullptr;

    // The made-up loudness of a stem at a time, 0..1.
    double envelope(int stem, double seconds) const
    {
        for (const DropoutEvent &d : meta.dropouts) {
            const double a = double(d.sample) / meta.sampleRate;
            if (seconds >= a && seconds < a + double(d.frames) / meta.sampleRate) return 0.0;
        }
        const double sectionLen = 40.0 + 25.0 * (stem % 5);
        const quint32 section = quint32(seconds / sectionLen);
        const double pick = hash01(quint32(stem) * 131u + 7u, section);
        if (pick < 0.32) return 0.004 * hash01(quint32(stem), quint32(seconds * 3.0));   // not on stage: hiss
        const double level = 0.25 + 0.6 * hash01(quint32(stem) * 17u + 3u, section);
        const double slow = 0.55 + 0.45 * hash01(quint32(stem) * 29u + 1u, quint32(seconds / 6.0));
        const double phrase = 0.3 + 0.7 * hash01(quint32(stem) * 53u + 5u, quint32(seconds * 1.7));
        return std::min(1.0, level * slow * phrase);
    }
};

class StemCommand : public QUndoCommand {
public:
    StemCommand(RecordingSession *s, StubState *st, int index, const StemMix &before, const StemMix &after,
                std::function<void()> changed)
        : m_session(s), m_state(st), m_index(index), m_before(before), m_after(after), m_changed(std::move(changed))
    {
        setText(QStringLiteral("Change %1").arg(after.name));
    }
    void undo() override { apply(m_before); }
    void redo() override { apply(m_after); }

private:
    void apply(const StemMix &s)
    {
        if (!m_session || m_index >= m_state->stems.size()) return;
        m_state->stems[m_index] = s;
        m_changed();
    }
    QPointer<RecordingSession> m_session;
    StubState *m_state;
    int m_index;
    StemMix m_before, m_after;
    std::function<void()> m_changed;
};

} // namespace

struct RecordingSession::Impl {
    StubState s;
};

RecordingSession::RecordingSession(QObject *parent)
    : QObject(parent), d(std::make_unique<Impl>())
{
    d->s.undo = new QUndoStack(this);
    d->s.playTimer = new QTimer(this);
    d->s.playTimer->setInterval(33);
    connect(d->s.playTimer, &QTimer::timeout, this, [this] {
        StubState &s = d->s;
        qint64 at = s.playFrom + qint64(double(s.clock.elapsed()) / 1000.0 * s.meta.sampleRate);
        if (s.loopTo > s.loopFrom && at >= s.loopTo) {
            s.playFrom = s.loopFrom;
            s.clock.restart();
            at = s.loopFrom;
        }
        if (at >= s.meta.frames) {
            s.playhead = s.meta.frames;
            emit playheadMoved(s.playhead);
            stop();
            return;
        }
        s.playhead = at;
        emit playheadMoved(at);
    });
    d->s.exportTimer = new QTimer(this);
    d->s.exportTimer->setInterval(15);
    connect(d->s.exportTimer, &QTimer::timeout, this, [this] {
        StubState &s = d->s;
        if (property("stub.exportHold").toBool()) {
            emit exportProgress(0.3, s.stems.isEmpty() ? QString() : s.stems.first().name);
            return;
        }
        ++s.exportStep;
        const int steps = 8;
        if (s.exportStep < steps) {
            const int which = s.stems.isEmpty() ? 0 : s.exportStep % s.stems.size();
            emit exportProgress(double(s.exportStep) / steps, s.stems.isEmpty() ? QString() : s.stems[which].name);
            return;
        }
        s.exportTimer->stop();
        s.exporting = false;
        QStringList files;
        const ExportRequest &r = s.exportRequest;
        if (r.kind == ExportRequest::Kind::Stems) {
            QVector<int> which = r.stems;
            if (which.isEmpty())
                for (int i = 0; i < s.stems.size(); ++i)
                    if (!s.stems[i].hidden) which << i;
            const QString take = QFileInfo(s.meta.wavPath).completeBaseName();
            for (int i : which)
                files << QStringLiteral("%1/%2 - %3 %4.wav").arg(r.folder, take)
                             .arg(i + 1, 2, 10, QLatin1Char('0')).arg(s.stems.value(i).name);
            emit exportFinished(true, QStringLiteral("%1 stem files saved.").arg(files.size()), files);
        } else {
            files << r.path;
            emit exportFinished(true, QStringLiteral("Saved %1").arg(QFileInfo(r.path).fileName()), files);
        }
    });
}

RecordingSession::~RecordingSession() = default;

bool RecordingSession::open(const QString &path, QString *error)
{
    close();
    StubState &s = d->s;
    int stems = 6;
    int minutes = 151;
    if (path.startsWith(QLatin1String("stub:"))) {
        const QStringList parts = path.mid(5).split(QLatin1Char(':'));
        if (!parts.value(0).isEmpty()) stems = parts.value(0).toInt();
        if (!parts.value(1).isEmpty()) minutes = parts.value(1).toInt();
    }
    if (stems < 1 || stems > 128 || minutes < 1) {
        if (error) *error = QStringLiteral("The stub can't make that take.");
        return false;
    }

    TakeMeta m;
    m.wavPath = QStringLiteral("E:/Show Recordings/Into the Woods 2026-12-18 Fri eve T1.wav");
    m.take = 1;
    m.deviceName = QStringLiteral("Yamaha DM7");
    m.sampleRate = 48000;
    m.format = SampleFormat::Pcm24;
    m.info.show = QStringLiteral("Into the Woods");
    m.info.venue = QStringLiteral("Main Stage");
    m.info.performance = QStringLiteral("Fri eve");
    m.info.engineer = QStringLiteral("Sam Okafor");
    m.info.console = QStringLiteral("Yamaha DM7");
    m.tcChosen = m.tcUsed = TimecodeSource::TimeOfDay;
    m.tcRate = Timecode::Rate::Fps25;
    m.timeReference = quint64(19 * 3600 + 30 * 60) * 48000u;
    m.startLocal = QDateTime(QDate(2026, 12, 18), QTime(19, 30, 0));
    m.startUtc = m.startLocal.toUTC();
    m.frames = qint64(minutes) * 60 * m.sampleRate;
    m.finalized = true;
    m.quewiVersion = QStringLiteral("stub");

    const QStringList names = stemNames();
    for (int i = 0; i < stems; ++i) {
        StemMix st;
        st.channel = i;
        st.name = i < names.size() ? names[i] : QStringLiteral("Ch %1").arg(i + 1);
        m.channels << i + 1;
        m.channelNames << st.name;
        s.stems << st;
    }
    if (stems >= 3) s.stems[1].edits = QJsonObject{{QStringLiteral("stub"), true}};

    const auto mark = [&](double seconds, const QString &kind, const QString &name,
                          const QString &number = {}, const QString &cueName = {}) {
        Marker k;
        k.seconds = seconds;
        k.sample = qint64(seconds * m.sampleRate);
        if (k.sample >= m.frames) return;
        k.kind = kind;
        k.name = name;
        k.cueNumber = number;
        k.cueName = cueName;
        k.cueList = QStringLiteral("Main");
        m.markers << k;
    };
    const QStringList cues = cueNames();
    const double total = double(minutes) * 60.0;
    double t = 38.0;
    for (int i = 0; t < total - 20.0; ++i) {
        const QString name = cues[i % cues.size()];
        mark(t, QStringLiteral("go"), QString(), QString::number(i + 1), name);
        t += 70.0 + 260.0 * hash01(quint32(i), 91u) * (total / (151.0 * 60.0)) + (total < 1200 ? 0 : 60.0);
    }
    mark(total * 0.21, QStringLiteral("manual"), QStringLiteral("Mic 7 crackle"));
    mark(total * 0.47, QStringLiteral("manual"), QStringLiteral("Interval starts"));
    mark(total * 0.58, QStringLiteral("manual"), QStringLiteral("Act 2"));
    mark(total * 0.36, QStringLiteral("fadeAll"), QString());
    mark(total * 0.74, QStringLiteral("panic"), QString());
    std::sort(m.markers.begin(), m.markers.end(), [](const Marker &a, const Marker &b) { return a.sample < b.sample; });

    DropoutEvent d1;
    d1.sample = qint64(total * 0.29 * m.sampleRate);
    d1.frames = qint64(0.4 * m.sampleRate);
    d1.kind = QStringLiteral("overflow");
    DropoutEvent d2;
    d2.sample = qint64(total * 0.83 * m.sampleRate);
    d2.frames = qint64(0.02 * m.sampleRate);
    d2.kind = QStringLiteral("gap");
    m.dropouts << d1 << d2;

    for (Marker &k : m.markers) k.timecode = meta::timecodeAt(m, k.sample);

    s.meta = m;
    s.open = true;
    s.dirty = false;
    s.playhead = 0;
    s.undo->clear();
    emit stemsChanged();
    emit peakCacheChanged(peakCacheProgress());
    return true;
}

void RecordingSession::close()
{
    StubState &s = d->s;
    if (s.playing) stop();
    s.exportTimer->stop();
    s.exporting = false;
    s.open = false;
    s.stems.clear();
    s.meta = TakeMeta();
    s.loopTo = -1;
    s.undo->clear();
}

bool RecordingSession::isOpen() const { return d->s.open; }
QString RecordingSession::wavPath() const { return d->s.meta.wavPath; }
QString RecordingSession::sidecarPath() const
{
    return d->s.open ? meta::sidecarPath(d->s.meta.wavPath, QStringLiteral("quewirec")) : QString();
}
const TakeMeta &RecordingSession::meta() const { return d->s.meta; }
int RecordingSession::sampleRate() const { return d->s.meta.sampleRate; }
qint64 RecordingSession::frames() const { return d->s.meta.frames; }
double RecordingSession::seconds() const { return d->s.meta.seconds(); }
QString RecordingSession::timecodeAt(qint64 sample) const { return meta::timecodeAt(d->s.meta, sample); }

int RecordingSession::stemCount() const { return int(d->s.stems.size()); }
const StemMix &RecordingSession::stem(int i) const
{
    return i >= 0 && i < d->s.stems.size() ? d->s.stems[i] : nullStem();
}

void RecordingSession::setStem(int i, const StemMix &st)
{
    StubState &s = d->s;
    if (i < 0 || i >= s.stems.size()) return;
    const StemMix before = s.stems[i];
    s.undo->push(new StemCommand(this, &s, i, before, st, [this] {
        const bool was = d->s.dirty;
        d->s.dirty = true;
        emit stemsChanged();
        if (!was) emit dirtyChanged(true);
    }));
}

bool RecordingSession::peaks(int stem, qint64 from, qint64 to, int buckets, QVector<float> *minMax) const
{
    const StubState &s = d->s;
    if (!minMax || !s.open || stem < 0 || stem >= s.stems.size() || buckets <= 0) return false;
    if (peakCacheProgress() < 1.0) return false;
    minMax->resize(buckets * 2);
    const double per = double(to - from) / buckets;
    const double sr = s.meta.sampleRate;
    const double tone = 110.0 * (1 + stem % 7);
    for (int b = 0; b < buckets; ++b) {
        const double a = double(from) + per * b;
        const double seconds = a / sr;
        const double env = (a < 0 || a >= double(s.meta.frames)) ? 0.0 : s.envelope(stem, seconds);
        float lo, hi;
        if (per < 200.0) {
            // Close in: an actual wave, so single cycles show.
            const double v0 = env * std::sin(2.0 * std::numbers::pi * tone * seconds);
            const double v1 = env * std::sin(2.0 * std::numbers::pi * tone * (seconds + per / sr));
            lo = float(std::min(v0, v1));
            hi = float(std::max(v0, v1));
        } else {
            const quint32 cell = quint32(qint64(a / std::max(1.0, per)));
            hi = float(env * (0.62 + 0.38 * hash01(quint32(stem) * 7u + 11u, cell)));
            lo = float(-env * (0.62 + 0.38 * hash01(quint32(stem) * 7u + 12u, cell)));
        }
        (*minMax)[b * 2] = lo;
        (*minMax)[b * 2 + 1] = hi;
    }
    return true;
}

double RecordingSession::peakCacheProgress() const
{
    const QVariant v = property("stub.peakProgress");
    return v.isValid() ? std::clamp(v.toDouble(), 0.0, 1.0) : 1.0;
}

bool RecordingSession::isDirty() const { return d->s.dirty; }

bool RecordingSession::save(QString *error)
{
    Q_UNUSED(error);
    setProperty("stub.save.count", property("stub.save.count").toInt() + 1);
    if (d->s.dirty) {
        d->s.dirty = false;
        emit dirtyChanged(false);
    }
    return true;
}

QUndoStack *RecordingSession::undoStack() const { return d->s.undo; }

void RecordingSession::play(qint64 fromSample)
{
    StubState &s = d->s;
    if (!s.open) return;
    s.playFrom = std::clamp<qint64>(fromSample, 0, std::max<qint64>(0, s.meta.frames - 1));
    s.playhead = s.playFrom;
    s.clock.restart();
    setProperty("stub.play.from", s.playFrom);
    const bool was = s.playing;
    s.playing = true;
    s.playTimer->start();
    emit playheadMoved(s.playhead);
    if (!was) emit playingChanged(true);
}

void RecordingSession::stop()
{
    StubState &s = d->s;
    if (!s.playing) return;
    s.playing = false;
    s.playTimer->stop();
    emit playingChanged(false);
}

bool RecordingSession::isPlaying() const { return d->s.playing; }
qint64 RecordingSession::playhead() const { return d->s.playhead; }

void RecordingSession::setLoop(qint64 from, qint64 to)
{
    d->s.loopFrom = from;
    d->s.loopTo = to;
    setProperty("stub.loop.from", from);
    setProperty("stub.loop.to", to);
}

void RecordingSession::setOutputDevice(const QByteArray &deviceId)
{
    setProperty("stub.outputDevice", deviceId);
}

QVector<float> RecordingSession::takeLevels()
{
    const StubState &s = d->s;
    QVector<float> out(s.stems.size(), 0.f);
    if (!s.playing) return out;
    bool anySolo = false;
    for (const StemMix &st : s.stems) anySolo = anySolo || st.solo;
    const double seconds = double(s.playhead) / s.meta.sampleRate;
    for (int i = 0; i < s.stems.size(); ++i) {
        const StemMix &st = s.stems[i];
        if (st.mute || (anySolo && !st.solo) || st.gainDb <= -96.0) continue;
        out[i] = float(std::min(1.0, s.envelope(i, seconds) * std::pow(10.0, st.gainDb / 20.0)));
    }
    return out;
}

void RecordingSession::openStemInEditor(int stem, qint64 from, qint64 to,
                                        std::function<void(std::shared_ptr<audio::AudioEditorModel>)> ready,
                                        std::function<void(double)> progress)
{
    setProperty("stub.editor.count", property("stub.editor.count").toInt() + 1);
    setProperty("stub.editor.stem", stem);
    setProperty("stub.editor.from", from);
    setProperty("stub.editor.to", to);
    auto step = std::make_shared<int>(0);
    auto *timer = new QTimer(this);
    timer->setInterval(10);
    connect(timer, &QTimer::timeout, this, [this, timer, step, ready, progress] {
        ++*step;
        if (*step < 5) {
            if (progress) progress(*step / 5.0);
            return;
        }
        timer->stop();
        timer->deleteLater();
        if (progress) progress(1.0);
        if (!ready) return;
        if (property("stub.editorFails").toBool()) ready(nullptr);
        else ready(std::make_shared<audio::AudioEditorModel>());
    });
    if (progress) progress(0.0);
    timer->start();
}

void RecordingSession::commitStemEdits(int stem, const audio::AudioEditorModel &model)
{
    StubState &s = d->s;
    if (stem < 0 || stem >= s.stems.size()) return;
    StemMix st = s.stems[stem];
    st.edits = model.toJson();
    if (st.edits.isEmpty()) st.edits = QJsonObject{{QStringLiteral("stub"), true}};
    setStem(stem, st);
}

void RecordingSession::clearStemEdits(int stem)
{
    StubState &s = d->s;
    if (stem < 0 || stem >= s.stems.size()) return;
    StemMix st = s.stems[stem];
    st.edits = QJsonObject();
    setStem(stem, st);
}

QString RecordingSession::whyNotExport(const ExportRequest &r) const
{
    const QString forced = property("stub.whyNot").toString();
    if (!forced.isEmpty()) return forced;
    if (!d->s.open) return QStringLiteral("No recording is open.");
    if (r.kind == ExportRequest::Kind::Stems && r.folder.trimmed().isEmpty())
        return QStringLiteral("Choose a folder for the stem files.");
    if (r.kind != ExportRequest::Kind::Stems && r.path.trimmed().isEmpty())
        return QStringLiteral("Choose where to save the file.");
    if (r.toSample >= 0 && r.toSample <= r.fromSample) return QStringLiteral("The selection is empty.");
    return {};
}

void RecordingSession::startExport(const ExportRequest &r)
{
    StubState &s = d->s;
    QVariantList stems;
    for (int i : r.stems) stems << i;
    setProperty("stub.export.count", property("stub.export.count").toInt() + 1);
    setProperty("stub.export.kind", int(r.kind));
    setProperty("stub.export.from", r.fromSample);
    setProperty("stub.export.to", r.toSample);
    setProperty("stub.export.stems", stems);
    setProperty("stub.export.folder", r.folder);
    setProperty("stub.export.path", r.path);
    setProperty("stub.export.applyEdits", r.applyEdits);
    setProperty("stub.export.float32", r.float32);
    s.exportRequest = r;
    s.exportStep = 0;
    s.exporting = true;
    emit exportProgress(0.0, QString());
    s.exportTimer->start();
}

void RecordingSession::cancelExport()
{
    StubState &s = d->s;
    if (!s.exporting) return;
    s.exportTimer->stop();
    s.exporting = false;
    emit exportFinished(false, QStringLiteral("The export was stopped. Nothing was kept."), {});
}

bool RecordingSession::isExporting() const { return d->s.exporting; }

void RecordingSession::startMakeCueFile(qint64 from, qint64 to, const QString &path)
{
    setProperty("stub.cue.count", property("stub.cue.count").toInt() + 1);
    setProperty("stub.cue.from", from);
    setProperty("stub.cue.to", to);
    setProperty("stub.cue.path", path);
    ExportRequest r;
    r.kind = ExportRequest::Kind::Mixdown;
    r.fromSample = from;
    r.toSample = to;
    r.path = path;
    d->s.exportRequest = r;
    d->s.exportStep = 0;
    d->s.exporting = true;
    d->s.exportTimer->start();
}

} // namespace quewi::record

// The contract header isn't in any library's source list yet, so its meta-object
// code is generated here, with the stub.
#include "moc_RecordingSession.cpp"
