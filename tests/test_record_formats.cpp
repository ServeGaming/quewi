// Show Recorder file formats: the BWF/RF64 writer against its reader — every
// chunk and field, sample exactness, RF64, iXML, markers, crash recovery and
// the sidecars.

#include "record/BwfFile.h"
#include "record/RecordingMeta.h"
#include "record/ShowRecorder.h"

#include <QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

using namespace quewi::record;

namespace {

TakeMeta makeMeta(const QString &path, int channels, SampleFormat fmt)
{
    TakeMeta t;
    t.wavPath = path;
    t.take = 3;
    t.deviceId = "dev-1";
    t.deviceName = QStringLiteral("Yamaha DM7");
    t.sampleRate = 48000;
    t.format = fmt;
    for (int i = 0; i < channels; ++i) {
        t.channels << i + 3;
        t.channelNames << QStringLiteral("Track %1").arg(i + 1);
    }
    if (channels > 0) t.channelNames[0] = QStringLiteral("Kick & Snare <Mix>");
    t.info.show = QStringLiteral("Wicked");
    t.info.venue = QStringLiteral("Apollo Victoria");
    t.info.performance = QStringLiteral("Fri eve, perf 12");
    t.info.engineer = QStringLiteral("Sam");
    t.info.console = QStringLiteral("Yamaha DM7");
    t.info.notes = QStringLiteral("Understudy on as Elphaba");
    t.tcChosen = t.tcUsed = TimecodeSource::Ltc;
    t.tcRate = Timecode::Rate::Fps29_97DF;
    t.ltcChannel = 16;
    qint64 f = 0;
    Timecode::parse(QStringLiteral("19:30:00;00"), t.tcRate, &f);
    t.timeReference = Timecode::samplesSinceMidnight(f, t.tcRate, 48000);
    t.startLocal = QDateTime(QDate(2026, 12, 18), QTime(19, 30, 1));
    t.startUtc = t.startLocal.toUTC();
    t.quewiVersion = QStringLiteral("1.3.5");
    t.fileUid = meta::makeUid();
    t.familyUid = meta::makeUid();
    t.originatorReference = (QStringLiteral("QW") + meta::makeUid()).left(32);
    t.umid = meta::makeUmid();
    t.codingHistory = QStringLiteral("A=PCM,F=48000,W=24,M=multi,T=quewi 1.3.5;Yamaha DM7\r\n");
    Marker go;
    go.kind = QStringLiteral("go");
    go.cueNumber = QStringLiteral("23");
    go.cueName = QStringLiteral("Defying Gravity");
    go.cueList = QStringLiteral("Main");
    go.who = QStringLiteral("SM desk");
    go.sample = 1000;
    go.seconds = 1000.0 / 48000;
    go.timecode = meta::timecodeAt(t, go.sample);
    Marker man;
    man.kind = QStringLiteral("manual");
    man.name = QStringLiteral("Mic 4 crackle, \"bad\"");
    man.sample = 4321;
    man.seconds = 4321.0 / 48000;
    man.timecode = meta::timecodeAt(t, man.sample);
    t.markers = { go, man };
    return t;
}

QMap<QString, QString> ixmlLeaves(const QByteArray &x, QStringList *trackNames, bool *ok)
{
    QMap<QString, QString> out;
    QXmlStreamReader r(x);
    QStringList path;
    while (!r.atEnd()) {
        r.readNext();
        if (r.isStartElement()) {
            path << r.name().toString();
        } else if (r.isEndElement()) {
            path.removeLast();
        } else if (r.isCharacters() && !r.isWhitespace()) {
            const QString key = path.join(QLatin1Char('/'));
            if (key == QLatin1String("BWFXML/TRACK_LIST/TRACK/NAME") && trackNames) *trackNames << r.text().toString();
            out[key] = r.text().toString();
        }
    }
    *ok = !r.hasError();
    return out;
}

} // namespace

class TestRecordFormats : public QObject {
    Q_OBJECT
private slots:
    void roundTripEveryChunk();
    void pcm24Exact();
    void float32Exact();
    void oddChannelsPad();
    void rf64OnFinalize();
    void rf64WhileRecording();
    void ixmlOutgrowsItsSlot();
    void crashRecovery();
    void recoveryAfterTrailingChunks();
    void sidecars();
    void jsonRoundTrip();
};

void TestRecordFormats::roundTripEveryChunk()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("take.wav"));
    TakeMeta t = makeMeta(path, 4, SampleFormat::Pcm24);
    BwfFormat fmt{ 4, 48000, false };
    BwfWriter w;
    QString err;
    QVERIFY2(w.open(path, fmt, meta::bext(t), meta::ixml(t), 64 * 1024, meta::infoChunk(t), &err), qPrintable(err));
    std::vector<float> buf(size_t(4) * 10000, 0.25f);
    QVERIFY(w.writeFrames(buf.data(), 10000));
    t.frames = w.framesWritten();
    QVERIFY(w.finalize(meta::cuePoints(t), meta::ixml(t)));
    QVERIFY(!QFile::exists(path + QStringLiteral(".tmp")));
    // Never overwrites.
    BwfWriter w2;
    QVERIFY(!w2.open(path, fmt, meta::bext(t), meta::ixml(t), 1024, {}, &err));

    const BwfInfo r = BwfReader::read(path);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.chunks, (QStringList{ "JUNK", "fmt ", "bext", "iXML", "LIST", "JUNK", "data", "cue ", "LIST" }));
    QVERIFY(!r.rf64);
    QCOMPARE(qint64(r.riffSize32), r.fileSize - 8);
    QCOMPARE(r.formatTag, quint16(0xFFFE));
    QCOMPARE(r.subFormat, quint16(1));
    QCOMPARE(r.channelMask, quint32(0));
    QCOMPARE(r.format.channels, 4);
    QCOMPARE(r.format.sampleRate, 48000);
    QCOMPARE(r.format.bitsPerSample(), 24);
    QCOMPARE(r.frames, qint64(10000));
    QCOMPARE(r.dataOffset % 4096, qint64(0));

    // bext
    QVERIFY(r.hasBext);
    QCOMPARE(r.bext.description, QStringLiteral("Wicked · Apollo Victoria · Fri eve, perf 12"));
    QCOMPARE(r.bext.originator, QStringLiteral("quewi"));
    QCOMPARE(r.bext.originatorReference, t.originatorReference);
    QCOMPARE(r.bext.originatorReference.size(), 32);
    QCOMPARE(r.bext.originationDate, QStringLiteral("2026-12-18"));
    QCOMPARE(r.bext.originationTime, QStringLiteral("19:30:01"));
    QCOMPARE(r.bext.timeReference, t.timeReference);
    QCOMPARE(Timecode::format(Timecode::framesFromSamples(r.bext.timeReference, t.tcRate, 48000), t.tcRate),
             QStringLiteral("19:30:00;00"));
    QCOMPARE(r.bext.version, quint16(2));
    QCOMPARE(r.bext.umid.left(4).toHex(), QByteArray("060a2b34"));
    QCOMPARE(r.bext.umid.left(32), t.umid);
    QCOMPARE(int(quint8(r.bext.umid[12])), 0x13);
    QCOMPARE(r.bext.loudnessValue, qint16(0x7FFF));
    QCOMPARE(r.bext.maxShortTermLoudness, qint16(0x7FFF));
    QCOMPARE(r.bext.codingHistory, t.codingHistory);

    // iXML
    QStringList names;
    bool ok = false;
    const auto x = ixmlLeaves(r.ixml, &names, &ok);
    QVERIFY2(ok, r.ixml.constData());
    QCOMPARE(x.value("BWFXML/IXML_VERSION"), QStringLiteral("2.10"));
    QCOMPARE(x.value("BWFXML/PROJECT"), QStringLiteral("Wicked"));
    QCOMPARE(x.value("BWFXML/SCENE"), QStringLiteral("Fri eve, perf 12"));
    QCOMPARE(x.value("BWFXML/TAKE"), QStringLiteral("3"));
    QCOMPARE(x.value("BWFXML/TAPE"), QStringLiteral("261218"));
    QCOMPARE(x.value("BWFXML/CIRCLED"), QStringLiteral("FALSE"));
    QCOMPARE(x.value("BWFXML/FILE_UID"), t.fileUid);
    QCOMPARE(x.value("BWFXML/NOTE"), t.info.notes);
    QCOMPARE(x.value("BWFXML/SPEED/MASTER_SPEED"), QStringLiteral("30000/1001"));
    QCOMPARE(x.value("BWFXML/SPEED/CURRENT_SPEED"), QStringLiteral("30000/1001"));
    QCOMPARE(x.value("BWFXML/SPEED/TIMECODE_RATE"), QStringLiteral("30000/1001"));
    QCOMPARE(x.value("BWFXML/SPEED/TIMECODE_FLAG"), QStringLiteral("DF"));
    QCOMPARE(x.value("BWFXML/SPEED/FILE_SAMPLE_RATE"), QStringLiteral("48000"));
    QCOMPARE(x.value("BWFXML/SPEED/AUDIO_BIT_DEPTH"), QStringLiteral("24"));
    QCOMPARE(x.value("BWFXML/SPEED/DIGITIZER_SAMPLE_RATE"), QStringLiteral("48000"));
    QCOMPARE(x.value("BWFXML/SPEED/TIMESTAMP_SAMPLE_RATE"), QStringLiteral("48000"));
    const quint64 hi = x.value("BWFXML/SPEED/TIMESTAMP_SAMPLES_SINCE_MIDNIGHT_HI").toULongLong();
    const quint64 lo = x.value("BWFXML/SPEED/TIMESTAMP_SAMPLES_SINCE_MIDNIGHT_LO").toULongLong();
    QCOMPARE((hi << 32) | lo, t.timeReference);
    QCOMPARE(x.value("BWFXML/TRACK_LIST/TRACK_COUNT"), QStringLiteral("4"));
    QCOMPARE(names, t.channelNames);
    QCOMPARE(names.first(), QStringLiteral("Kick & Snare <Mix>"));
    QCOMPARE(x.value("BWFXML/HISTORY/ORIGINAL_FILENAME"), QStringLiteral("take.wav"));
    QCOMPARE(x.value("BWFXML/FILE_SET/TOTAL_FILES"), QStringLiteral("1"));
    QCOMPARE(x.value("BWFXML/FILE_SET/FAMILY_UID"), t.familyUid);
    QCOMPARE(x.value("BWFXML/FILE_SET/FILE_SET_INDEX"), QStringLiteral("A"));
    QCOMPARE(x.value("BWFXML/LOCATION/LOCATION_NAME"), QStringLiteral("Apollo Victoria"));
    QVERIFY(x.value("BWFXML/USER").contains(QStringLiteral("Engineer: Sam")));
    QVERIFY(x.value("BWFXML/USER").contains(QStringLiteral("Q 23  Defying Gravity")));
    // Channel index = the device channel; interleave = the file position.
    QVERIFY(r.ixml.contains("<CHANNEL_INDEX>3</CHANNEL_INDEX>"));
    QVERIFY(r.ixml.contains("<INTERLEAVE_INDEX>4</INTERLEAVE_INDEX>"));

    // INFO
    QMap<QByteArray, QString> info;
    for (const auto &e : r.info) info[e.first] = e.second;
    QCOMPARE(info.value("INAM"), QStringLiteral("take"));
    QCOMPARE(info.value("IPRD"), QStringLiteral("Wicked"));
    QCOMPARE(info.value("IART"), QStringLiteral("Sam"));
    QCOMPARE(info.value("IENG"), QStringLiteral("Sam"));
    QCOMPARE(info.value("ICMT"), t.info.notes);
    QCOMPARE(info.value("ICRD"), QStringLiteral("2026-12-18"));
    QCOMPARE(info.value("ISFT"), QStringLiteral("quewi 1.3.5"));

    // Markers
    QCOMPARE(r.cues.size(), 2);
    QCOMPARE(r.cues[0].id, quint32(1));
    QCOMPARE(r.cues[0].sample, quint32(1000));
    QCOMPARE(r.cues[0].label, QStringLiteral("Q 23 · Defying Gravity"));
    QCOMPARE(r.cues[0].note, t.markers[0].timecode + QStringLiteral(" · Main · SM desk"));
    QCOMPARE(r.cues[1].sample, quint32(4321));
    QCOMPARE(r.cues[1].label, t.markers[1].name);
}

void TestRecordFormats::pcm24Exact()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("p.wav"));
    BwfFormat fmt{ 2, 48000, false };
    BwfWriter w;
    QVERIFY(w.open(path, fmt, BextData{}, QByteArray("<BWFXML/>"), 0, {}, nullptr));
    std::vector<qint32> want;
    std::vector<float> in;
    for (qint32 v : { -8388608, -8388607, -1, 0, 1, 2, 4095, 8388606, 8388607, 123456, -654321 }) {
        want.push_back(v);
        in.push_back(float(v) / 8388608.f);
    }
    if (want.size() & 1) { want.push_back(0); in.push_back(0.f); }
    // Clipping beyond full scale, and NaN → silence.
    in.push_back(1.5f);  want.push_back(8388607);
    in.push_back(-2.f);  want.push_back(-8388608);
    in.push_back(std::numeric_limits<float>::quiet_NaN()); want.push_back(0);
    in.push_back(1.0f);  want.push_back(8388607);
    const qint64 frames = qint64(in.size() / 2);
    QVERIFY(w.writeFrames(in.data(), frames));
    QVERIFY(w.finalize({}, {}));
    const BwfInfo r = BwfReader::read(path);
    QVERIFY(r.ok);
    std::vector<qint32> got;
    QVERIFY(BwfReader::readInt24(path, r, 0, frames, &got));
    QCOMPARE(got.size(), want.size());
    for (size_t i = 0; i < want.size(); ++i) QCOMPARE(got[i], want[i]);
    std::vector<float> asFloat;
    QVERIFY(BwfReader::readFrames(path, r, 0, frames, &asFloat));
    QCOMPARE(asFloat[0], -1.0f);
}

void TestRecordFormats::float32Exact()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("f.wav"));
    BwfFormat fmt{ 3, 96000, true };
    BwfWriter w;
    QVERIFY(w.open(path, fmt, BextData{}, QByteArray("<BWFXML/>"), 0, {}, nullptr));
    std::vector<float> in(3 * 777);
    for (size_t i = 0; i < in.size(); ++i) in[i] = std::sin(float(i) * 0.37f) * 1.7f + 1e-7f * float(i);
    QVERIFY(w.writeFrames(in.data(), 777));
    QVERIFY(w.finalize({}, {}));
    const BwfInfo r = BwfReader::read(path);
    QVERIFY(r.ok);
    QCOMPARE(r.subFormat, quint16(3));
    QCOMPARE(r.format.bitsPerSample(), 32);
    QCOMPARE(r.format.sampleRate, 96000);
    std::vector<float> out;
    QVERIFY(BwfReader::readFrames(path, r, 0, 777, &out));
    QCOMPARE(out.size(), in.size());
    QVERIFY(std::memcmp(out.data(), in.data(), in.size() * sizeof(float)) == 0);
}

void TestRecordFormats::oddChannelsPad()
{
    // 3 × 24-bit × odd frames = an odd data size: a pad byte, then the cue chunk.
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("o.wav"));
    BwfWriter w;
    QVERIFY(w.open(path, BwfFormat{ 3, 48000, false }, BextData{}, {}, 0, {}, nullptr));
    std::vector<float> in(3 * 101, 0.5f);
    QVERIFY(w.writeFrames(in.data(), 101));
    QCOMPARE(w.dataBytes() & 1, qint64(1));
    QVERIFY(w.finalize({ CuePoint{ 7, 50, QStringLiteral("odd"), {} } }, {}));
    const BwfInfo r = BwfReader::read(path);
    QVERIFY(r.ok);
    QCOMPARE(r.frames, qint64(101));
    QCOMPARE(r.cues.size(), 1);
    QCOMPARE(r.cues[0].id, quint32(7));
    QCOMPARE(r.cues[0].label, QStringLiteral("odd"));
    QCOMPARE(qint64(r.riffSize32), r.fileSize - 8);
}

void TestRecordFormats::rf64OnFinalize()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("big.wav"));
    BwfWriter w;
    w.setRf64Threshold(20000);
    QVERIFY(w.open(path, BwfFormat{ 2, 48000, false }, BextData{}, QByteArray("<BWFXML/>"), 0, {}, nullptr));
    std::vector<float> in(2 * 5000);
    for (size_t i = 0; i < in.size(); ++i) in[i] = float(int(i % 200) - 100) / 128.f;
    QVERIFY(w.writeFrames(in.data(), 5000));
    QVERIFY(w.finalize({ CuePoint{ 1, 4000, QStringLiteral("late"), QStringLiteral("n") } }, QByteArray("<BWFXML><X/></BWFXML>")));
    const BwfInfo r = BwfReader::read(path);
    QVERIFY2(r.ok, qPrintable(r.error));
    QVERIFY(r.rf64);
    QCOMPARE(r.chunks.first(), QStringLiteral("ds64"));
    QCOMPARE(r.riffSize32, quint32(0xFFFFFFFFu));
    QCOMPARE(r.ds64Data, quint64(30000));
    QCOMPARE(r.ds64Samples, quint64(5000));
    QCOMPARE(qint64(r.ds64Riff), r.fileSize - 8);
    QCOMPARE(r.frames, qint64(5000));
    QCOMPARE(r.cues.size(), 1);
    QCOMPARE(r.cues[0].note, QStringLiteral("n"));
    QCOMPARE(r.ixml, QByteArray("<BWFXML><X/></BWFXML>"));
    std::vector<float> out;
    QVERIFY(BwfReader::readFrames(path, r, 0, 5000, &out));
    for (size_t i = 0; i < in.size(); ++i) QCOMPARE(out[i], in[i]);
}

void TestRecordFormats::rf64WhileRecording()
{
    // The periodic size patch switches to RF64 mid-take, so a crash past 4 GB
    // still leaves a readable file.
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("mid.wav"));
    BwfWriter w;
    w.setRf64Threshold(10000);
    QVERIFY(w.open(path, BwfFormat{ 1, 48000, false }, BextData{}, {}, 0, {}, nullptr));
    std::vector<float> in(8000, 0.1f);
    QVERIFY(w.writeFrames(in.data(), 8000));
    QVERIFY(w.patchSizes());
    QVERIFY(w.isRf64());
    w.abandon();
    const BwfInfo r = BwfReader::read(path);
    QVERIFY(r.rf64);
    QCOMPARE(r.ds64Data, quint64(24000));
    QCOMPARE(r.frames, qint64(8000));
}

void TestRecordFormats::ixmlOutgrowsItsSlot()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("x.wav"));
    BwfWriter w;
    QVERIFY(w.open(path, BwfFormat{ 1, 48000, false }, BextData{}, QByteArray("<BWFXML/>"), 64, {}, nullptr));
    std::vector<float> in(100, 0.f);
    QVERIFY(w.writeFrames(in.data(), 100));
    const QByteArray big = "<BWFXML><USER>" + QByteArray(500, 'a') + "</USER></BWFXML>";
    QVERIFY(w.finalize({}, big));
    const BwfInfo r = BwfReader::read(path);
    QVERIFY(r.ok);
    QCOMPARE(r.ixml, big);
    QCOMPARE(r.chunks.last(), QStringLiteral("iXML"));
    QCOMPARE(r.chunks.count(QStringLiteral("iXML")), 1);
    QCOMPARE(r.frames, qint64(100));
}

void TestRecordFormats::crashRecovery()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("Wicked 2026-12-18 T1.wav"));
    TakeMeta t = makeMeta(path, 2, SampleFormat::Pcm24);
    Marker late;
    late.kind = QStringLiteral("manual");
    late.name = QStringLiteral("after the crash point");
    late.sample = 1'000'000;
    t.markers << late;
    BwfWriter w;
    QVERIFY(w.open(path, BwfFormat{ 2, 48000, false }, meta::bext(t), meta::ixml(t), 64 * 1024, meta::infoChunk(t), nullptr));
    std::vector<float> in(2 * 48000);
    for (size_t i = 0; i < in.size(); ++i) in[i] = float(int(i % 1000)) / 4096.f;
    QVERIFY(w.writeFrames(in.data(), 48000));
    QVERIFY(w.patchSizes());                  // the last ~2 s patch
    QVERIFY(w.writeFrames(in.data(), 24000)); // written, never patched
    w.abandon();                              // quewi dies here
    t.finalized = false;
    QVERIFY(meta::writeJson(t, nullptr));

    // Before recovery the header only knows the first second.
    QCOMPARE(BwfReader::read(path).frames, qint64(48000));

    const QStringList fixed = ShowRecorder::recoverUnfinished(dir.path());
    QCOMPARE(fixed, QStringList{ path });

    const BwfInfo r = BwfReader::read(path);
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.frames, qint64(72000));
    QCOMPARE(qint64(r.riffSize32), r.fileSize - 8);
    QCOMPARE(r.cues.size(), 2);              // the one past the end is dropped
    QCOMPARE(r.cues[0].label, QStringLiteral("Q 23 · Defying Gravity"));
    QCOMPARE(r.bext.timeReference, t.timeReference);
    std::vector<float> out;
    QVERIFY(BwfReader::readFrames(path, r, 48000, 24000, &out));
    for (size_t i = 0; i < out.size(); ++i) QCOMPARE(out[i], in[i]);

    QFile jf(meta::sidecarPath(path, QStringLiteral("quewirec")));
    QVERIFY(jf.open(QIODevice::ReadOnly));
    const auto o = QJsonDocument::fromJson(jf.readAll()).object();
    QVERIFY(o.value("finalized").toBool());
    QVERIFY(o.value("recovered").toBool());
    QCOMPARE(o.value("audio").toObject().value("frames").toDouble(), 72000.0);
    QVERIFY(QFile::exists(meta::sidecarPath(path, QStringLiteral("csv"))));
    QVERIFY(QFile::exists(meta::sidecarPath(path, QStringLiteral("txt"))));

    // Nothing left to recover.
    QVERIFY(ShowRecorder::recoverUnfinished(dir.path()).isEmpty());
}

void TestRecordFormats::recoveryAfterTrailingChunks()
{
    // Died after the markers were appended but before the sidecar said so:
    // the cue chunk must not be taken for audio.
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("t.wav"));
    TakeMeta t = makeMeta(path, 3, SampleFormat::Pcm24);
    BwfWriter w;
    QVERIFY(w.open(path, BwfFormat{ 3, 48000, false }, meta::bext(t), meta::ixml(t), 64 * 1024, meta::infoChunk(t), nullptr));
    std::vector<float> in(3 * 4801, 0.2f);
    QVERIFY(w.writeFrames(in.data(), 4801));
    QVERIFY(w.finalize(meta::cuePoints(t), meta::ixml(t)));
    t.finalized = false;
    QVERIFY(meta::writeJson(t, nullptr));
    QCOMPARE(ShowRecorder::recoverUnfinished(dir.path()).size(), 1);
    const BwfInfo r = BwfReader::read(path);
    QVERIFY(r.ok);
    QCOMPARE(r.frames, qint64(4801));
    QCOMPARE(r.cues.size(), 2);
}

void TestRecordFormats::sidecars()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("s.wav"));
    TakeMeta t = makeMeta(path, 2, SampleFormat::Float32);
    t.frames = 48000 * 65;
    t.finalized = true;
    t.endReason = QStringLiteral("Stopped");
    t.dropouts << DropoutEvent{ 2000, 480, QStringLiteral("overflow") };
    QVERIFY(meta::writeSidecars(t, nullptr));

    QFile csv(meta::sidecarPath(path, QStringLiteral("csv")));
    QVERIFY(csv.open(QIODevice::ReadOnly));
    const QStringList lines = QString::fromUtf8(csv.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(lines.size(), 3);
    QCOMPARE(lines[0], QStringLiteral("#,Name,Start(timecode),Start(seconds),Sample,Kind"));
    QCOMPARE(lines[1], QStringLiteral("M1,Q 23 · Defying Gravity,%1,0.021,1000,go").arg(t.markers[0].timecode));
    QCOMPARE(lines[2], QStringLiteral("M2,\"Mic 4 crackle, \"\"bad\"\"\",%1,0.090,4321,manual").arg(t.markers[1].timecode));

    QFile txt(meta::sidecarPath(path, QStringLiteral("txt")));
    QVERIFY(txt.open(QIODevice::ReadOnly));
    const QString log = QString::fromUtf8(txt.readAll());
    QVERIFY(log.contains(t.markers[0].timecode + QStringLiteral("  Q 23  Defying Gravity  [Main]  (SM desk)")));
    QVERIFY(log.contains(QStringLiteral("MANUAL  Mic 4 crackle")));
    QVERIFY(log.contains(QStringLiteral("Show: Wicked")));
    QVERIFY(log.contains(QStringLiteral("Length: 00:01:05")));
    QVERIFY(log.contains(QStringLiteral("Dropouts: 1")));
    QVERIFY(log.contains(QStringLiteral("Tracks: 1 Kick & Snare <Mix>, 2 Track 2")));

    QFile jf(meta::sidecarPath(path, QStringLiteral("quewirec")));
    QVERIFY(jf.open(QIODevice::ReadOnly));
    const auto o = QJsonDocument::fromJson(jf.readAll()).object();
    QCOMPARE(o.value("format").toString(), QStringLiteral("quewirec"));
    QCOMPARE(o.value("audio").toObject().value("format").toString(), QStringLiteral("float32"));
    QCOMPARE(o.value("audio").toObject().value("bitDepth").toInt(), 32);
    QCOMPARE(o.value("timecode").toObject().value("rate").toString(), QStringLiteral("29.97 DF"));
    QCOMPARE(o.value("timecode").toObject().value("start").toString(), QStringLiteral("19:30:00;00"));
    QCOMPARE(o.value("markers").toArray().size(), 2);
    QCOMPARE(o.value("markers").toArray()[0].toObject().value("cueNumber").toString(), QStringLiteral("23"));
    QCOMPARE(o.value("dropouts").toArray()[0].toObject().value("frames").toInt(), 480);
    QCOMPARE(o.value("info").toObject().value("venue").toString(), QStringLiteral("Apollo Victoria"));
}

void TestRecordFormats::jsonRoundTrip()
{
    const TakeMeta t = makeMeta(QStringLiteral("/x/y.wav"), 5, SampleFormat::Pcm24);
    TakeMeta b;
    QVERIFY(meta::fromJson(meta::toJson(t), &b));
    QCOMPARE(b.wavPath, t.wavPath);
    QCOMPARE(b.take, t.take);
    QCOMPARE(b.deviceId, t.deviceId);
    QCOMPARE(b.channels, t.channels);
    QCOMPARE(b.channelNames, t.channelNames);
    QCOMPARE(b.tcRate, t.tcRate);
    QCOMPARE(b.tcUsed, t.tcUsed);
    QCOMPARE(b.timeReference, t.timeReference);
    QCOMPARE(b.umid, t.umid);
    QCOMPARE(b.startLocal, t.startLocal);
    QCOMPARE(b.markers.size(), 2);
    QCOMPARE(b.markers[0].cueName, QStringLiteral("Defying Gravity"));
    QCOMPARE(b.markers[1].sample, qint64(4321));
    QCOMPARE(b.info.notes, t.info.notes);
    QCOMPARE(meta::ixml(b), meta::ixml(t));
    QVERIFY(!meta::fromJson(QJsonObject{ { "format", "other" } }, &b));
}

QTEST_GUILESS_MAIN(TestRecordFormats)
#include "test_record_formats.moc"
