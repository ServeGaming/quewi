// Show Recorder phase 2 (docs/dev/show-recorder.md): a take opened as stems.
// Synthetic takes written with BwfWriter (distinct sines + an impulse per
// channel, markers, timecode), then: opening (.quewirec, .wav, another app's
// WAV, 16-bit, RF64), the peak cache, the mix saved in the sidecar (other keys
// kept), undo, exports (stems / mixdown / multitrack, sample-exact), the audio
// editor on a stem (extraction, edits applied on export and playback),
// playback through the no-device seam, cancel, whyNotExport, and the record-
// time "also save each channel as its own file".

#include "audio/AudioEditorModel.h"
#include "record/BwfFile.h"
#include "record/CaptureSource.h"
#include "record/RecordingMeta.h"
#include "record/RecordingSession.h"
#include "record/ShowRecorder.h"

#include <QtTest>
#include <QDataStream>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUndoStack>
#include <QXmlStreamReader>

#include <atomic>
#include <cmath>
#include <memory>
#include <thread>

using namespace quewi::record;

namespace {

constexpr int kRate = 48000;
constexpr int kChannels = 6;
constexpr quint64 kTimeRef = 3600ull * kRate;     // 01:00:00:00

// Channel c, sample t, as a 24-bit integer: a sine of its own pitch and level,
// and an impulse at 500·(c+1).
qint32 srcInt(int c, qint64 t)
{
    if (t == 500 * (c + 1)) return qint32(0.95 * 8388607);
    const double v = 0.1 * (c + 1) * std::sin(2.0 * M_PI * 100.0 * (c + 1) * double(t) / kRate);
    return qint32(std::lround(v * 8388607.0));
}
float src(int c, qint64 t) { return float(srcInt(c, t)) / 8388608.f; }

QStringList stemNames() { return { "Kick", "Snare", "Bass", "Gtr", "Vox", "Amb" }; }

TakeMeta takeMeta(const QString &wav, int channels, qint64 frames, bool isFloat)
{
    TakeMeta m;
    m.wavPath = wav;
    m.take = 1;
    m.sampleRate = kRate;
    m.format = isFloat ? SampleFormat::Float32 : SampleFormat::Pcm24;
    for (int i = 0; i < channels; ++i) {
        m.channels << i + 1;
        m.channelNames << stemNames().value(i, QStringLiteral("Ch %1").arg(i + 1));
    }
    m.info.show = QStringLiteral("Wicked");
    m.info.performance = QStringLiteral("Fri eve");
    m.tcUsed = m.tcChosen = TimecodeSource::FreeRun;
    m.tcRate = Timecode::Rate::Fps25;
    m.timeReference = kTimeRef;
    m.startLocal = QDateTime(QDate(2026, 12, 18), QTime(19, 30, 0));
    m.startUtc = m.startLocal.toUTC();
    m.fileUid = meta::makeUid();
    m.familyUid = meta::makeUid();
    m.originatorReference = QStringLiteral("QWTEST");
    m.umid = meta::makeUmid();
    m.codingHistory = QStringLiteral("A=PCM,F=48000,W=24,M=multi,T=quewi test\r\n");
    m.frames = frames;
    auto mk = [&](qint64 s, const QString &num, const QString &name) {
        Marker x;
        x.sample = s;
        x.seconds = double(s) / kRate;
        x.kind = QStringLiteral("go");
        x.cueNumber = num;
        x.cueName = name;
        x.name = meta::markerName(x);
        x.timecode = meta::timecodeAt(m, s);
        m.markers << x;
    };
    mk(1000, "1", "Overture");
    mk(24000, "2", "Defying Gravity");
    mk(60000, "3", "Popular");
    return m;
}

// A take + sidecar (with a key phase 2 doesn't know about, which must survive).
QString writeTake(const QString &dir, const QString &base, int channels, qint64 frames, bool isFloat = false,
                  qint64 rf64Threshold = 0, bool sidecar = true)
{
    const QString wav = dir + QLatin1Char('/') + base + QStringLiteral(".wav");
    TakeMeta m = takeMeta(wav, channels, frames, isFloat);
    BwfWriter w;
    if (rf64Threshold > 0) w.setRf64Threshold(rf64Threshold);
    BwfFormat fmt;
    fmt.channels = channels;
    fmt.sampleRate = kRate;
    fmt.isFloat = isFloat;
    QString err;
    if (!w.open(wav, fmt, meta::bext(m), meta::ixml(m), 16384, meta::infoChunk(m), &err)) {
        qWarning() << err;
        return {};
    }
    std::vector<float> buf;
    constexpr qint64 kChunk = 8192;
    for (qint64 p = 0; p < frames; p += kChunk) {
        const qint64 n = std::min(kChunk, frames - p);
        buf.resize(size_t(n * channels));
        for (qint64 f = 0; f < n; ++f)
            for (int c = 0; c < channels; ++c) buf[size_t(f * channels + c)] = src(c, p + f);
        w.writeFrames(buf.data(), n);
    }
    m.dataBytes = w.dataBytes();
    w.finalize(meta::cuePoints(m), meta::ixml(m));
    m.finalized = true;
    if (sidecar) {
        meta::writeJson(m, nullptr);
        // Something else in the sidecar.
        QFile f(meta::sidecarPath(wav, QStringLiteral("quewirec")));
        if (!f.open(QIODevice::ReadOnly)) return {};
        QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        o[QStringLiteral("custom")] = QJsonObject{ { QStringLiteral("keep"), true } };
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return {};
        f.write(QJsonDocument(o).toJson());
    }
    return wav;
}

QJsonObject readJson(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

std::vector<qint32> readInts(const QString &path, BwfInfo *infoOut = nullptr)
{
    const BwfInfo info = BwfReader::read(path);
    if (infoOut) *infoOut = info;
    std::vector<qint32> v;
    if (info.ok) BwfReader::readInt24(path, info, 0, info.frames, &v);
    return v;
}

std::vector<float> readFloats(const QString &path, BwfInfo *infoOut = nullptr)
{
    const BwfInfo info = BwfReader::read(path);
    if (infoOut) *infoOut = info;
    std::vector<float> v;
    if (info.ok) BwfReader::readFrames(path, info, 0, info.frames, &v);
    return v;
}

// The fmt chunk's payload.
QByteArray fmtChunk(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QByteArray all = f.read(4096);
    const int at = int(all.indexOf("fmt "));
    if (at < 0) return {};
    const quint32 size = quint32(quint8(all[at + 4])) | (quint32(quint8(all[at + 5])) << 8);
    return all.mid(at + 8, int(size));
}

QStringList ixmlNames(const QByteArray &x)
{
    QStringList out;
    QXmlStreamReader r(x);
    while (!r.atEnd()) {
        r.readNext();
        if (r.isStartElement() && r.name() == QLatin1String("NAME")) out << r.readElementText();
    }
    return out;
}

bool waitPeaks(RecordingSession &s)
{
    QElapsedTimer t;
    t.start();
    while (s.peakCacheProgress() < 1.0 && t.elapsed() < 60000) QTest::qWait(10);
    return s.peakCacheProgress() >= 1.0;
}

// Run an export and wait for it.
struct ExportResult {
    bool ok = false;
    QString message;
    QStringList files;
};

ExportResult runExport(RecordingSession &s, const ExportRequest &r)
{
    QSignalSpy spy(&s, &RecordingSession::exportFinished);
    s.startExport(r);
    ExportResult res;
    if (!spy.wait(60000) && spy.isEmpty()) return res;
    const auto args = spy.takeFirst();
    res.ok = args.at(0).toBool();
    res.message = args.at(1).toString();
    res.files = args.at(2).toStringList();
    return res;
}

// Pull n stereo frames from the no-device playback.
bool pullFrames(std::vector<float> *out, qint64 n)
{
    out->assign(size_t(n * 2), 0.f);
    qint64 got = 0;
    QElapsedTimer t;
    t.start();
    while (got < n && t.elapsed() < 30000) {
        auto pull = testing::hooks().playbackPull;
        if (!pull) return false;
        got += pull(out->data() + got * 2, n - got);
        if (got < n) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return got == n;
}

} // namespace

class TestRecordingSession : public QObject {
    Q_OBJECT
private slots:
    void init();
    void cleanup();

    void openTake();
    void peakCache();
    void mixRoundTrip();
    void undoRedo();
    void exportStemsRaw();
    void exportMultitrack();
    void exportMixdown();
    void exportRf64AndFloat();
    void editorExtractAndEdits();
    void playbackNoDevice();
    void bareWavs();
    void whyNotAndCancel();
    void perChannelFilesWhileRecording();
    void perChannelFilesRecovered();

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    QString m_take;
    static constexpr qint64 kFrames = 96000;    // 2 s
};

void TestRecordingSession::init()
{
    testing::resetHooks();
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    testing::hooks().sessionCacheDir = m_dir->filePath(QStringLiteral("cache"));
    testing::hooks().settingsFile = m_dir->filePath(QStringLiteral("settings.ini"));
    m_take = writeTake(m_dir->path(), QStringLiteral("Wicked 2026-12-18 Fri eve T1"), kChannels, kFrames);
    QVERIFY(!m_take.isEmpty());
}

void TestRecordingSession::cleanup()
{
    testing::resetHooks();
    m_dir.reset();
}

void TestRecordingSession::openTake()
{
    RecordingSession s;
    QString err;
    const QString side = meta::sidecarPath(m_take, QStringLiteral("quewirec"));
    QVERIFY2(s.open(side, &err), qPrintable(err));
    QVERIFY(s.isOpen());
    QCOMPARE(s.wavPath(), QFileInfo(m_take).absoluteFilePath());
    QCOMPARE(s.sidecarPath(), QFileInfo(side).absoluteFilePath());
    QCOMPARE(s.stemCount(), kChannels);
    QCOMPARE(s.sampleRate(), kRate);
    QCOMPARE(s.frames(), kFrames);
    QVERIFY(std::fabs(s.seconds() - 2.0) < 1e-9);
    for (int i = 0; i < kChannels; ++i) {
        QCOMPARE(s.stem(i).name, stemNames()[i]);
        QCOMPARE(s.stem(i).channel, i);
        QVERIFY(!s.stem(i).edited());
    }
    QCOMPARE(s.meta().markers.size(), 3);
    QCOMPARE(s.meta().markers[1].cueName, QStringLiteral("Defying Gravity"));
    QCOMPARE(s.timecodeAt(0), QStringLiteral("01:00:00:00"));
    QCOMPARE(s.timecodeAt(kRate), QStringLiteral("01:00:01:00"));
    QVERIFY(!s.isDirty());
    waitPeaks(s);   // let the cache finish before the dir goes

    // WAVE_FORMAT_EXTENSIBLE as other apps (FFmpeg, DAWs) expect it: a 40-byte
    // fmt with KSDATAFORMAT_SUBTYPE_PCM.
    const QByteArray fmt = fmtChunk(m_take);
    QCOMPARE(fmt.size(), 40);
    QCOMPARE(fmt.mid(24).toHex(), QByteArray("0100000000001000800000aa00389b71"));

    // The .wav opens the same take.
    RecordingSession w;
    QVERIFY2(w.open(m_take, &err), qPrintable(err));
    QCOMPARE(w.sidecarPath(), QFileInfo(side).absoluteFilePath());
    QCOMPARE(w.stemCount(), kChannels);
    QCOMPARE(w.stem(4).name, QStringLiteral("Vox"));
    waitPeaks(w);

    // Missing files say so plainly.
    RecordingSession x;
    QVERIFY(!x.open(m_dir->filePath(QStringLiteral("nope.quewirec")), &err));
    QVERIFY(err.contains(QStringLiteral("isn't there")));
    QFile::copy(side, m_dir->filePath(QStringLiteral("orphan.quewirec")));
    QJsonObject o = readJson(m_dir->filePath(QStringLiteral("orphan.quewirec")));
    o[QStringLiteral("path")] = m_dir->filePath(QStringLiteral("gone.wav"));
    {
        QFile f(m_dir->filePath(QStringLiteral("orphan.quewirec")));
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(o).toJson());
    }
    QVERIFY(!x.open(m_dir->filePath(QStringLiteral("orphan.quewirec")), &err));
    QVERIFY2(err.contains(QStringLiteral("missing")), qPrintable(err));
}

void TestRecordingSession::peakCache()
{
    RecordingSession s;
    QVERIFY(s.open(m_take));
    QVERIFY(waitPeaks(s));
    const QString cache = meta::sidecarPath(m_take, QStringLiteral("quewirec")) + QStringLiteral(".peaks");
    QVERIFY(QFileInfo::exists(cache));

    // Whole take into 100 buckets (960 samples each → the 256-sample level):
    // each bucket's min/max is that of the 256-blocks it touches.
    QVector<float> mm;
    for (int c : { 0, 3, 5 }) {
        QVERIFY(s.peaks(c, 0, kFrames, 100, &mm));
        QCOMPARE(mm.size(), 200);
        for (int b = 0; b < 100; ++b) {
            const qint64 a = qint64(std::floor(b * 960.0)), e = qint64(std::floor((b + 1) * 960.0));
            float lo = 1e9f, hi = -1e9f;
            for (qint64 t = (a / 256) * 256; t < std::min<qint64>(kFrames, ((e + 255) / 256) * 256); ++t) {
                lo = std::min(lo, src(c, t));
                hi = std::max(hi, src(c, t));
            }
            QVERIFY2(std::fabs(mm[2 * b] - lo) < 1.0f / 32767 + 1e-6f, qPrintable(QString::number(b)));
            QVERIFY2(std::fabs(mm[2 * b + 1] - hi) < 1.0f / 32767 + 1e-6f, qPrintable(QString::number(b)));
        }
    }
    // The impulse on channel 2 (at 1500) shows at every zoom.
    QVERIFY(s.peaks(2, 0, kFrames, 10, &mm));
    QVERIFY(mm[1] > 0.94f);
    // Zoomed right in: the samples themselves.
    QVERIFY(s.peaks(1, 990, 1090, 100, &mm));
    for (int b = 0; b < 100; ++b) {
        QVERIFY(std::fabs(mm[2 * b] - src(1, 990 + b)) < 1e-6f);
        QVERIFY(std::fabs(mm[2 * b + 1] - src(1, 990 + b)) < 1e-6f);
    }
    s.close();

    // Reopened: the cache is used as it is.
    RecordingSession again;
    QVERIFY(again.open(m_take));
    QCOMPARE(again.peakCacheProgress(), 1.0);
    QVERIFY(again.peaks(0, 0, -1, 50, &mm));
    again.close();

    // The WAV changed (its time): the cache is stale and rebuilt.
    {
        QFile f(m_take);
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.setFileTime(QDateTime::currentDateTime().addSecs(-3600), QFileDevice::FileModificationTime));
    }
    RecordingSession stale;
    QSignalSpy prog(&stale, &RecordingSession::peakCacheChanged);
    QVERIFY(stale.open(m_take));
    QVERIFY(stale.peakCacheProgress() < 1.0);
    QVERIFY(!stale.peaks(0, 0, -1, 50, &mm));    // not until it's built
    QVERIFY(waitPeaks(stale));
    QVERIFY(stale.peaks(0, 0, -1, 50, &mm));
    QTRY_VERIFY(!prog.isEmpty() && prog.last().at(0).toDouble() == 1.0);
}

void TestRecordingSession::mixRoundTrip()
{
    const QString side = meta::sidecarPath(m_take, QStringLiteral("quewirec"));
    {
        RecordingSession s;
        QVERIFY(s.open(side));
        QSignalSpy dirty(&s, &RecordingSession::dirtyChanged);
        QSignalSpy changed(&s, &RecordingSession::stemsChanged);
        StemMix a = s.stem(0);
        a.name = QStringLiteral("Kick In");
        a.gainDb = -6.5;
        a.pan = -0.25;
        a.color = QColor(200, 10, 20);
        s.setStem(0, a);
        StemMix b = s.stem(3);
        b.mute = true;
        b.hidden = true;
        s.setStem(3, b);
        StemMix c = s.stem(4);
        c.solo = true;
        c.gainDb = -std::numeric_limits<double>::infinity();
        s.setStem(4, c);
        QVERIFY(s.isDirty());
        QCOMPARE(dirty.count(), 1);
        QCOMPARE(changed.count(), 3);
        QString err;
        QVERIFY2(s.save(&err), qPrintable(err));
        QVERIFY(!s.isDirty());
        QCOMPARE(dirty.count(), 2);
        waitPeaks(s);
    }
    // Everything else in the sidecar is untouched.
    const QJsonObject o = readJson(side);
    QCOMPARE(o.value(QStringLiteral("format")).toString(), QStringLiteral("quewirec"));
    QVERIFY(o.value(QStringLiteral("custom")).toObject().value(QStringLiteral("keep")).toBool());
    QCOMPARE(o.value(QStringLiteral("markers")).toArray().size(), 3);
    QCOMPARE(o.value(QStringLiteral("mix")).toObject().value(QStringLiteral("stems")).toArray().size(), kChannels);
    // The recorder rewriting the json (recovery) keeps the mix too.
    TakeMeta t;
    QVERIFY(meta::fromJson(o, &t));
    QVERIFY(meta::writeJson(t, nullptr));
    QVERIFY(readJson(side).contains(QStringLiteral("mix")));

    RecordingSession s;
    QVERIFY(s.open(m_take));
    QCOMPARE(s.stem(0).name, QStringLiteral("Kick In"));
    QCOMPARE(s.stem(0).gainDb, -6.5);
    QCOMPARE(s.stem(0).pan, -0.25);
    QCOMPARE(s.stem(0).color, QColor(200, 10, 20));
    QVERIFY(s.stem(3).mute && s.stem(3).hidden && !s.stem(3).solo);
    QVERIFY(s.stem(4).solo);
    QVERIFY(s.stem(4).gainDb <= -96.0);
    QCOMPARE(s.stem(1).name, QStringLiteral("Snare"));
    QVERIFY(!s.isDirty());
    waitPeaks(s);
}

void TestRecordingSession::undoRedo()
{
    RecordingSession s;
    QVERIFY(s.open(m_take));
    QUndoStack *u = s.undoStack();
    QVERIFY(u);
    StemMix a = s.stem(2);
    a.gainDb = -3;
    s.setStem(2, a);
    a.gainDb = -4;
    s.setStem(2, a);
    a.pan = 0.5;
    s.setStem(2, a);
    QCOMPARE(u->count(), 1);            // a fader drag is one step
    StemMix m = s.stem(2);
    m.mute = true;
    s.setStem(2, m);
    QCOMPARE(u->count(), 2);
    s.setStem(2, s.stem(2));            // no change, no step
    QCOMPARE(u->count(), 2);
    QVERIFY(s.isDirty());

    u->undo();
    QVERIFY(!s.stem(2).mute);
    QCOMPARE(s.stem(2).gainDb, -4.0);
    u->undo();
    QCOMPARE(s.stem(2).gainDb, 0.0);
    QCOMPARE(s.stem(2).pan, 0.0);
    QVERIFY(!s.isDirty());              // back where it was opened
    u->redo();
    QCOMPARE(s.stem(2).gainDb, -4.0);
    QVERIFY(s.isDirty());
    QVERIFY(s.save());
    QVERIFY(!s.isDirty());
    u->undo();
    QVERIFY(s.isDirty());
    waitPeaks(s);
}

void TestRecordingSession::exportStemsRaw()
{
    RecordingSession s;
    QVERIFY(s.open(m_take));
    StemMix r = s.stem(1);
    r.name = QStringLiteral("Snare Top");      // the current name is what's exported
    s.setStem(1, r);
    const QString out = m_dir->filePath(QStringLiteral("stems"));
    QDir().mkpath(out);

    ExportRequest req;
    req.kind = ExportRequest::Kind::Stems;
    req.fromSample = 10000;
    req.toSample = 70000;
    req.folder = out;
    req.applyEdits = false;
    QSignalSpy prog(&s, &RecordingSession::exportProgress);
    const ExportResult res = runExport(s, req);
    QVERIFY2(res.ok, qPrintable(res.message));
    QCOMPARE(res.files.size(), kChannels);
    QVERIFY(!prog.isEmpty());
    QVERIFY(!s.isExporting());
    const QString base = QFileInfo(m_take).completeBaseName();
    QCOMPARE(QFileInfo(res.files[0]).fileName(), base + QStringLiteral(" - 01 Kick.wav"));
    QCOMPARE(QFileInfo(res.files[1]).fileName(), base + QStringLiteral(" - 02 Snare Top.wav"));
    for (int c = 0; c < kChannels; ++c) {
        BwfInfo info;
        const auto v = readInts(res.files[c], &info);
        QVERIFY(info.ok);
        QCOMPARE(info.format.channels, 1);
        QCOMPARE(info.frames, qint64(60000));
        QCOMPARE(qint64(v.size()), qint64(60000));
        for (qint64 t = 0; t < 60000; ++t)
            if (v[size_t(t)] != srcInt(c, 10000 + t)) QFAIL(qPrintable(QStringLiteral("stem %1 sample %2").arg(c).arg(t)));
        // Timecode moved to the range, name, markers inside the range moved.
        QCOMPARE(info.bext.timeReference, kTimeRef + 10000);
        QCOMPARE(ixmlNames(info.ixml), QStringList{ c == 1 ? QStringLiteral("Snare Top") : stemNames()[c] });
        QCOMPARE(info.cues.size(), 2);
        QCOMPARE(info.cues[0].sample, quint32(24000 - 10000));
        QCOMPARE(info.cues[1].sample, quint32(60000 - 10000));
        QVERIFY(info.cues[0].label.contains(QStringLiteral("Defying Gravity")));
        bool inam = false;
        for (const auto &p : info.info)
            if (p.first == "INAM") inam = p.second == QFileInfo(res.files[c]).completeBaseName();
        QVERIFY(inam);
    }
    // Nothing left half-written; a second export doesn't overwrite the first.
    QCOMPARE(QDir(out).entryList({ QStringLiteral("*.part") }, QDir::Files).size(), 0);
    req.stems = { 0 };
    const ExportResult again = runExport(s, req);
    QVERIFY(again.ok);
    QCOMPARE(QFileInfo(again.files[0]).fileName(), base + QStringLiteral(" - 01 Kick (2).wav"));
    waitPeaks(s);
}

void TestRecordingSession::exportMultitrack()
{
    RecordingSession s;
    QVERIFY(s.open(m_take));
    ExportRequest req;
    req.kind = ExportRequest::Kind::Multitrack;
    req.stems = { 4, 1 };
    req.path = m_dir->filePath(QStringLiteral("multi.wav"));
    const ExportResult res = runExport(s, req);
    QVERIFY2(res.ok, qPrintable(res.message));
    QCOMPARE(res.files, QStringList{ QFileInfo(req.path).absoluteFilePath() });
    BwfInfo info;
    const auto v = readInts(req.path, &info);
    QCOMPARE(info.format.channels, 2);
    QCOMPARE(info.frames, kFrames);
    for (qint64 t = 0; t < kFrames; ++t) {
        if (v[size_t(2 * t)] != srcInt(4, t) || v[size_t(2 * t + 1)] != srcInt(1, t))
            QFAIL(qPrintable(QStringLiteral("sample %1").arg(t)));
    }
    QCOMPARE(ixmlNames(info.ixml), (QStringList{ "Vox", "Snare" }));
    QCOMPARE(info.bext.timeReference, kTimeRef);
    QCOMPARE(info.cues.size(), 3);

    // Hidden stems are left out when none are chosen.
    StemMix h = s.stem(5);
    h.hidden = true;
    s.setStem(5, h);
    req.stems.clear();
    req.path = m_dir->filePath(QStringLiteral("multi2.wav"));
    QVERIFY(runExport(s, req).ok);
    QCOMPARE(BwfReader::read(req.path).format.channels, kChannels - 1);
    waitPeaks(s);
}

void TestRecordingSession::exportMixdown()
{
    RecordingSession s;
    QVERIFY(s.open(m_take));
    // Kick -6 dB hard left, Snare 0 dB pan +0.5, Bass muted, the rest -inf
    // except Vox at +3 dB centre.
    auto set = [&](int i, double g, double pan, bool mute = false) {
        StemMix x = s.stem(i);
        x.gainDb = g;
        x.pan = pan;
        x.mute = mute;
        s.setStem(i, x);
    };
    set(0, -6.0, -1.0);
    set(1, 0.0, 0.5);
    set(2, 0.0, 0.0, true);
    set(3, -200.0, 0.0);
    set(4, 3.0, 0.0);
    set(5, -std::numeric_limits<double>::infinity(), 0.0);
    auto gains = [](double db, double pan, double *l, double *r) {
        const double g = std::pow(10.0, db / 20.0), th = (pan + 1.0) * M_PI / 4.0;
        *l = g * std::cos(th);
        *r = g * std::sin(th);
    };
    double l0, r0, l1, r1, l4, r4;
    gains(-6.0, -1.0, &l0, &r0);
    gains(0.0, 0.5, &l1, &r1);
    gains(3.0, 0.0, &l4, &r4);

    ExportRequest req;
    req.kind = ExportRequest::Kind::Mixdown;
    req.fromSample = 4800;
    req.toSample = 52800;
    req.float32 = true;
    req.path = m_dir->filePath(QStringLiteral("mix.wav"));
    ExportResult res = runExport(s, req);
    QVERIFY2(res.ok, qPrintable(res.message));
    BwfInfo info;
    auto v = readFloats(req.path, &info);
    QCOMPARE(info.format.channels, 2);
    QVERIFY(info.format.isFloat);
    QCOMPARE(info.frames, qint64(48000));
    QCOMPARE(info.bext.timeReference, kTimeRef + 4800);
    QCOMPARE(info.cues.size(), 1);      // Q 2 at 24000
    for (qint64 t = 0; t < 48000; ++t) {
        const qint64 x = 4800 + t;
        const double L = src(0, x) * l0 + src(1, x) * l1 + src(4, x) * l4;
        const double R = src(0, x) * r0 + src(1, x) * r1 + src(4, x) * r4;
        if (std::fabs(v[size_t(2 * t)] - L) > 1e-5 || std::fabs(v[size_t(2 * t + 1)] - R) > 1e-5)
            QFAIL(qPrintable(QStringLiteral("sample %1: %2/%3 vs %4/%5").arg(t).arg(v[size_t(2 * t)]).arg(v[size_t(2 * t + 1)]).arg(L).arg(R)));
    }

    // Solo: only the soloed stem (Snare) is heard.
    StemMix so = s.stem(1);
    so.solo = true;
    s.setStem(1, so);
    req.path = m_dir->filePath(QStringLiteral("solo.wav"));
    res = runExport(s, req);
    QVERIFY2(res.ok, qPrintable(res.message));
    v = readFloats(req.path, &info);
    for (qint64 t = 0; t < 48000; ++t) {
        const qint64 x = 4800 + t;
        if (std::fabs(v[size_t(2 * t)] - src(1, x) * l1) > 1e-6 || std::fabs(v[size_t(2 * t + 1)] - src(1, x) * r1) > 1e-6)
            QFAIL(qPrintable(QStringLiteral("solo sample %1").arg(t)));
    }

    // "Make a cue from the selection": a 24-bit stereo mix of the range.
    const QString cue = m_dir->filePath(QStringLiteral("cue.wav"));
    QSignalSpy spy(&s, &RecordingSession::exportFinished);
    s.startMakeCueFile(1000, 5000, cue);
    QVERIFY(spy.wait(60000));
    QVERIFY2(spy.first().at(0).toBool(), qPrintable(spy.first().at(1).toString()));
    info = BwfReader::read(cue);
    QVERIFY(info.ok);
    QCOMPARE(info.format.channels, 2);
    QVERIFY(!info.format.isFloat);
    QCOMPARE(info.frames, qint64(4000));
    waitPeaks(s);
}

void TestRecordingSession::exportRf64AndFloat()
{
    // A float take written as RF64 (threshold lowered), exported as RF64 too.
    const QString wav = writeTake(m_dir->path(), QStringLiteral("Big T1"), 3, 30000, true, 64 * 1024);
    BwfInfo in = BwfReader::read(wav);
    QVERIFY(in.rf64);
    RecordingSession s;
    QString err;
    QVERIFY2(s.open(wav, &err), qPrintable(err));
    QCOMPARE(s.frames(), qint64(30000));
    testing::hooks().rf64Threshold = 32 * 1024;
    ExportRequest req;
    req.kind = ExportRequest::Kind::Stems;
    req.folder = m_dir->path();
    req.float32 = true;
    req.stems = { 2 };
    const ExportResult res = runExport(s, req);
    QVERIFY2(res.ok, qPrintable(res.message));
    BwfInfo info;
    const auto v = readFloats(res.files[0], &info);
    QVERIFY(info.rf64);
    QVERIFY(info.format.isFloat);
    QCOMPARE(info.frames, qint64(30000));
    for (qint64 t = 0; t < 30000; ++t)
        if (v[size_t(t)] != src(2, t)) QFAIL(qPrintable(QStringLiteral("sample %1").arg(t)));
    waitPeaks(s);
}

void TestRecordingSession::editorExtractAndEdits()
{
    RecordingSession s;
    QVERIFY(s.open(m_take));
    QVERIFY(waitPeaks(s));

    // Open Snare [20000, 60000) in the editor: extracted to a mono file first.
    std::shared_ptr<quewi::audio::AudioEditorModel> model;
    bool called = false;
    double lastProgress = 0.0;
    s.openStemInEditor(1, 20000, 60000,
                       [&](std::shared_ptr<quewi::audio::AudioEditorModel> m) { model = m; called = true; },
                       [&](double p) { lastProgress = p; });
    QTRY_VERIFY_WITH_TIMEOUT(called, 60000);
    QVERIFY(model);
    QCOMPARE(lastProgress, 1.0);
    QCOMPARE(model->trackCount(), 1);
    QCOMPARE(model->track(0)->name(), QStringLiteral("Snare"));
    QCOMPARE(int(model->track(0)->regions().size()), 1);
    const auto file = model->track(0)->regions().front().sourceFile;
    QVERIFY(file);
    const QString extracted = file->path();
    QVERIFY(extracted.startsWith(testing::hooks().sessionCacheDir));
    {
        BwfInfo info;
        const auto v = readInts(extracted, &info);
        QCOMPARE(info.format.channels, 1);
        QCOMPARE(info.frames, qint64(40000));
        for (qint64 t = 0; t < 40000; ++t)
            if (v[size_t(t)] != srcInt(1, 20000 + t)) QFAIL(qPrintable(QStringLiteral("extract %1").arg(t)));
        QCOMPARE(info.bext.timeReference, kTimeRef + 20000);
    }

    // Untouched → nothing stored.
    s.commitStemEdits(1, *model);
    QVERIFY(!s.stem(1).edited());
    QVERIFY(!s.isDirty());

    // Half the level on the whole region, then keep it.
    const QUuid rid = model->track(0)->regions().front().id;
    model->setRegionGain(rid, float(20.0 * std::log10(0.5)));
    s.commitStemEdits(1, *model);
    QVERIFY(s.stem(1).edited());
    QVERIFY(s.isDirty());
    const QJsonObject e = s.stem(1).edits;
    QCOMPARE(qint64(e.value(QStringLiteral("from")).toDouble()), qint64(20000));
    QCOMPARE(qint64(e.value(QStringLiteral("to")).toDouble()), qint64(60000));

    // The waveform shows the edit once it's rendered.
    QVector<float> mm;
    QTRY_VERIFY_WITH_TIMEOUT(s.peaks(1, 30000, 30064, 64, &mm)
                                 && std::fabs(mm[2 * 10] - 0.5f * src(1, 30010)) < 1e-5f, 60000);
    QVERIFY(s.peaks(1, 10000, 10064, 64, &mm));
    QVERIFY(std::fabs(mm[0] - src(1, 10000)) < 1e-6f);

    // Exported with edits: halved inside the range, untouched outside.
    ExportRequest req;
    req.kind = ExportRequest::Kind::Stems;
    req.stems = { 1 };
    req.folder = m_dir->path();
    ExportResult res = runExport(s, req);
    QVERIFY2(res.ok, qPrintable(res.message));
    auto v = readInts(res.files[0]);
    QCOMPARE(qint64(v.size()), kFrames);
    for (qint64 t = 0; t < kFrames; ++t) {
        const bool in = t >= 20000 && t < 60000;
        const double want = in ? srcInt(1, t) * 0.5 : srcInt(1, t);
        if (std::fabs(v[size_t(t)] - want) > (in ? 2.0 : 0.0))
            QFAIL(qPrintable(QStringLiteral("edited sample %1: %2 vs %3").arg(t).arg(v[size_t(t)]).arg(want)));
    }
    // …and raw when asked.
    req.applyEdits = false;
    res = runExport(s, req);
    QVERIFY(res.ok);
    v = readInts(res.files[0]);
    for (qint64 t = 0; t < kFrames; ++t)
        if (v[size_t(t)] != srcInt(1, t)) QFAIL(qPrintable(QStringLiteral("raw sample %1").arg(t)));
    // The mixdown always has the edits: Snare alone, centre.
    for (int i = 0; i < kChannels; ++i)
        if (i != 1) {
            StemMix m = s.stem(i);
            m.mute = true;
            s.setStem(i, m);
        }
    ExportRequest mix;
    mix.kind = ExportRequest::Kind::Mixdown;
    mix.float32 = true;
    mix.path = m_dir->filePath(QStringLiteral("edited mix.wav"));
    res = runExport(s, mix);
    QVERIFY2(res.ok, qPrintable(res.message));
    const auto f = readFloats(mix.path);
    const float c = float(std::cos(M_PI / 4));
    QVERIFY(std::fabs(f[size_t(2 * 30000)] - 0.5f * src(1, 30000) * c) < 1e-5f);
    QVERIFY(std::fabs(f[size_t(2 * 10000)] - src(1, 10000) * c) < 1e-5f);

    // Saved and reopened: the edits come back with the stem.
    QVERIFY(s.save());
    s.close();
    QVERIFY(s.open(m_take));
    QVERIFY(s.stem(1).edited());
    QCOMPARE(s.stem(1).edits, e);

    // The editor again, on [0, 10000): it opens on [0, 60000) so the existing
    // edit is in it — moved by 20000, with the untouched start before it.
    model.reset();
    called = false;
    s.openStemInEditor(1, 0, 10000, [&](std::shared_ptr<quewi::audio::AudioEditorModel> m) { model = m; called = true; });
    QTRY_VERIFY_WITH_TIMEOUT(called, 60000);
    QVERIFY(model);
    const auto &regs = model->track(0)->regions();
    QCOMPARE(int(regs.size()), 2);
    QCOMPARE(regs[0].timelinePosSamples, qint64(0));
    QCOMPARE(regs[0].srcInSamples, qint64(0));
    QCOMPARE(regs[0].srcOutSamples, qint64(20000));
    QCOMPARE(regs[0].gainDb, 0.f);
    QCOMPARE(regs[1].timelinePosSamples, qint64(20000));
    QCOMPARE(regs[1].srcInSamples, qint64(20000));
    QCOMPARE(regs[1].srcOutSamples, qint64(60000));
    QVERIFY(std::fabs(regs[1].gainDb - float(20.0 * std::log10(0.5))) < 1e-4f);
    QVERIFY(regs[1].sourceFile && regs[1].sourceFile->path().contains(QStringLiteral("0-60000")));

    // Revert: undoable.
    s.clearStemEdits(1);
    QVERIFY(!s.stem(1).edited());
    s.undoStack()->undo();
    QVERIFY(s.stem(1).edited());
    waitPeaks(s);
}

void TestRecordingSession::playbackNoDevice()
{
    testing::hooks().playbackWithoutDevice = true;
    RecordingSession s;
    QVERIFY(s.open(m_take));
    // Only Bass, hard left at unity.
    for (int i = 0; i < kChannels; ++i) {
        StemMix m = s.stem(i);
        m.mute = i != 2;
        m.pan = i == 2 ? -1.0 : 0.0;
        s.setStem(i, m);
    }
    QSignalSpy playing(&s, &RecordingSession::playingChanged);
    QSignalSpy moved(&s, &RecordingSession::playheadMoved);
    s.play(1000);
    QVERIFY(s.isPlaying());
    QCOMPARE(playing.count(), 1);
    std::vector<float> buf;
    QVERIFY(pullFrames(&buf, 4800));
    for (qint64 t = 0; t < 4800; ++t) {
        if (std::fabs(buf[size_t(2 * t)] - src(2, 1000 + t)) > 1e-6f || std::fabs(buf[size_t(2 * t + 1)]) > 1e-6f)
            QFAIL(qPrintable(QStringLiteral("played sample %1").arg(t)));
    }
    QCOMPARE(s.playhead(), qint64(5800));
    QTRY_VERIFY(!moved.isEmpty() && moved.last().at(0).toLongLong() == 5800);
    const QVector<float> lv = s.takeLevels();
    QCOMPARE(lv.size(), kChannels);
    QVERIFY(lv[2] > 0.25f);             // the impulse at 1500 is 0.95, the sine 0.3
    // Meters are post-fader, pre-mute (like a desk): Kick is muted but metered.
    QVERIFY(lv[0] > 0.05f);
    StemMix off = s.stem(5);
    off.gainDb = -std::numeric_limits<double>::infinity();
    s.setStem(5, off);
    s.takeLevels();
    QVERIFY(pullFrames(&buf, 480));
    QCOMPARE(s.takeLevels()[5], 0.f);
    s.play(1000);                       // back to where the checks below expect
    QVERIFY(pullFrames(&buf, 4800));

    // Live gain: -6.02 dB takes effect on the next pull.
    StemMix g = s.stem(2);
    g.gainDb = 20.0 * std::log10(0.5);
    s.setStem(2, g);
    QVERIFY(pullFrames(&buf, 480));
    for (qint64 t = 0; t < 480; ++t)
        if (std::fabs(buf[size_t(2 * t)] - 0.5f * src(2, 5800 + t)) > 1e-6f) QFAIL(qPrintable(QStringLiteral("gain %1").arg(t)));

    // Loop [2000, 3000): after the loop end it goes back to the start.
    s.setLoop(2000, 3000);
    s.play(2000);
    QCOMPARE(playing.count(), 1);       // still playing: no new signal
    QVERIFY(pullFrames(&buf, 2500));
    for (qint64 t = 0; t < 2500; ++t) {
        const qint64 at = 2000 + (t % 1000);
        if (std::fabs(buf[size_t(2 * t)] - 0.5f * src(2, at)) > 1e-6f) QFAIL(qPrintable(QStringLiteral("loop %1").arg(t)));
    }
    s.setLoop(0, -1);

    // Edited stem: its render is what plays.
    s.stop();
    QCOMPARE(playing.count(), 2);
    QVERIFY(!s.isPlaying());
    QVERIFY(!testing::hooks().playbackPull);
    std::shared_ptr<quewi::audio::AudioEditorModel> model;
    s.openStemInEditor(2, 40000, 50000, [&](std::shared_ptr<quewi::audio::AudioEditorModel> m) { model = m; });
    QTRY_VERIFY_WITH_TIMEOUT(model != nullptr, 60000);
    model->setRegionGain(model->track(0)->regions().front().id, -200.f);     // silence it
    s.commitStemEdits(2, *model);
    QVERIFY(waitPeaks(s));
    QVector<float> mm;
    QTRY_VERIFY_WITH_TIMEOUT(s.peaks(2, 45000, 45064, 64, &mm) && std::fabs(mm[1]) < 1e-6f
                                 && std::fabs(mm[0]) < 1e-6f, 60000);
    s.play(39000);
    QVERIFY(pullFrames(&buf, 2000));
    for (qint64 t = 0; t < 2000; ++t) {
        const float want = t < 1000 ? 0.5f * src(2, 39000 + t) : 0.f;
        if (std::fabs(buf[size_t(2 * t)] - want) > 1e-6f) QFAIL(qPrintable(QStringLiteral("edited play %1").arg(t)));
    }

    // To the end: it stops by itself.
    s.play(kFrames - 1000);
    QVERIFY(pullFrames(&buf, 1000));
    for (int i = 0; i < 20 && s.isPlaying(); ++i) {
        auto pull = testing::hooks().playbackPull;
        if (pull) pull(buf.data(), 100);
        QTest::qWait(20);
    }
    QTRY_VERIFY_WITH_TIMEOUT(!s.isPlaying(), 30000);
    QCOMPARE(s.playhead(), kFrames);
    QCOMPARE(playing.last().at(0).toBool(), false);
}

void TestRecordingSession::bareWavs()
{
    // Another app's poly BWF: iXML track names, cue markers, no sidecar.
    const QString named = writeTake(m_dir->path(), QStringLiteral("FromReaper"), 3, 9600, false, 0, false);
    QVERIFY(!QFileInfo::exists(meta::sidecarPath(named, QStringLiteral("quewirec"))));
    {
        RecordingSession s;
        QString err;
        QVERIFY2(s.open(named, &err), qPrintable(err));
        QCOMPARE(s.stemCount(), 3);
        QCOMPARE(s.stem(0).name, QStringLiteral("Kick"));
        QCOMPARE(s.stem(2).name, QStringLiteral("Bass"));
        QCOMPARE(s.meta().markers.size(), 1);   // the one at 1000 (the others are past the end)
        QCOMPARE(s.meta().markers[0].sample, qint64(1000));
        QCOMPARE(s.timecodeAt(0), QStringLiteral("01:00:00:00"));
        QVERIFY(QFileInfo(s.sidecarPath()).fileName().endsWith(QStringLiteral(".quewirec")));
        QVERIFY(waitPeaks(s));
        QVERIFY(QFileInfo::exists(named + QStringLiteral(".peaks")));
        StemMix m = s.stem(1);
        m.gainDb = -10;
        s.setStem(1, m);
        QVERIFY(s.save());
    }
    // Saving made it a sidecar of its own, finalized (recovery leaves it be).
    const QJsonObject o = readJson(meta::sidecarPath(named, QStringLiteral("quewirec")));
    QCOMPARE(o.value(QStringLiteral("format")).toString(), QStringLiteral("quewirec"));
    QVERIFY(o.value(QStringLiteral("finalized")).toBool());
    QVERIFY(o.contains(QStringLiteral("mix")));
    QVERIFY(ShowRecorder::recoverUnfinished(m_dir->path()).isEmpty());
    {
        RecordingSession s;
        QVERIFY(s.open(meta::sidecarPath(named, QStringLiteral("quewirec"))));
        QCOMPARE(s.stem(1).gainDb, -10.0);
        QCOMPARE(s.stem(1).name, QStringLiteral("Snare"));
        waitPeaks(s);
    }

    // A plain 16-bit PCM WAV, no metadata at all: "Ch n".
    const QString plain = m_dir->filePath(QStringLiteral("plain16.wav"));
    {
        QFile f(plain);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QDataStream ds(&f);
        ds.setByteOrder(QDataStream::LittleEndian);
        const int ch = 2, frames = 4000;
        const quint32 data = quint32(frames * ch * 2);
        f.write("RIFF");
        ds << quint32(36 + data);
        f.write("WAVEfmt ");
        ds << quint32(16) << quint16(1) << quint16(ch) << quint32(kRate) << quint32(kRate * ch * 2) << quint16(ch * 2)
           << quint16(16);
        f.write("data");
        ds << data;
        for (int t = 0; t < frames; ++t)
            for (int c = 0; c < ch; ++c) ds << qint16((t * (c + 1) * 7) % 30000 - 15000);
    }
    RecordingSession p;
    QString err;
    QVERIFY2(p.open(plain, &err), qPrintable(err));
    QCOMPARE(p.stemCount(), 2);
    QCOMPARE(p.stem(0).name, QStringLiteral("Ch 1"));
    QCOMPARE(p.stem(1).name, QStringLiteral("Ch 2"));
    QCOMPARE(p.frames(), qint64(4000));
    ExportRequest req;
    req.kind = ExportRequest::Kind::Stems;
    req.folder = m_dir->path();
    req.stems = { 1 };
    const ExportResult res = runExport(p, req);
    QVERIFY2(res.ok, qPrintable(res.message));
    const auto v = readInts(res.files[0]);
    QCOMPARE(int(v.size()), 4000);
    for (int t = 0; t < 4000; ++t)
        if (v[size_t(t)] != ((t * 2 * 7) % 30000 - 15000) * 256) QFAIL(qPrintable(QStringLiteral("16-bit %1").arg(t)));
    waitPeaks(p);

    // Not a WAV at all.
    const QString junk = m_dir->filePath(QStringLiteral("junk.wav"));
    {
        QFile f(junk);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("not a wav file at all, sorry");
    }
    RecordingSession j;
    QVERIFY(!j.open(junk, &err));
    QVERIFY(err.contains(QStringLiteral("isn't a WAV file")));
}

void TestRecordingSession::whyNotAndCancel()
{
    RecordingSession closed;
    ExportRequest req;
    req.folder = m_dir->path();
    QCOMPARE(closed.whyNotExport(req), QStringLiteral("Open a recording first."));

    RecordingSession s;
    QVERIFY(s.open(m_take));
    QCOMPARE(s.whyNotExport(req), QString());
    ExportRequest e = req;
    e.folder.clear();
    QVERIFY(s.whyNotExport(e).contains(QStringLiteral("Choose a folder")));
    e.folder = m_dir->filePath(QStringLiteral("SSD unplugged"));
    QVERIFY(s.whyNotExport(e).contains(QStringLiteral("is the drive plugged in?")));
    e = req;
    e.fromSample = 5000;
    e.toSample = 5000;
    QVERIFY(s.whyNotExport(e).contains(QStringLiteral("selection is empty")));
    e = req;
    e.stems = { 9 };
    QVERIFY(s.whyNotExport(e).contains(QStringLiteral("Stem 10 isn't in this recording")));
    e = req;
    e.kind = ExportRequest::Kind::Mixdown;
    QVERIFY(s.whyNotExport(e).contains(QStringLiteral("where to save")));
    e.path = m_take;
    QVERIFY(s.whyNotExport(e).contains(QStringLiteral("recording itself")));
    e.path = m_dir->filePath(QStringLiteral("m.wav"));
    QCOMPARE(s.whyNotExport(e), QString());
    for (int i = 0; i < kChannels; ++i) {
        StemMix m = s.stem(i);
        m.mute = true;
        s.setStem(i, m);
    }
    QVERIFY(s.whyNotExport(e).contains(QStringLiteral("muted")));
    // Disk full.
    testing::hooks().freeBytes = [](const QString &) { return qint64(1000); };
    QVERIFY(s.whyNotExport(req).contains(QStringLiteral("isn't enough space")));
    // A refused export says why through exportFinished, and writes nothing.
    const ExportResult refused = runExport(s, req);
    QVERIFY(!refused.ok);
    QVERIFY(refused.message.contains(QStringLiteral("isn't enough space")));
    testing::hooks().freeBytes = nullptr;
    waitPeaks(s);
    s.close();

    // Cancel: a longer take, cancelled as soon as it reports progress.
    const QString longTake = writeTake(m_dir->path(), QStringLiteral("Long T1"), kChannels, kRate * 40);
    QVERIFY(s.open(longTake));
    const QString out = m_dir->filePath(QStringLiteral("cancel"));
    QDir().mkpath(out);
    ExportRequest c;
    c.kind = ExportRequest::Kind::Stems;
    c.folder = out;
    connect(&s, &RecordingSession::exportProgress, &s, [&s] { s.cancelExport(); });
    QSignalSpy done(&s, &RecordingSession::exportFinished);
    s.startExport(c);
    QVERIFY(s.isExporting());
    QCOMPARE(s.whyNotExport(c).contains(QStringLiteral("already running")), true);
    QVERIFY(done.wait(60000));
    QVERIFY(!s.isExporting());
    QCOMPARE(done.first().at(0).toBool(), false);
    QVERIFY(done.first().at(1).toString().contains(QStringLiteral("cancelled")));
    QVERIFY(done.first().at(2).toStringList().isEmpty());
    QCOMPARE(QDir(out).entryList(QDir::Files).size(), 0);   // no stems, no .part
    s.close();          // waits for the peak build
}

namespace {
// The fake desk of test_show_recorder: channel c (1-based) carries c/16.
void installFakeDesk(qint64 freeBytes)
{
    auto &h = testing::hooks();
    h.useDevices = true;
    InputDevice d;
    d.id = "fake-desk";
    d.name = QStringLiteral("Fake Desk");
    d.maxChannels = 8;
    d.sampleRates = { 48000 };
    d.isDefault = true;
    h.devices = { d };
    h.freeBytes = [freeBytes](const QString &) { return freeBytes; };
    h.sizePatchMs = 200;
    h.sourceFactory = []() -> std::unique_ptr<CaptureSource> {
        return std::make_unique<FakeCaptureSource>(
            8,
            [](float *out, qint64, qint64 frames, int ch) {
                for (qint64 f = 0; f < frames; ++f)
                    for (int c = 0; c < ch; ++c) out[f * ch + c] = float(c + 1) / 16.f;
            },
            480, true);
    };
}
} // namespace

void TestRecordingSession::perChannelFilesWhileRecording()
{
    installFakeDesk(100LL * 1024 * 1024 * 1024);
    RecorderSettings st;
    st.deviceId = "fake-desk";
    st.sampleRate = 48000;
    st.channels = { 2, 5, 1 };
    st.channelNames = { QStringLiteral("Kick"), QString(), QStringLiteral("Vox") };
    st.folder = m_dir->path();
    st.info.show = QStringLiteral("Wicked");
    st.tcSource = TimecodeSource::FreeRun;
    st.tcRate = Timecode::Rate::Fps25;
    st.freeRunStart = QStringLiteral("10:00:00:00");
    st.alsoPerChannelFiles = true;

    // The setting round-trips.
    ShowRecorder::saveSettings(st);
    QVERIFY(ShowRecorder::loadSettings().alsoPerChannelFiles);
    RecorderSettings off = st;
    off.alsoPerChannelFiles = false;
    ShowRecorder::saveSettings(off);
    QVERIFY(!ShowRecorder::loadSettings().alsoPerChannelFiles);

    ShowRecorder rec;
    QVERIFY2(rec.start(st), qPrintable(rec.lastError()));
    QTRY_VERIFY_WITH_TIMEOUT(rec.elapsedSeconds() > 0.3, 30000);
    rec.addMarker(QStringLiteral("manual"), QStringLiteral("Here"));
    QTRY_VERIFY_WITH_TIMEOUT(rec.elapsedSeconds() > 0.6, 30000);
    rec.stop();
    QCOMPARE(rec.state(), ShowRecorder::State::Idle);

    const QString take = rec.filePath();
    const BwfInfo main = BwfReader::read(take);
    QVERIFY(main.ok);
    QCOMPARE(main.format.channels, 3);
    const QString base = QFileInfo(take).completeBaseName();
    const QStringList names = { base + " - 01 Kick.wav", base + " - 02 Ch 5.wav", base + " - 03 Vox.wav" };
    const QList<int> devCh = { 2, 5, 1 };
    for (int i = 0; i < 3; ++i) {
        const QString p = m_dir->filePath(names[i]);
        QVERIFY2(QFileInfo::exists(p), qPrintable(p));
        BwfInfo info;
        const auto v = readInts(p, &info);
        QVERIFY(info.ok);
        QVERIFY(!info.rf64);
        QCOMPARE(info.format.channels, 1);
        QCOMPARE(info.frames, main.frames);
        QCOMPARE(info.bext.timeReference, main.bext.timeReference);
        QCOMPARE(info.cues.size(), main.cues.size());
        QCOMPARE(info.cues.last().sample, main.cues.last().sample);
        QVERIFY(info.bext.codingHistory.contains(QStringLiteral("M=mono")));
        const QStringList nm = ixmlNames(info.ixml);
        QCOMPARE(nm.size(), 1);
        QCOMPARE(nm[0], i == 1 ? QStringLiteral("Ch 5") : st.channelNames[i]);
        const qint32 want = devCh[i] * 8388608 / 16;
        for (size_t t = 0; t < v.size(); ++t)
            if (v[t] != want) QFAIL(qPrintable(QStringLiteral("%1 sample %2").arg(names[i]).arg(t)));
    }
    const QJsonObject o = readJson(meta::sidecarPath(take, QStringLiteral("quewirec")));
    QCOMPARE(o.value(QStringLiteral("channelFiles")).toArray().size(), 3);
    QCOMPARE(o.value(QStringLiteral("channelFiles")).toArray()[0].toString(), names[0]);

    // Phase 2 opens the take as before (the extra files are just beside it).
    RecordingSession s;
    QVERIFY(s.open(take));
    QCOMPARE(s.stemCount(), 3);
    QCOMPARE(s.stem(1).name, QStringLiteral("Ch 5"));
    waitPeaks(s);
}

void TestRecordingSession::perChannelFilesRecovered()
{
    // What a crash leaves: the take and its channel files unfinished, the
    // sidecar saying so. Recovery finalizes all of them.
    const QString wav = m_dir->filePath(QStringLiteral("Crash T1.wav"));
    TakeMeta m = takeMeta(wav, 2, 0, false);
    m.markers.resize(1);
    BwfFormat fmt;
    fmt.channels = 2;
    fmt.sampleRate = kRate;
    BwfWriter w;
    QVERIFY(w.open(wav, fmt, meta::bext(m), meta::ixml(m), 16384, meta::infoChunk(m), nullptr));
    std::vector<BwfWriter *> cw;
    BwfWriter c0, c1;
    cw = { &c0, &c1 };
    BwfFormat mono = fmt;
    mono.channels = 1;
    for (int i = 0; i < 2; ++i) {
        const QString p = meta::channelFilePath(wav, i, m.channelNames[i]);
        const TakeMeta cm = meta::channelFileMeta(m, i, p);
        QVERIFY(cw[size_t(i)]->open(p, mono, meta::bext(cm), meta::ixml(cm), 16384, meta::infoChunk(cm), nullptr));
        m.channelFiles << QFileInfo(p).fileName();
    }
    std::vector<float> buf(2 * 4800), mbuf(4800);
    for (int t = 0; t < 4800; ++t) buf[size_t(2 * t)] = buf[size_t(2 * t + 1)] = 0.25f;
    std::fill(mbuf.begin(), mbuf.end(), 0.25f);
    QVERIFY(w.writeFrames(buf.data(), 4800));
    QVERIFY(w.patchSizes());
    for (auto *x : cw) {
        QVERIFY(x->writeFrames(mbuf.data(), 4800));
        QVERIFY(x->patchSizes());
    }
    meta::writeJson(m, nullptr);       // finalized: false
    w.abandon();
    for (auto *x : cw) x->abandon();
    QVERIFY(BwfReader::read(meta::channelFilePath(wav, 0, m.channelNames[0])).cues.isEmpty());

    const QStringList repaired = ShowRecorder::recoverUnfinished(m_dir->path());
    QVERIFY(repaired.contains(wav));
    for (int i = 0; i < 2; ++i) {
        const BwfInfo info = BwfReader::read(meta::channelFilePath(wav, i, m.channelNames[i]));
        QVERIFY(info.ok);
        QCOMPARE(info.frames, qint64(4800));
        QCOMPARE(info.cues.size(), 1);
        QCOMPARE(ixmlNames(info.ixml), QStringList{ m.channelNames[i] });
    }
}

QTEST_GUILESS_MAIN(TestRecordingSession)
#include "test_recording_session.moc"
