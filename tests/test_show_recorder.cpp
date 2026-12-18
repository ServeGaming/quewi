// The Show Recorder engine end to end, recording from a fake capture source
// (generated audio, optionally with LTC on one channel): start, markers, stop,
// the file it leaves, timecode (incl. fallback), dropouts, device gaps, low
// disk, whyNot, take numbering, settings, monitoring.

#include "record/BwfFile.h"
#include "record/CaptureSource.h"
#include "record/Ltc.h"
#include "record/RecordingMeta.h"
#include "record/ShowRecorder.h"

#include <QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include <atomic>
#include <memory>
#include <mutex>

using namespace quewi::record;

namespace {

constexpr qint64 kGB = 1024LL * 1024 * 1024;

// Fake desk: 8 channels; channel c (1-based) carries the constant c/16, except
// channel 8, which carries LTC when ltcStart >= 0.
struct FakeDesk {
    std::atomic<qint64> freeBytes{ 100 * kGB };
    qint64 ltcStart = -1;
    Timecode::Rate ltcRate = Timecode::Rate::Fps25;
    FakeCaptureSource *last = nullptr;

    void install()
    {
        testing::resetHooks();
        auto &h = testing::hooks();
        h.useDevices = true;
        InputDevice d;
        d.id = "fake-desk";
        d.name = QStringLiteral("Fake Desk");
        d.maxChannels = 8;
        d.sampleRates = { 48000 };
        d.isDefault = true;
        h.devices = { d };
        h.freeBytes = [this](const QString &) { return freeBytes.load(); };
        h.tcGraceMs = 400;
        h.sizePatchMs = 200;
        h.sourceFactory = [this]() -> std::unique_ptr<CaptureSource> {
            auto enc = std::make_shared<LtcEncoder>(48000, ltcRate, 0.5f);
            const bool withLtc = ltcStart >= 0;
            if (withLtc) enc->setFrame(ltcStart);
            auto src = std::make_unique<FakeCaptureSource>(
                8,
                [enc, withLtc](float *out, qint64, qint64 frames, int ch) {
                    for (qint64 f = 0; f < frames; ++f)
                        for (int c = 0; c < ch; ++c) out[f * ch + c] = float(c + 1) / 16.f;
                    if (withLtc) enc->generate(out + 7, frames, ch);
                },
                480, true);
            last = src.get();
            return src;
        };
    }
};

RecorderSettings baseSettings(const QString &folder)
{
    RecorderSettings s;
    s.deviceId = "fake-desk";
    s.sampleRate = 48000;
    s.channels = { 2, 5, 1 };
    s.channelNames = { QStringLiteral("Kick"), QString(), QStringLiteral("Vox") };
    s.folder = folder;
    s.info.show = QStringLiteral("Wicked");
    s.info.performance = QStringLiteral("Fri eve");
    s.info.venue = QStringLiteral("Apollo");
    return s;
}

QJsonObject readJson(const QString &wav)
{
    QFile f(meta::sidecarPath(wav, QStringLiteral("quewirec")));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object();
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

} // namespace

class TestShowRecorder : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void init();
    void cleanup();

    void whyNotMessages();
    void takeNumbering();
    void recordEndToEnd();
    void float32Take();
    void ltcTimecode();
    void ltcMissingFallsBack();
    void mtcMissingFallsBack();
    void freeRun();
    void dropoutFillsSilence();
    void deviceGap();
    void lowDiskWarnsThenStops();
    void markersIgnoredWhenIdle();
    void recoverSkipsLiveTake();
    void monitoringLevels();
    void settingsRoundTrip();

private:
    FakeDesk m_desk;
    std::unique_ptr<QTemporaryDir> m_dir;
};

void TestShowRecorder::initTestCase()
{
    qRegisterMetaType<quewi::record::Marker>();
    qRegisterMetaType<quewi::record::ShowRecorder::State>();
}

void TestShowRecorder::init()
{
    m_desk.freeBytes = 100 * kGB;
    m_desk.ltcStart = -1;
    m_desk.ltcRate = Timecode::Rate::Fps25;
    m_desk.last = nullptr;
    m_desk.install();
    m_dir = std::make_unique<QTemporaryDir>();
}

void TestShowRecorder::cleanup()
{
    testing::resetHooks();
    m_dir.reset();
}

void TestShowRecorder::whyNotMessages()
{
    ShowRecorder rec;
    RecorderSettings s = baseSettings(m_dir->path());
    QCOMPARE(rec.whyNot(s), QString());

    RecorderSettings e = s;
    e.folder.clear();
    QVERIFY(rec.whyNot(e).contains(QStringLiteral("Choose a folder")));
    e.folder = m_dir->filePath(QStringLiteral("SSD unplugged"));
    QVERIFY(rec.whyNot(e).contains(QStringLiteral("isn't there — is the drive plugged in?")));
    QVERIFY(rec.whyNot(e).contains(QStringLiteral("SSD unplugged")));

    e = s;
    e.deviceId = "gone";
    QCOMPARE(rec.whyNot(e), QStringLiteral("The chosen input device isn't connected."));
    e = s;
    e.channels = { 1, 9 };
    QVERIFY(rec.whyNot(e).contains(QStringLiteral("Channel 9 is out of range")));
    QVERIFY(rec.whyNot(e).contains(QStringLiteral("8 channels")));
    e = s;
    e.tcSource = TimecodeSource::Ltc;
    e.ltcChannel = 12;
    QVERIFY(rec.whyNot(e).contains(QStringLiteral("LTC channel (12) is out of range")));
    e.ltcChannel = 8;           // not one of the recorded ones — fine
    QCOMPARE(rec.whyNot(e), QString());
    e = s;
    e.tcSource = TimecodeSource::Mtc;
    QVERIFY(rec.whyNot(e).contains(QStringLiteral("MIDI input")));
    e = s;
    e.tcSource = TimecodeSource::FreeRun;
    e.freeRunStart = QStringLiteral("25:00:00:00");
    QVERIFY(rec.whyNot(e).contains(QStringLiteral("isn't a valid start timecode")));
    e = s;
    e.sampleRate = 96000;
    QVERIFY(rec.whyNot(e).contains(QStringLiteral("doesn't run at 96000 Hz")));

    // Disk: a minute of 3 × 24-bit × 48k is ~26 MB beyond the 1 GB reserve.
    QCOMPARE(ShowRecorder::bytesPerSecond(s), qint64(48000 * 3 * 3));
    m_desk.freeBytes = kGB + 1024 * 1024;
    QVERIFY(rec.whyNot(s).contains(QStringLiteral("not enough for a minute")));
    m_desk.freeBytes = kGB + 48000 * 9 * 600;
    QCOMPARE(rec.whyNot(s), QString());
    QVERIFY(std::fabs(ShowRecorder::secondsLeft(s) - 600.0) < 0.01);
    s.channels.clear();         // all 8
    QCOMPARE(ShowRecorder::bytesPerSecond(s), qint64(48000 * 8 * 3));

    // No device at all.
    testing::hooks().devices.clear();
    QVERIFY(rec.whyNot(baseSettings(m_dir->path())).contains(QStringLiteral("No audio input found")));
    QVERIFY(!rec.start(baseSettings(m_dir->path())));
    QCOMPARE(rec.state(), ShowRecorder::State::Failed);
    QVERIFY(rec.lastError().contains(QStringLiteral("No audio input found")));
}

void TestShowRecorder::takeNumbering()
{
    RecorderSettings s = baseSettings(m_dir->path());
    const QDateTime when(QDate(2026, 12, 18), QTime(19, 30));
    const QString t1 = ShowRecorder::nextFilePath(s, when);
    QCOMPARE(QFileInfo(t1).fileName(), QStringLiteral("Wicked 2026-12-18 Fri eve T1.wav"));
    QVERIFY(QFile(t1).open(QIODevice::WriteOnly));
    QCOMPARE(QFileInfo(ShowRecorder::nextFilePath(s, when)).fileName(), QStringLiteral("Wicked 2026-12-18 Fri eve T2.wav"));
    QVERIFY(QFile(m_dir->filePath(QStringLiteral("Wicked 2026-12-18 Fri eve T2.quewirec"))).open(QIODevice::WriteOnly));
    QCOMPARE(QFileInfo(ShowRecorder::nextFilePath(s, when)).fileName(), QStringLiteral("Wicked 2026-12-18 Fri eve T3.wav"));

    s.info.show = QStringLiteral("A/B: \"C\"?*");
    s.info.performance.clear();
    QCOMPARE(QFileInfo(ShowRecorder::nextFilePath(s, when)).fileName(), QStringLiteral("A-B- -C--- 2026-12-18 T1.wav"));
    s.info.show.clear();
    QCOMPARE(QFileInfo(ShowRecorder::nextFilePath(s, when)).fileName(), QStringLiteral("Recording 2026-12-18 T1.wav"));
}

void TestShowRecorder::recordEndToEnd()
{
    ShowRecorder rec;
    QSignalSpy states(&rec, &ShowRecorder::stateChanged);
    QSignalSpy added(&rec, &ShowRecorder::markerAdded);
    QSignalSpy stopped(&rec, &ShowRecorder::stopped);
    const RecorderSettings s = baseSettings(m_dir->path());

    QVERIFY2(rec.start(s), qPrintable(rec.lastError()));
    QCOMPARE(rec.state(), ShowRecorder::State::Recording);
    QVERIFY(rec.isRecording());
    QVERIFY(rec.filePath().endsWith(QStringLiteral("Wicked ") + QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd")) + QStringLiteral(" Fri eve T1.wav")));
    QVERIFY(QFile::exists(rec.filePath()));
    QVERIFY(!readJson(rec.filePath()).value("finalized").toBool());

    QTest::qWait(400);
    const QVector<float> lv = rec.levels();
    QCOMPARE(lv.size(), 3);
    QCOMPARE(lv[0], 2.f / 16.f);
    QCOMPARE(lv[1], 5.f / 16.f);
    QCOMPARE(lv[2], 1.f / 16.f);
    QVERIFY(!rec.currentTimecode().isEmpty());
    QVERIFY(rec.timecodeLocked());

    Marker go;
    go.kind = QStringLiteral("go");
    go.cueNumber = QStringLiteral("23");
    go.cueName = QStringLiteral("Defying Gravity");
    go.cueList = QStringLiteral("Main");
    go.who = QStringLiteral("Guest Mac");
    rec.addMarker(go);
    QTest::qWait(250);
    rec.addMarker(QStringLiteral("manual"), QStringLiteral("Mic 4 crackle"));
    rec.addMarker(QStringLiteral("panic"), QString());
    QCOMPARE(added.size(), 3);
    QCOMPARE(rec.markers().size(), 3);
    QCOMPARE(rec.markers()[0].name, QStringLiteral("Q 23 · Defying Gravity"));
    QCOMPARE(rec.markers()[2].name, QStringLiteral("Panic"));
    QVERIFY(rec.markers()[1].sample > rec.markers()[0].sample + 48000 / 10);
    QTest::qWait(300);
    QVERIFY(rec.elapsedSeconds() > 0.8);
    QVERIFY(rec.bytesWritten() > 0);

    const QString path = rec.filePath();
    rec.stop();
    QCOMPARE(rec.state(), ShowRecorder::State::Idle);
    QCOMPARE(stopped.size(), 1);
    QCOMPARE(stopped[0][0].toString(), path);
    QCOMPARE(stopped[0][1].toString(), QString());
    QCOMPARE(rec.currentTimecode(), QString());
    QVERIFY(states.size() >= 3);    // Recording, Stopping, Idle

    const BwfInfo r = BwfReader::read(path);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.format.channels, 3);
    QCOMPARE(r.format.sampleRate, 48000);
    QCOMPARE(r.format.bitsPerSample(), 24);
    QVERIFY(r.frames > 48000 * 8 / 10);
    QVERIFY(r.frames < 48000 * 3);
    QCOMPARE(rec.bytesWritten(), r.frames * 9);
    QVERIFY(std::fabs(rec.elapsedSeconds() - double(r.frames) / 48000) < 1e-9);
    std::vector<float> data;
    QVERIFY(BwfReader::readFrames(path, r, 0, r.frames, &data));
    for (qint64 f = 0; f < r.frames; f += 997) {
        QCOMPARE(data[size_t(f * 3)], 2.f / 16.f);
        QCOMPARE(data[size_t(f * 3 + 1)], 5.f / 16.f);
        QCOMPARE(data[size_t(f * 3 + 2)], 1.f / 16.f);
    }
    QCOMPARE(ixmlNames(r.ixml), (QStringList{ "Kick", "Ch 5", "Vox" }));
    QVERIFY(r.ixml.contains("<CHANNEL_INDEX>5</CHANNEL_INDEX>"));
    QCOMPARE(r.cues.size(), 3);
    QCOMPARE(r.cues[0].label, QStringLiteral("Q 23 · Defying Gravity"));
    QVERIFY(r.cues[0].note.contains(QStringLiteral("Main · Guest Mac")));
    QCOMPARE(r.cues[1].label, QStringLiteral("Mic 4 crackle"));
    QVERIFY(qint64(r.cues[2].sample) <= r.frames);
    // Time of day: the TimeReference is today's clock at the start.
    const double startSecs = double(r.bext.timeReference) / 48000.0;
    const double nowSecs = QTime::currentTime().msecsSinceStartOfDay() / 1000.0;
    QVERIFY2(nowSecs - startSecs > 0.5 && nowSecs - startSecs < 10.0, qPrintable(QString::number(nowSecs - startSecs)));
    QVERIFY(r.bext.codingHistory.startsWith(QStringLiteral("A=PCM,F=48000,W=24,M=multi,T=quewi ")));
    QVERIFY(r.bext.codingHistory.contains(QStringLiteral("Fake Desk")));

    const QJsonObject o = readJson(path);
    QVERIFY(o.value("finalized").toBool());
    QCOMPARE(o.value("endReason").toString(), QStringLiteral("Stopped"));
    QCOMPARE(o.value("markers").toArray().size(), 3);
    QCOMPARE(o.value("audio").toObject().value("device").toString(), QStringLiteral("Fake Desk"));
    QCOMPARE(o.value("timecode").toObject().value("used").toString(), QStringLiteral("timeOfDay"));
    QVERIFY(QFile::exists(meta::sidecarPath(path, QStringLiteral("csv"))));
    QVERIFY(QFile::exists(meta::sidecarPath(path, QStringLiteral("txt"))));
    QCOMPARE(rec.dropouts(), 0);

    // Second take → T2.
    QVERIFY(rec.start(s));
    QVERIFY(rec.filePath().endsWith(QStringLiteral(" T2.wav")));
    QTest::qWait(150);
    rec.stop();
    QVERIFY(BwfReader::read(rec.filePath()).ok);
}

void TestShowRecorder::float32Take()
{
    ShowRecorder rec;
    RecorderSettings s = baseSettings(m_dir->path());
    s.format = SampleFormat::Float32;
    s.channels.clear();         // every channel
    s.channelNames.clear();
    QVERIFY2(rec.start(s), qPrintable(rec.lastError()));
    QTest::qWait(300);
    rec.stop();
    const BwfInfo r = BwfReader::read(rec.filePath());
    QVERIFY(r.ok);
    QCOMPARE(r.format.channels, 8);
    QVERIFY(r.format.isFloat);
    std::vector<float> data;
    QVERIFY(BwfReader::readFrames(rec.filePath(), r, 100, 1, &data));
    for (int c = 0; c < 8; ++c) QCOMPARE(data[size_t(c)], float(c + 1) / 16.f);
    QCOMPARE(ixmlNames(r.ixml).last(), QStringLiteral("Ch 8"));
}

void TestShowRecorder::ltcTimecode()
{
    qint64 start = 0;
    QVERIFY(Timecode::parse(QStringLiteral("10:00:00:00"), Timecode::Rate::Fps25, &start));
    m_desk.ltcStart = start;
    m_desk.ltcRate = Timecode::Rate::Fps25;

    ShowRecorder rec;
    RecorderSettings s = baseSettings(m_dir->path());
    s.tcSource = TimecodeSource::Ltc;
    s.tcRate = Timecode::Rate::Fps25;
    s.ltcChannel = 8;           // decoded even though it isn't recorded
    QVERIFY2(rec.start(s), qPrintable(rec.lastError()));
    QTest::qWait(700);
    QVERIFY(rec.timecodeLocked());
    QVERIFY(rec.currentTimecode().startsWith(QStringLiteral("10:00:00:")));
    rec.addMarker(QStringLiteral("manual"), QStringLiteral("here"));
    const Marker m = rec.markers().last();
    // The marker's timecode follows LTC: 10:00:00:00 + its position.
    QCOMPARE(m.timecode, Timecode::at(start, m.sample, 48000, Timecode::Rate::Fps25));
    rec.stop();

    const BwfInfo r = BwfReader::read(rec.filePath());
    QVERIFY(r.ok);
    // The first sample was LTC frame 10:00:00:00 starting at device sample 0.
    const qint64 want = qint64(Timecode::samplesSinceMidnight(start, Timecode::Rate::Fps25, 48000));
    QVERIFY2(std::llabs(qint64(r.bext.timeReference) - want) <= 2,
             qPrintable(QStringLiteral("%1 vs %2").arg(r.bext.timeReference).arg(want)));
    const QJsonObject o = readJson(rec.filePath());
    QCOMPARE(o.value("timecode").toObject().value("used").toString(), QStringLiteral("ltc"));
    QCOMPARE(o.value("timecode").toObject().value("start").toString(), QStringLiteral("10:00:00:00"));
    for (const auto &mk : rec.markers()) QVERIFY(mk.kind != QLatin1String("tc"));
    QCOMPARE(r.format.channels, 3);
}

void TestShowRecorder::ltcMissingFallsBack()
{
    ShowRecorder rec;
    RecorderSettings s = baseSettings(m_dir->path());
    s.tcSource = TimecodeSource::Ltc;
    s.ltcChannel = 7;           // a steady level, no LTC
    QVERIFY(rec.start(s));
    QTest::qWait(800);
    QVERIFY(!rec.timecodeLocked());
    rec.stop();
    bool sawTc = false;
    for (const auto &m : rec.markers())
        if (m.kind == QLatin1String("tc")) { sawTc = true; QCOMPARE(m.sample, qint64(0)); }
    QVERIFY(sawTc);
    const QJsonObject tc = readJson(rec.filePath()).value("timecode").toObject();
    QCOMPARE(tc.value("source").toString(), QStringLiteral("ltc"));
    QCOMPARE(tc.value("used").toString(), QStringLiteral("timeOfDay"));
    QVERIFY(tc.value("note").toString().contains(QStringLiteral("No LTC")));
}

void TestShowRecorder::mtcMissingFallsBack()
{
    ShowRecorder rec;
    RecorderSettings s = baseSettings(m_dir->path());
    s.tcSource = TimecodeSource::Mtc;
    s.mtcPort = QStringLiteral("No Such MIDI Port 12345");
    QVERIFY(rec.start(s));
    QTest::qWait(700);
    rec.stop();
    const QJsonObject tc = readJson(rec.filePath()).value("timecode").toObject();
    QCOMPARE(tc.value("used").toString(), QStringLiteral("timeOfDay"));
    QVERIFY(tc.value("note").toString().contains(QStringLiteral("No MTC")));
}

void TestShowRecorder::freeRun()
{
    ShowRecorder rec;
    RecorderSettings s = baseSettings(m_dir->path());
    s.tcSource = TimecodeSource::FreeRun;
    s.tcRate = Timecode::Rate::Fps29_97DF;
    s.freeRunStart = QStringLiteral("01:00:00;00");
    QVERIFY(rec.start(s));
    QTest::qWait(200);
    rec.stop();
    const BwfInfo r = BwfReader::read(rec.filePath());
    // 01:00:00;00 in DF is frame 107892 = 3599.9964 s.
    QCOMPARE(r.bext.timeReference, Timecode::samplesSinceMidnight(107892, Timecode::Rate::Fps29_97DF, 48000));
    QVERIFY(r.ixml.contains("<TIMECODE_FLAG>DF</TIMECODE_FLAG>"));
    QCOMPARE(readJson(rec.filePath()).value("timecode").toObject().value("start").toString(), QStringLiteral("01:00:00;00"));
}

void TestShowRecorder::dropoutFillsSilence()
{
    // A tiny ring and a drive that stalls for a while: the ring overflows,
    // the lost stretch becomes silence (the file keeps time) and is marked.
    testing::hooks().ringFrames = 2048;
    ShowRecorder rec;
    QSignalSpy drops(&rec, &ShowRecorder::dropout);
    QVERIFY(rec.start(baseSettings(m_dir->path())));
    QElapsedTimer clock;
    clock.start();
    QTest::qWait(150);
    // The drive stalls, then recovers; the dropout is reported once writing
    // has caught up (the lost stretch filled with silence). Slow CI runners
    // get more time and another stall if the first didn't overflow the ring.
    for (int i = 0; i < 3 && drops.isEmpty(); ++i) {
        testing::writerStallMs() = 150;
        QTest::qWait(600);
        testing::writerStallMs() = 0;
        QTest::qWaitFor([&] { return !drops.isEmpty(); }, 5000);
    }
    QTRY_VERIFY_WITH_TIMEOUT(drops.size() >= 1, 3000);
    QTest::qWait(300);
    rec.stop();
    const double wall = clock.elapsed() / 1000.0;
    QVERIFY(rec.dropouts() >= 1);
    bool marked = false;
    for (const auto &m : rec.markers()) marked |= m.kind == QLatin1String("dropout");
    QVERIFY(marked);
    const QJsonObject o = readJson(rec.filePath());
    QVERIFY(!o.value("dropouts").toArray().isEmpty());
    QCOMPARE(o.value("dropouts").toArray()[0].toObject().value("kind").toString(), QStringLiteral("overflow"));
    const BwfInfo r = BwfReader::read(rec.filePath());
    QVERIFY(r.ok);
    // Length still tracks the wall clock (silence where audio was lost).
    QVERIFY2(double(r.frames) / 48000 > wall - 0.4, qPrintable(QStringLiteral("%1 s file, %2 s wall").arg(double(r.frames) / 48000).arg(wall)));
    // And the silence is really there.
    const auto d0 = o.value("dropouts").toArray()[0].toObject();
    std::vector<float> data;
    QVERIFY(BwfReader::readFrames(rec.filePath(), r, qint64(d0.value("sample").toDouble()) + 1, 1, &data));
    QCOMPARE(data[0], 0.f);
}

void TestShowRecorder::deviceGap()
{
    ShowRecorder rec;
    QSignalSpy drops(&rec, &ShowRecorder::dropout);
    QVERIFY(rec.start(baseSettings(m_dir->path())));
    QTest::qWait(1200);
    QVERIFY(m_desk.last);
    m_desk.last->stallOnce(700);
    QTRY_VERIFY_WITH_TIMEOUT(drops.size() >= 1, 4000);
    rec.stop();
    bool gap = false;
    for (const auto &m : rec.markers()) gap |= m.name.startsWith(QStringLiteral("Input gap"));
    QVERIFY(gap);
    QCOMPARE(readJson(rec.filePath()).value("dropouts").toArray()[0].toObject().value("kind").toString(), QStringLiteral("gap"));
}

void TestShowRecorder::lowDiskWarnsThenStops()
{
    ShowRecorder rec;
    QSignalSpy low(&rec, &ShowRecorder::diskLow);
    QSignalSpy stopped(&rec, &ShowRecorder::stopped);
    const RecorderSettings s = baseSettings(m_dir->path());
    QVERIFY(rec.start(s));
    QTest::qWait(200);
    m_desk.freeBytes = kGB + ShowRecorder::bytesPerSecond(s) * 600;   // 10 min left
    QTRY_COMPARE_WITH_TIMEOUT(low.size(), 1, 3000);
    QVERIFY(std::fabs(low[0][0].toDouble() - 600.0) < 1.0);
    QTest::qWait(1200);
    QCOMPARE(low.size(), 1);    // once per take
    m_desk.freeBytes = kGB - 1;
    QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 3000);
    QVERIFY(stopped[0][1].toString().contains(QStringLiteral("1 GB")));
    QCOMPARE(rec.state(), ShowRecorder::State::Idle);
    QVERIFY(readJson(rec.filePath()).value("finalized").toBool());
    QVERIFY(BwfReader::read(rec.filePath()).ok);
}

void TestShowRecorder::markersIgnoredWhenIdle()
{
    ShowRecorder rec;
    QSignalSpy added(&rec, &ShowRecorder::markerAdded);
    rec.addMarker(QStringLiteral("manual"), QStringLiteral("nope"));
    QCOMPARE(added.size(), 0);
    QVERIFY(rec.markers().isEmpty());
    QCOMPARE(rec.currentTimecode(), QString());
    QCOMPARE(rec.filePath(), QString());
}

void TestShowRecorder::recoverSkipsLiveTake()
{
    ShowRecorder rec;
    QVERIFY(rec.start(baseSettings(m_dir->path())));
    QTest::qWait(300);
    QVERIFY(ShowRecorder::recoverUnfinished(m_dir->path()).isEmpty());
    QTest::qWait(100);
    rec.stop();
    const BwfInfo r = BwfReader::read(rec.filePath());
    QVERIFY(r.ok);
    QVERIFY(r.frames > 48000 / 4);
    QVERIFY(!readJson(rec.filePath()).value("recovered").toBool());
}

void TestShowRecorder::monitoringLevels()
{
    ShowRecorder rec;
    RecorderSettings s = baseSettings(m_dir->path());
    s.channels = { 4, 8 };
    QVERIFY(rec.startMonitoring(s));
    QVERIFY(rec.isMonitoring());
    QTest::qWait(150);
    const auto lv = rec.levels();
    QCOMPARE(lv.size(), 2);
    QCOMPARE(lv[0], 4.f / 16.f);
    QCOMPARE(lv[1], 8.f / 16.f);
    QCOMPARE(rec.currentTimecode().size(), 11);   // time of day while monitoring
    // Recording takes over the device, and monitoring resumes after.
    QVERIFY(rec.start(baseSettings(m_dir->path())));
    QVERIFY(!rec.isMonitoring());
    QTest::qWait(150);
    QCOMPARE(rec.levels().size(), 3);
    rec.stop();
    QVERIFY(rec.isMonitoring());
    QTest::qWait(100);
    QCOMPARE(rec.levels().size(), 2);
    rec.stopMonitoring();
    QVERIFY(!rec.isMonitoring());
}

void TestShowRecorder::settingsRoundTrip()
{
    testing::hooks().settingsFile = m_dir->filePath(QStringLiteral("settings.ini"));
    RecorderSettings s = baseSettings(QStringLiteral("/Volumes/Show SSD/Recordings"));
    s.format = SampleFormat::Float32;
    s.sampleRate = 96000;
    s.tcSource = TimecodeSource::Ltc;
    s.tcRate = Timecode::Rate::Fps29_97DF;
    s.ltcChannel = 32;
    s.mtcPort = QStringLiteral("IAC Bus 1");
    s.freeRunStart = QStringLiteral("02:00:00;00");
    s.info.engineer = QStringLiteral("Sam");
    s.info.console = QStringLiteral("SQ-7");
    s.info.notes = QStringLiteral("line 1\nline 2");
    ShowRecorder::saveSettings(s);

    const RecorderSettings b = ShowRecorder::loadSettings();
    QCOMPARE(b.deviceId, s.deviceId);
    QCOMPARE(b.sampleRate, 96000);
    QCOMPARE(b.channels, s.channels);
    QCOMPARE(b.channelNames, s.channelNames);
    QCOMPARE(b.format, SampleFormat::Float32);
    QCOMPARE(b.folder, s.folder);
    QCOMPARE(b.tcSource, TimecodeSource::Ltc);
    QCOMPARE(b.tcRate, Timecode::Rate::Fps29_97DF);
    QCOMPARE(b.ltcChannel, 32);
    QCOMPARE(b.mtcPort, s.mtcPort);
    QCOMPARE(b.freeRunStart, s.freeRunStart);
    QCOMPARE(b.info.show, s.info.show);
    QCOMPARE(b.info.venue, s.info.venue);
    QCOMPARE(b.info.performance, s.info.performance);
    QCOMPARE(b.info.engineer, s.info.engineer);
    QCOMPARE(b.info.console, s.info.console);
    QCOMPARE(b.info.notes, s.info.notes);

    // Names are remembered per device channel: choosing other channels later
    // brings back the names those channels had.
    RecorderSettings c = s;
    c.channels = { 1, 3 };
    c.channelNames = { QStringLiteral("Vox (renamed)"), QStringLiteral("Bass") };
    ShowRecorder::saveSettings(c);
    RecorderSettings d2 = ShowRecorder::loadSettings();
    QCOMPARE(d2.channels, (QVector<int>{ 1, 3 }));
    QCOMPARE(d2.channelNames, (QStringList{ "Vox (renamed)", "Bass" }));
    // Pick 2, 5, 1 again: Kick and Ch 5's blank are still there; 1 got renamed.
    RecorderSettings e = d2;
    e.channels = { 2, 5, 1 };
    e.channelNames.clear();
    ShowRecorder::saveSettings(e);
    const RecorderSettings f = ShowRecorder::loadSettings();
    QCOMPARE(f.channelNames, (QStringList{ "Kick", "", "Vox (renamed)" }));
}

QTEST_GUILESS_MAIN(TestShowRecorder)
#include "test_show_recorder.moc"
