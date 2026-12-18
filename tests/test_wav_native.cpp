// quewi's own WAV reader (audio::wav, used by AudioFile before QAudioDecoder)
// and the repair for quewi 1.4.0's malformed fmt chunk (record::repairFmtChunk).
//
// Why: dropping a 1.4.0 Show Recorder take onto quewi crashed it inside Qt's
// FFmpeg plugin (QAudioDecoder::start). WAV now never needs the media decoder.

#include <QAudioDecoder>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include "audio/AudioFile.h"
#include "audio/SampleStore.h"
#include "audio/WavReader.h"
#include "record/BwfFile.h"
#include "record/FmtRepair.h"
#include "record/RecordingSession.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

using namespace quewi;
using audio::AudioFile;
namespace wav = audio::wav;

namespace {

void put16(QByteArray &b, quint16 v) { b.append(char(v & 0xFF)); b.append(char(v >> 8)); }
void put32(QByteArray &b, quint32 v) { for (int i = 0; i < 4; ++i) b.append(char((v >> (8 * i)) & 0xFF)); }
void put64(QByteArray &b, quint64 v) { for (int i = 0; i < 8; ++i) b.append(char((v >> (8 * i)) & 0xFF)); }
void set32(QByteArray &b, qint64 at, quint32 v)
{
    for (int i = 0; i < 4; ++i) b[at + i] = char((v >> (8 * i)) & 0xFF);
}

QByteArray chunk(const char id[4], const QByteArray &payload)
{
    QByteArray c(id, 4);
    put32(c, quint32(payload.size()));
    c += payload;
    if (payload.size() & 1) c.append('\0');
    return c;
}

enum class Enc { U8, S16, S24, S32, F32, F64 };

int bytesOf(Enc e)
{
    switch (e) {
    case Enc::U8: return 1;
    case Enc::S16: return 2;
    case Enc::S24: return 3;
    case Enc::S32: case Enc::F32: return 4;
    case Enc::F64: return 8;
    }
    return 0;
}
bool isFloat(Enc e) { return e == Enc::F32 || e == Enc::F64; }

// A test signal: different per channel, full of non-trivial values.
double signal(qint64 i, int c)
{
    return 0.8 * std::sin(0.013 * double(i) * (c + 1) + c) * (c % 2 ? -1.0 : 1.0);
}

// Encode the signal; `ref` gets exactly what a correct reader must produce.
QByteArray encode(Enc e, qint64 frames, int ch, std::vector<float> *ref)
{
    QByteArray b;
    ref->clear();
    for (qint64 i = 0; i < frames; ++i) {
        for (int c = 0; c < ch; ++c) {
            const double s = signal(i, c);
            switch (e) {
            case Enc::U8: {
                const int v = int(std::lround(s * 127.0)) + 128;
                b.append(char(quint8(v)));
                ref->push_back((float(quint8(v)) - 128.0f) / 128.0f);
                break;
            }
            case Enc::S16: {
                const qint16 v = qint16(std::lround(s * 32767.0));
                put16(b, quint16(v));
                ref->push_back(float(v) / 32768.0f);
                break;
            }
            case Enc::S24: {
                const qint32 v = qint32(std::lround(s * 8388607.0));
                const quint32 u = quint32(v);
                b.append(char(u & 0xFF)); b.append(char((u >> 8) & 0xFF)); b.append(char((u >> 16) & 0xFF));
                ref->push_back(float(v) / 8388608.0f);
                break;
            }
            case Enc::S32: {
                const qint32 v = qint32(std::llround(s * 2147483647.0));
                put32(b, quint32(v));
                ref->push_back(float(double(v) / 2147483648.0));
                break;
            }
            case Enc::F32: {
                const float v = float(s);
                quint32 u; std::memcpy(&u, &v, 4);
                put32(b, u);
                ref->push_back(v);
                break;
            }
            case Enc::F64: {
                quint64 u; std::memcpy(&u, &s, 8);
                put64(b, u);
                ref->push_back(float(s));
                break;
            }
            }
        }
    }
    return b;
}

struct Spec {
    Enc  enc = Enc::S16;
    int  channels = 2;
    int  sampleRate = 48000;
    qint64 frames = 4800;
    bool extensible = false;
    bool rf64 = false;
    bool oddChunkFirst = false;    // an odd-sized chunk (pad byte) before fmt
    bool dataBeforeFmt = false;    // data, then fmt (and a chunk after)
    qint64 cutBytes = 0;           // chop this many bytes off the end (header still claims all)
};

QByteArray fmtPayload(const Spec &s)
{
    const int bps = bytesOf(s.enc);
    const int align = bps * s.channels;
    QByteArray f;
    put16(f, s.extensible ? 0xFFFE : (isFloat(s.enc) ? 3 : 1));
    put16(f, quint16(s.channels));
    put32(f, quint32(s.sampleRate));
    put32(f, quint32(s.sampleRate * align));
    put16(f, quint16(align));
    put16(f, quint16(bps * 8));
    if (s.extensible) {
        put16(f, 22);
        put16(f, quint16(bps * 8));
        put32(f, 0);
        put32(f, isFloat(s.enc) ? 3u : 1u);
        f += wav::standardGuidTail();
    }
    return f;
}

QByteArray buildWav(const Spec &s, std::vector<float> *ref)
{
    const QByteArray audio = encode(s.enc, s.frames, s.channels, ref);
    QByteArray body;
    QByteArray dataChunk("data");
    put32(dataChunk, s.rf64 ? 0xFFFFFFFFu : quint32(audio.size()));
    dataChunk += audio;
    if (audio.size() & 1) dataChunk.append('\0');

    if (s.oddChunkFirst) body += chunk("abcd", QByteArray(13, 'x'));   // 13 + pad
    if (s.dataBeforeFmt) {
        body += dataChunk;
        body += chunk("fmt ", fmtPayload(s));
        body += chunk("LIST", QByteArray("INFOINAM\x05\0\0\0song\0\0", 18));
    } else {
        body += chunk("fmt ", fmtPayload(s));
        body += chunk("bext", QByteArray(602, '\0'));
        body += dataChunk;
        body += chunk("cue ", QByteArray(4, '\0'));
    }

    QByteArray file;
    if (s.rf64) {
        file += "RF64";
        put32(file, 0xFFFFFFFFu);
        file += "WAVE";
        QByteArray ds;
        put64(ds, quint64(4 + 36 + body.size()));
        put64(ds, quint64(audio.size()));
        put64(ds, quint64(s.frames));
        put32(ds, 0);
        file += chunk("ds64", ds);
    } else {
        file += "RIFF";
        put32(file, quint32(4 + body.size()));
        file += "WAVE";
    }
    file += body;
    if (s.cutBytes > 0) file.chop(s.cutBytes);
    return file;
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size();
}

QByteArray readAll(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// ── A take exactly as quewi 1.4.0's BwfWriter wrote it ─────────────────────
// (BwfWriter::open + writeFrames + finalize at fbcd3bc, with the old GUID tail.)
QByteArray build140Take(int channels, bool isFloat, qint64 frames, bool rf64,
                        std::vector<float> *ref, qint64 *dataPayloadAt)
{
    const int bps = isFloat ? 4 : 3;
    const int align = channels * bps;
    QByteArray h("RIFF");
    put32(h, 0);
    h += "WAVE";
    const qint64 ds64At = h.size();
    h += chunk("JUNK", QByteArray(28, '\0'));

    QByteArray f;
    put16(f, 0xFFFE);
    put16(f, quint16(channels));
    put32(f, 48000);
    put32(f, 48000u * quint32(align));
    put16(f, quint16(align));
    put16(f, quint16(bps * 8));
    put16(f, 22);
    put16(f, quint16(bps * 8));
    put32(f, 0);
    put32(f, isFloat ? 3u : 1u);
    f += QByteArray::fromHex("000000001000800000aa00389b71");   // the 1.4.0 tail
    h += chunk("fmt ", f);

    record::BextData bext;
    bext.description = QStringLiteral("Show Recorder take");
    bext.originator = QStringLiteral("quewi 1.4.0");
    bext.timeReference = 48000ull * 3600 * 19;
    h += chunk("bext", bext.toPayload());
    QByteArray x("<BWFXML><IXML_VERSION>2.1</IXML_VERSION></BWFXML>");
    x.append(QByteArray(4096 - x.size(), ' '));
    h += chunk("iXML", x);
    QByteArray l("INFO");
    l += chunk("INAM", QByteArray("Act 1\0", 6));
    h += chunk("LIST", l);
    qint64 need = (4096 - (h.size() + 8) % 4096) % 4096;
    if (need > 0 && need < 8) need += 4096;
    if (need > 0) h += chunk("JUNK", QByteArray(int(need - 8), '\0'));
    const qint64 dataAt = h.size();
    h += "data";
    put32(h, 0);
    *dataPayloadAt = h.size();

    // The audio as writeFrames converts it.
    ref->clear();
    QByteArray audio;
    for (qint64 i = 0; i < frames; ++i) {
        for (int c = 0; c < channels; ++c) {
            const float v = float(signal(i, c));
            if (isFloat) {
                quint32 u; std::memcpy(&u, &v, 4);
                put32(audio, u);
                ref->push_back(v);
            } else {
                long iv = std::lrint(double(v) * 8388608.0);
                iv = std::clamp(iv, -8388608L, 8388607L);
                const quint32 u = quint32(iv);
                audio.append(char(u & 0xFF)); audio.append(char((u >> 8) & 0xFF)); audio.append(char((u >> 16) & 0xFF));
                ref->push_back(float(qint32(iv)) / 8388608.0f);
            }
        }
    }
    h += audio;
    const qint64 dataBytes = audio.size();
    if (dataBytes & 1) h.append('\0');
    // finalize(): one marker.
    QByteArray c;
    put32(c, 1);
    put32(c, 1); put32(c, 100); c += "data"; put32(c, 0); put32(c, 0); put32(c, 100);
    h += chunk("cue ", c);
    QByteArray a("adtl");
    QByteArray lb; put32(lb, 1); lb += QByteArray("Top\0", 4);
    a += chunk("labl", lb);
    h += chunk("LIST", a);

    const qint64 riff = h.size() - 8;
    if (rf64) {
        h.replace(0, 4, "RF64");
        set32(h, 4, 0xFFFFFFFFu);
        QByteArray ds("ds64");
        put32(ds, 28);
        put64(ds, quint64(riff));
        put64(ds, quint64(dataBytes));
        put64(ds, quint64(frames));
        put32(ds, 0);
        h.replace(ds64At, ds.size(), ds);
        set32(h, dataAt + 4, 0xFFFFFFFFu);
    } else {
        set32(h, 4, quint32(riff));
        set32(h, dataAt + 4, quint32(dataBytes));
    }
    return h;
}

QByteArray dataHash(const QString &path)
{
    const wav::Layout l = wav::probe(path);
    const QByteArray all = readAll(path);
    return QCryptographicHash::hash(all.mid(l.dataOffset, l.dataBytes), QCryptographicHash::Sha256);
}

// Load through AudioFile and wait for it to settle.
bool loadAndWait(AudioFile &af, const QString &path, int timeoutMs = 20000)
{
    af.load(path);
    QElapsedTimer t;
    t.start();
    while (af.state() == AudioFile::State::Loading && t.elapsed() < timeoutMs)
        QTest::qWait(5);
    return af.state() != AudioFile::State::Loading;
}

void compareSamples(const AudioFile &af, const std::vector<float> &ref)
{
    QCOMPARE(af.samples().size(), ref.size());
    for (size_t i = 0; i < ref.size(); ++i) {
        if (af.samples()[i] != ref[i]) {
            QFAIL(qPrintable(QStringLiteral("sample %1: %2 != %3")
                                 .arg(i).arg(af.samples()[i]).arg(ref[i])));
        }
    }
}

} // namespace

class WavNativeTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QVERIFY(m_dir.isValid()); }

    // ── The reader vs the reference, through AudioFile ─────────────────────
    void formats_data()
    {
        QTest::addColumn<int>("enc");
        QTest::addColumn<int>("channels");
        QTest::addColumn<bool>("extensible");
        QTest::addColumn<bool>("rf64");
        QTest::addColumn<bool>("odd");
        QTest::addColumn<bool>("dataFirst");
        QTest::addColumn<qint64>("cut");
        QTest::newRow("u8 mono")        << int(Enc::U8)  << 1 << false << false << false << false << qint64(0);
        QTest::newRow("s16 stereo")     << int(Enc::S16) << 2 << false << false << false << false << qint64(0);
        QTest::newRow("s24 stereo")     << int(Enc::S24) << 2 << false << false << false << false << qint64(0);
        QTest::newRow("s32 stereo")     << int(Enc::S32) << 2 << false << false << false << false << qint64(0);
        QTest::newRow("f32 stereo")     << int(Enc::F32) << 2 << false << false << false << false << qint64(0);
        QTest::newRow("f64 mono")       << int(Enc::F64) << 1 << false << false << false << false << qint64(0);
        QTest::newRow("ext s24 6ch")    << int(Enc::S24) << 6 << true  << false << false << false << qint64(0);
        QTest::newRow("ext f32 4ch")    << int(Enc::F32) << 4 << true  << false << false << false << qint64(0);
        QTest::newRow("rf64 s24 3ch")   << int(Enc::S24) << 3 << true  << true  << false << false << qint64(0);
        QTest::newRow("odd chunk, data first") << int(Enc::S16) << 2 << false << false << true << true << qint64(0);
        QTest::newRow("s24 mono odd data") << int(Enc::S24) << 1 << false << false << true << false << qint64(0);
        QTest::newRow("32ch s24")       << int(Enc::S24) << 32 << true << false << false << false << qint64(0);
        QTest::newRow("truncated")      << int(Enc::S16) << 2 << false << false << false << false << qint64(1000 + 12)   /* the cue chunk + 1000 audio bytes */;
    }
    void formats()
    {
        QFETCH(int, enc);
        QFETCH(int, channels);
        QFETCH(bool, extensible);
        QFETCH(bool, rf64);
        QFETCH(bool, odd);
        QFETCH(bool, dataFirst);
        QFETCH(qint64, cut);
        Spec s;
        s.enc = Enc(enc);
        s.channels = channels;
        s.frames = 4801;                // odd, so 8/24-bit mono data needs a pad byte
        s.extensible = extensible;
        s.rf64 = rf64;
        s.oddChunkFirst = odd;
        s.dataBeforeFmt = dataFirst;
        s.cutBytes = cut;
        std::vector<float> ref;
        const QString path = m_dir.filePath(QStringLiteral("f_%1.wav").arg(QTest::currentDataTag()));
        QVERIFY(writeFile(path, buildWav(s, &ref)));

        const wav::Layout l = wav::probe(path);
        QCOMPARE(int(l.probe), int(wav::Probe::Native));
        QCOMPARE(l.channels, channels);
        QCOMPARE(l.sampleRate, 48000);
        QCOMPARE(l.rf64, rf64);
        if (cut > 0) {
            // The cue + bext tail and 1000 bytes of audio are gone: whole frames left.
            QVERIFY(l.truncated);
            const qint64 frames = (qint64(ref.size()) * bytesOf(s.enc) - 1000) / (bytesOf(s.enc) * channels);
            QCOMPARE(l.frames, frames);
            ref.resize(size_t(frames * channels));
        } else {
            QCOMPARE(l.frames, s.frames);
        }

        const int before = AudioFile::qtDecoderStarts();
        AudioFile af;
        QVERIFY(loadAndWait(af, path));
        QCOMPARE(af.state(), AudioFile::State::Loaded);
        QVERIFY(af.decodedNatively());
        QCOMPARE(AudioFile::qtDecoderStarts(), before);
        QCOMPARE(af.channelCount(), channels);
        QCOMPARE(af.sampleRate(), 48000);
        QCOMPARE(af.frameCount(), qint64(ref.size()) / channels);
        compareSamples(af, ref);
        const qint64 peakRows = (af.frameCount() + AudioFile::kPeakBlock - 1) / AudioFile::kPeakBlock;
        QCOMPARE(qint64(af.peaks().size()), peakRows * channels);
        auto snap = af.snapshot();
        QVERIFY(snap);
        QCOMPARE(snap->frameCount, af.frameCount());
        QCOMPARE(snap->channelCount, channels);
    }

    // Big enough for several worker chunks and progressive publishing, and
    // into a disk-backed store.
    void longFileProgressiveAndDiskBacked()
    {
        Spec s;
        s.enc = Enc::S16;
        s.channels = 2;
        s.frames = 1'300'001;           // > 2 chunks of 524288 frames
        std::vector<float> ref;
        const QString path = m_dir.filePath(QStringLiteral("long.wav"));
        QVERIFY(writeFile(path, buildWav(s, &ref)));

        const qint64 oldThreshold = audio::SampleStore::diskThresholdBytes();
        audio::SampleStore::setDiskThresholdBytes(1024 * 1024);
        AudioFile af;
        af.load(path);
        QElapsedTimer t;
        t.start();
        qint64 lastSeen = 0;
        while (af.state() == AudioFile::State::Loading && t.elapsed() < 30000) {
            // Partial snapshots only ever grow while it reads.
            if (auto snap = af.snapshot(); snap) {
                QVERIFY(snap->frameCount >= lastSeen);
                lastSeen = snap->frameCount;
            }
            QTest::qWait(1);
        }
        audio::SampleStore::setDiskThresholdBytes(oldThreshold);
        QCOMPARE(af.state(), AudioFile::State::Loaded);
        QVERIFY(af.samples().onDisk());
        QCOMPARE(af.frameCount(), s.frames);
        compareSamples(af, ref);
        QCOMPARE(af.snapshot()->frameCount, s.frames);
    }

    // Re-loading or destroying mid-read is safe; stale chunks are dropped.
    void reloadAndDestroyWhileReading()
    {
        Spec big;
        big.frames = 1'000'000;
        std::vector<float> refBig, refSmall;
        const QString bigPath = m_dir.filePath(QStringLiteral("big.wav"));
        QVERIFY(writeFile(bigPath, buildWav(big, &refBig)));
        Spec small;
        small.enc = Enc::S24;
        small.channels = 1;
        small.frames = 3000;
        const QString smallPath = m_dir.filePath(QStringLiteral("small.wav"));
        QVERIFY(writeFile(smallPath, buildWav(small, &refSmall)));

        AudioFile af;
        af.load(bigPath);
        QTest::qWait(1);
        QVERIFY(loadAndWait(af, smallPath));
        QCOMPARE(af.state(), AudioFile::State::Loaded);
        QCOMPARE(af.channelCount(), 1);
        compareSamples(af, refSmall);
        QTest::qWait(50);                  // anything stale would land now
        QCOMPARE(af.frameCount(), qint64(3000));

        for (int i = 0; i < 5; ++i) {
            auto doomed = std::make_unique<AudioFile>();
            doomed->load(bigPath);
            QTest::qWait(i);
            doomed.reset();
        }
        AudioFile cleared;
        cleared.load(bigPath);
        cleared.clear();
        QTest::qWait(50);
        QCOMPARE(cleared.state(), AudioFile::State::Empty);
        QCOMPARE(cleared.frameCount(), qint64(0));
    }

    // ── The 1.4.0 take (the crash) ──────────────────────────────────────────
    void take140_data()
    {
        QTest::addColumn<int>("channels");
        QTest::addColumn<bool>("isFloat");
        QTest::addColumn<bool>("rf64");
        QTest::newRow("24-bit stereo")   << 2 << false << false;
        QTest::newRow("24-bit 16ch")     << 16 << false << false;
        QTest::newRow("float 8ch")       << 8 << true << false;
        QTest::newRow("24-bit 5ch RF64") << 5 << false << true;
        QTest::newRow("float mono RF64") << 1 << true << true;
    }
    void take140()
    {
        QFETCH(int, channels);
        QFETCH(bool, isFloat);
        QFETCH(bool, rf64);
        std::vector<float> ref;
        qint64 dataAt = 0;
        const QByteArray bytes = build140Take(channels, isFloat, 9601, rf64, &ref, &dataAt);
        const QString path = m_dir.filePath(QStringLiteral("t140_%1.wav").arg(QTest::currentDataTag()));
        QVERIFY(writeFile(path, bytes));

        // What 1.4.0 wrote: a 42-byte fmt payload (50 with its header), GUID mangled.
        const wav::Layout l = wav::probe(path);
        QCOMPARE(int(l.probe), int(wav::Probe::Native));
        QCOMPARE(l.fmtChunkSize, quint32(42));
        QVERIFY(l.extensible);
        QVERIFY(!l.standardGuid);
        QCOMPARE(l.dataOffset, dataAt);
        QCOMPARE(l.frames, qint64(9601));
        // quewi's recorder reader agrees.
        const record::BwfInfo bi = record::BwfReader::read(path);
        QVERIFY(bi.ok);
        QCOMPARE(bi.frames, qint64(9601));

        // Loads natively; QAudioDecoder is never asked.
        const int before = AudioFile::qtDecoderStarts();
        {
            AudioFile af;
            QVERIFY(loadAndWait(af, path));
            QCOMPARE(af.state(), AudioFile::State::Loaded);
            QVERIFY(af.decodedNatively());
            QCOMPARE(af.channelCount(), channels);
            compareSamples(af, ref);
        }
        QCOMPARE(AudioFile::qtDecoderStarts(), before);

        // Repair: a dry run reports and writes nothing.
        const QByteArray fileHash = QCryptographicHash::hash(readAll(path), QCryptographicHash::Sha256);
        const QByteArray audioHash = dataHash(path);
        QVERIFY(record::fmtNeedsRepair(path));
        QCOMPARE(record::repairFmtChunk(path, true), record::FmtRepair::Repaired);
        QCOMPARE(QCryptographicHash::hash(readAll(path), QCryptographicHash::Sha256), fileHash);

        // The real thing: 18 bytes change, nothing moves, the audio is untouched.
        QString err;
        QCOMPARE(record::repairFmtChunk(path, false, &err), record::FmtRepair::Repaired);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        const QByteArray after = readAll(path);
        QCOMPARE(after.size(), bytes.size());
        int changed = 0;
        for (qint64 i = 0; i < bytes.size(); ++i) {
            if (after[i] != bytes[i]) {
                ++changed;
                QVERIFY(i >= l.fmtChunkOffset + 8 + 24 && i < l.fmtChunkOffset + 8 + 42);
            }
        }
        QVERIFY(changed > 0 && changed <= 18);
        QCOMPARE(dataHash(path), audioHash);
        // The standard GUID now, at the standard place.
        const QByteArray guid = after.mid(l.fmtChunkOffset + 8 + 24, 16);
        QCOMPARE(guid, QByteArray::fromHex(isFloat ? "03000000" : "01000000") + wav::standardGuidTail());
        const wav::Layout r = wav::probe(path);
        QCOMPARE(int(r.probe), int(wav::Probe::Native));
        QVERIFY(r.standardGuid);
        QCOMPARE(r.frames, qint64(9601));
        QCOMPARE(record::BwfReader::read(path).frames, qint64(9601));

        // Repaired files aren't repaired again, and still load.
        QVERIFY(!record::fmtNeedsRepair(path));
        QCOMPARE(record::repairFmtChunk(path, false), record::FmtRepair::NotNeeded);
        AudioFile af;
        QVERIFY(loadAndWait(af, path));
        QCOMPARE(af.state(), AudioFile::State::Loaded);
        compareSamples(af, ref);
    }

    void repairLeavesOtherFilesAlone()
    {
        // A take from today's writer.
        const QString fresh = m_dir.filePath(QStringLiteral("fresh.wav"));
        {
            record::BwfWriter w;
            record::BwfFormat f;
            f.channels = 4;
            QVERIFY(w.open(fresh, f, record::BextData{}, QByteArray("<BWFXML/>"), 512, {}, nullptr));
            std::vector<float> buf(4 * 1000, 0.25f);
            QVERIFY(w.writeFrames(buf.data(), 1000));
            QVERIFY(w.finalize({}, {}));
        }
        // Plain PCM, RF64 extensible, not a WAV at all, missing.
        std::vector<float> ref;
        const QString plain = m_dir.filePath(QStringLiteral("plain.wav"));
        QVERIFY(writeFile(plain, buildWav(Spec{}, &ref)));
        Spec rs; rs.enc = Enc::S24; rs.extensible = true; rs.rf64 = true;
        const QString rf = m_dir.filePath(QStringLiteral("rf.wav"));
        QVERIFY(writeFile(rf, buildWav(rs, &ref)));
        const QString text = m_dir.filePath(QStringLiteral("notes.wav"));
        QVERIFY(writeFile(text, QByteArray("not audio at all, just some words")));

        for (const QString &p : { fresh, plain, rf, text }) {
            const QByteArray h = readAll(p);
            QCOMPARE(record::repairFmtChunk(p, false), record::FmtRepair::NotNeeded);
            QCOMPARE(readAll(p), h);
        }
        QCOMPARE(record::repairFmtChunk(m_dir.filePath(QStringLiteral("nope.wav")), false),
                 record::FmtRepair::NotNeeded);
        QCOMPARE(int(wav::probe(text).probe), int(wav::Probe::NotWav));
    }

    // RecordingSession notes a 1.4.0 take, and opening it changes nothing.
    void sessionFlagsButNeverRepairs()
    {
        std::vector<float> ref;
        qint64 dataAt = 0;
        const QString path = m_dir.filePath(QStringLiteral("session140.wav"));
        QVERIFY(writeFile(path, build140Take(2, false, 4800, false, &ref, &dataAt)));
        const QByteArray h = readAll(path);
        {
            record::RecordingSession s;
            QString err;
            QVERIFY2(s.open(path, &err), qPrintable(err));
            QVERIFY(s.needsFmtRepair());
            s.close();
            QVERIFY(!s.needsFmtRepair());
        }
        QCOMPARE(readAll(path), h);
    }

    // ── WAVs quewi won't hand to the media decoder ──────────────────────────
    void malformedFailsWithoutDecoder_data()
    {
        QTest::addColumn<QByteArray>("fmt");
        QTest::addColumn<bool>("withData");
        QByteArray shortFmt("\x01\x00\x02\x00", 4);
        QByteArray zeroCh = fmtPayload(Spec{});
        zeroCh[2] = 0;
        QByteArray badGuid = fmtPayload([] { Spec s; s.extensible = true; return s; }());
        badGuid[24] = char(0x34); badGuid[25] = char(0x12);     // codec 0x1234…
        badGuid[30] = char(0x77);                               // …and not KSDATAFORMAT's
        QByteArray shortExt = fmtPayload([] { Spec s; s.extensible = true; return s; }()).left(30);
        QByteArray pcm12 = fmtPayload(Spec{});
        pcm12[14] = char(24);                                   // 24 bits in a 2-byte container
        QTest::newRow("fmt too short") << shortFmt << true;
        QTest::newRow("zero channels") << zeroCh << true;
        QTest::newRow("unknown GUID")  << badGuid << true;
        QTest::newRow("ext too short") << shortExt << true;
        QTest::newRow("bits over container") << pcm12 << true;
        QTest::newRow("no data chunk") << fmtPayload(Spec{}) << false;
        QTest::newRow("no fmt chunk")  << QByteArray() << true;
    }
    void malformedFailsWithoutDecoder()
    {
        QFETCH(QByteArray, fmt);
        QFETCH(bool, withData);
        QByteArray body;
        if (!fmt.isEmpty()) body += chunk("fmt ", fmt);
        if (withData) body += chunk("data", QByteArray(4000, '\x11'));
        QByteArray file("RIFF");
        put32(file, quint32(4 + body.size()));
        file += "WAVE";
        file += body;
        const QString path = m_dir.filePath(QStringLiteral("bad_%1.wav").arg(QTest::currentDataTag()));
        QVERIFY(writeFile(path, file));

        QCOMPARE(int(wav::probe(path).probe), int(wav::Probe::Malformed));
        const int before = AudioFile::qtDecoderStarts();
        AudioFile af;
        QSignalSpy spy(&af, &AudioFile::stateChanged);
        QVERIFY(loadAndWait(af, path));
        QCOMPARE(af.state(), AudioFile::State::Failed);
        QVERIFY2(af.errorString().contains(QStringLiteral("isn't a WAV quewi can read")),
                 qPrintable(af.errorString()));
        QCOMPARE(AudioFile::qtDecoderStarts(), before);
    }

    // A compressed WAV (here µ-law) is well-formed: it still goes to QAudioDecoder.
    void compressedFallsBackToDecoder()
    {
        QByteArray f;
        put16(f, 7);            // WAVE_FORMAT_MULAW
        put16(f, 1);
        put32(f, 8000);
        put32(f, 8000);
        put16(f, 1);
        put16(f, 8);
        put16(f, 0);
        QByteArray body = chunk("fmt ", f);
        QByteArray d;
        for (int i = 0; i < 8000; ++i) d.append(char(0xFF - (i % 64)));
        body += chunk("data", d);
        QByteArray file("RIFF");
        put32(file, quint32(4 + body.size()));
        file += "WAVE";
        file += body;
        const QString path = m_dir.filePath(QStringLiteral("mulaw.wav"));
        QVERIFY(writeFile(path, file));

        QCOMPARE(int(wav::probe(path).probe), int(wav::Probe::Compressed));
        const int before = AudioFile::qtDecoderStarts();
        AudioFile af;
        QVERIFY(loadAndWait(af, path, 30000));
        QCOMPARE(AudioFile::qtDecoderStarts(), before + 1);
        QVERIFY(!af.decodedNatively());
    }

    // Diagnostic, opt-in (QUEWI_PROBE_QT_DECODER=1): hand a 1.4.0 take straight
    // to QAudioDecoder, as quewi 1.4.0 did, and say what happens. It crashed
    // Qt 6.8.3's FFmpeg plugin on macOS.
    void qtDecoderOn140TakeDiagnostic()
    {
        if (qEnvironmentVariableIsEmpty("QUEWI_PROBE_QT_DECODER"))
            QSKIP("diagnostic: set QUEWI_PROBE_QT_DECODER=1");
        std::vector<float> ref;
        qint64 dataAt = 0;
        const QString path = m_dir.filePath(QStringLiteral("probe140.wav"));
        QVERIFY(writeFile(path, build140Take(2, false, 48000, false, &ref, &dataAt)));
        QAudioDecoder dec;
        bool finished = false, errored = false;
        int buffers = 0;
        connect(&dec, &QAudioDecoder::bufferReady, this, [&] { while (dec.bufferAvailable()) { dec.read(); ++buffers; } });
        connect(&dec, &QAudioDecoder::finished, this, [&] { finished = true; });
        connect(&dec, QOverload<QAudioDecoder::Error>::of(&QAudioDecoder::error), this, [&] { errored = true; });
        dec.setSource(QUrl::fromLocalFile(path));
        qInfo() << "starting QAudioDecoder on a 1.4.0 take";
        dec.start();
        QTRY_VERIFY_WITH_TIMEOUT(finished || errored, 15000);
        qInfo() << "finished" << finished << "error" << errored << dec.errorString()
                << "buffers" << buffers;
    }

private:
    QTemporaryDir m_dir;
};

QTEST_MAIN(WavNativeTests)
#include "test_wav_native.moc"
