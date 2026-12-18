// Show Recorder timecode: rates, drop-frame math, parse/format, samples since
// midnight, LTC encode → decode, MTC assembly.

#include "record/Ltc.h"
#include "record/Mtc.h"
#include "record/Timecode.h"

#include <QtTest>

#include <vector>

using namespace quewi::record;
using Rate = Timecode::Rate;

class TestRecordTimecode : public QObject {
    Q_OBJECT
private slots:
    void rates();
    void dropFrameSkips();
    void dropFrameFormat();
    void parseFormatRoundTrip();
    void parseRejectsBadInput();
    void secondsAndFrames();
    void samplesSinceMidnight();
    void atOffset();
    void ltcBitsLayout();
    void ltcEncodeDecode_data();
    void ltcEncodeDecode();
    void ltcAllRates();
    void ltcInvertedQuiet();
    void mtcQuarterFrames();
    void mtcOutOfOrder();
    void mtcFullFrame();
    void mtcInputLatest();
};

void TestRecordTimecode::rates()
{
    QCOMPARE(Timecode::allRates().size(), 10);
    QCOMPARE(Timecode::fps(Rate::Fps29_97), 30000.0 / 1001.0);
    QCOMPARE(Timecode::fps(Rate::Fps23_976), 24000.0 / 1001.0);
    QCOMPARE(Timecode::fps(Rate::Fps59_94DF), 60000.0 / 1001.0);
    QCOMPARE(Timecode::fps(Rate::Fps25), 25.0);
    QCOMPARE(Timecode::nominalFps(Rate::Fps23_976), 24);
    QCOMPARE(Timecode::nominalFps(Rate::Fps29_97DF), 30);
    QCOMPARE(Timecode::nominalFps(Rate::Fps59_94), 60);
    QVERIFY(Timecode::isDropFrame(Rate::Fps29_97DF));
    QVERIFY(Timecode::isDropFrame(Rate::Fps59_94DF));
    QVERIFY(!Timecode::isDropFrame(Rate::Fps29_97));
    QVERIFY(!Timecode::isDropFrame(Rate::Fps30));
    QCOMPARE(Timecode::ixmlRate(Rate::Fps29_97DF), QStringLiteral("30000/1001"));
    QCOMPARE(Timecode::ixmlRate(Rate::Fps25), QStringLiteral("25/1"));
    QCOMPARE(Timecode::ixmlFlag(Rate::Fps29_97DF), QStringLiteral("DF"));
    QCOMPARE(Timecode::ixmlFlag(Rate::Fps29_97), QStringLiteral("NDF"));
    QCOMPARE(Timecode::rateLabel(Rate::Fps29_97DF), QStringLiteral("29.97 DF"));
    for (Rate r : Timecode::allRates()) {
        Rate back = Rate::Fps60;
        QVERIFY(Timecode::rateFromLabel(Timecode::rateLabel(r), &back));
        QCOMPARE(back, r);
    }
    QCOMPARE(Timecode::framesPerDay(Rate::Fps25), qint64(25) * 86400);
    QCOMPARE(Timecode::framesPerDay(Rate::Fps29_97DF), qint64(2589408));
    QCOMPARE(Timecode::framesPerDay(Rate::Fps59_94DF), qint64(5178816));
}

void TestRecordTimecode::dropFrameSkips()
{
    qint64 f = 0;
    // 29.97 DF: ;00 and ;01 don't exist at minutes that aren't multiples of ten.
    QVERIFY(!Timecode::parse(QStringLiteral("00:01:00;00"), Rate::Fps29_97DF, &f));
    QVERIFY(!Timecode::parse(QStringLiteral("00:01:00;01"), Rate::Fps29_97DF, &f));
    QVERIFY(Timecode::parse(QStringLiteral("00:01:00;02"), Rate::Fps29_97DF, &f));
    QCOMPARE(f, qint64(1800));
    QVERIFY(Timecode::parse(QStringLiteral("00:10:00;00"), Rate::Fps29_97DF, &f));
    QCOMPARE(f, qint64(17982));
    QVERIFY(Timecode::parse(QStringLiteral("00:20:00;01"), Rate::Fps29_97DF, &f));
    QVERIFY(!Timecode::parse(QStringLiteral("00:11:00;01"), Rate::Fps29_97DF, &f));
    // Same labels are fine without DF.
    QVERIFY(Timecode::parse(QStringLiteral("00:01:00:00"), Rate::Fps29_97, &f));
    QCOMPARE(f, qint64(1800));
    // 59.94 DF skips 0..3.
    for (int ff = 0; ff < 4; ++ff)
        QVERIFY(!Timecode::fromParts(0, 1, 0, ff, Rate::Fps59_94DF, &f));
    QVERIFY(Timecode::fromParts(0, 1, 0, 4, Rate::Fps59_94DF, &f));
    QCOMPARE(f, qint64(3600));
    QVERIFY(Timecode::fromParts(0, 10, 0, 0, Rate::Fps59_94DF, &f));
}

void TestRecordTimecode::dropFrameFormat()
{
    QCOMPARE(Timecode::format(1799, Rate::Fps29_97DF), QStringLiteral("00:00:59;29"));
    QCOMPARE(Timecode::format(1800, Rate::Fps29_97DF), QStringLiteral("00:01:00;02"));
    QCOMPARE(Timecode::format(17981, Rate::Fps29_97DF), QStringLiteral("00:09:59;29"));
    QCOMPARE(Timecode::format(17982, Rate::Fps29_97DF), QStringLiteral("00:10:00;00"));
    QCOMPARE(Timecode::format(107892, Rate::Fps29_97DF), QStringLiteral("01:00:00;00"));
    QCOMPARE(Timecode::format(3599, Rate::Fps59_94DF), QStringLiteral("00:00:59;59"));
    QCOMPARE(Timecode::format(3600, Rate::Fps59_94DF), QStringLiteral("00:01:00;04"));
    QCOMPARE(Timecode::format(1800, Rate::Fps29_97), QStringLiteral("00:01:00:00"));
    QCOMPARE(Timecode::format(25 * 3600 + 24, Rate::Fps25), QStringLiteral("01:00:00:24"));
    // Every frame of 12 DF minutes formats to a label that exists, never skipping
    // or repeating one.
    QString prev;
    for (qint64 n = 0; n < 12 * 1800; ++n) {
        const QString s = Timecode::format(n, Rate::Fps29_97DF);
        qint64 back = -1;
        QVERIFY2(Timecode::parse(s, Rate::Fps29_97DF, &back), qPrintable(s));
        QCOMPARE(back, n);
        QVERIFY(s != prev);
        prev = s;
    }
    // Wraps at 24 hours.
    QCOMPARE(Timecode::format(Timecode::framesPerDay(Rate::Fps25), Rate::Fps25), QStringLiteral("00:00:00:00"));
}

void TestRecordTimecode::parseFormatRoundTrip()
{
    for (Rate r : Timecode::allRates()) {
        const qint64 day = Timecode::framesPerDay(r);
        for (qint64 n = 0; n < day; n += 7919) {
            const QString s = Timecode::format(n, r);
            qint64 back = -1;
            QVERIFY2(Timecode::parse(s, r, &back), qPrintable(Timecode::rateLabel(r) + QLatin1Char(' ') + s));
            QCOMPARE(back, n);
            int h, m, sec, f;
            Timecode::toParts(n, r, &h, &m, &sec, &f);
            qint64 viaParts = -1;
            QVERIFY(Timecode::fromParts(h, m, sec, f, r, &viaParts));
            QCOMPARE(viaParts, n);
        }
        QCOMPARE(Timecode::format(day - 1, r).left(8), QStringLiteral("23:59:59"));
    }
}

void TestRecordTimecode::parseRejectsBadInput()
{
    qint64 f = 0;
    QVERIFY(!Timecode::parse(QStringLiteral(""), Rate::Fps25, &f));
    QVERIFY(!Timecode::parse(QStringLiteral("1:2:3"), Rate::Fps25, &f));
    QVERIFY(!Timecode::parse(QStringLiteral("00:00:00:25"), Rate::Fps25, &f));
    QVERIFY(!Timecode::parse(QStringLiteral("24:00:00:00"), Rate::Fps25, &f));
    QVERIFY(!Timecode::parse(QStringLiteral("00:60:00:00"), Rate::Fps25, &f));
    QVERIFY(Timecode::parse(QStringLiteral(" 01:00:00:00 "), Rate::Fps25, &f));
    QCOMPARE(f, qint64(90000));
    QVERIFY(Timecode::parse(QStringLiteral("01:00:00.00"), Rate::Fps25, &f));
}

void TestRecordTimecode::secondsAndFrames()
{
    // One real hour of 29.97 DF lands on 01:00:00;00 exactly.
    QCOMPARE(Timecode::format(Timecode::framesFromSeconds(3600.0, Rate::Fps29_97DF), Rate::Fps29_97DF),
             QStringLiteral("01:00:00;00"));
    QCOMPARE(Timecode::format(Timecode::framesFromSeconds(3600.0, Rate::Fps59_94DF), Rate::Fps59_94DF),
             QStringLiteral("01:00:00;00"));
    // 29.97 NDF drifts 3.6 s an hour behind the clock.
    QCOMPARE(Timecode::format(Timecode::framesFromSeconds(3600.0, Rate::Fps29_97), Rate::Fps29_97),
             QStringLiteral("00:59:56:12"));
    QCOMPARE(Timecode::framesFromSeconds(1.0, Rate::Fps25), qint64(25));
    QCOMPARE(Timecode::secondsFromFrames(30000, Rate::Fps29_97), 1001.0);
    QCOMPARE(Timecode::secondsFromFrames(50, Rate::Fps25), 2.0);
}

void TestRecordTimecode::samplesSinceMidnight()
{
    QCOMPARE(Timecode::samplesSinceMidnight(25, Rate::Fps25, 48000), quint64(48000));
    QCOMPARE(Timecode::samplesSinceMidnight(30, Rate::Fps29_97, 48000), quint64(48048));
    QCOMPARE(Timecode::samplesSinceMidnight(108000, Rate::Fps30, 48000), quint64(172800000));
    // DF is 3.6 ms an hour short of the clock: 107892 frames = 3599.9964 s.
    QCOMPARE(Timecode::samplesSinceMidnight(107892, Rate::Fps29_97DF, 48000), quint64(172799828));
    QCOMPARE(Timecode::samplesSinceMidnight(24, Rate::Fps24, 96000), quint64(96000));
    for (Rate r : Timecode::allRates()) {
        for (int sr : { 44100, 48000, 96000 }) {
            for (qint64 n = 0; n < Timecode::framesPerDay(r); n += 104729) {
                const quint64 s = Timecode::samplesSinceMidnight(n, r, sr);
                QCOMPARE(Timecode::framesFromSamples(s, r, sr), n);
                // And it's the first sample of that frame.
                if (s > 0) QCOMPARE(Timecode::framesFromSamples(s - 1, r, sr), n - 1);
            }
        }
    }
}

void TestRecordTimecode::atOffset()
{
    qint64 start = 0;
    QVERIFY(Timecode::parse(QStringLiteral("01:00:00:00"), Rate::Fps25, &start));
    QCOMPARE(Timecode::at(start, 96000, 48000, Rate::Fps25), QStringLiteral("01:00:02:00"));
    QCOMPARE(Timecode::at(start, 1919, 48000, Rate::Fps25), QStringLiteral("01:00:00:00"));
    QCOMPARE(Timecode::at(start, 1920, 48000, Rate::Fps25), QStringLiteral("01:00:00:01"));
    QVERIFY(Timecode::parse(QStringLiteral("00:00:59;28"), Rate::Fps29_97DF, &start));
    // Two frames on: past the skipped ;00 / ;01.
    QCOMPARE(Timecode::at(start, 2 * 1602, 48000, Rate::Fps29_97DF), QStringLiteral("00:01:00;02"));
}

void TestRecordTimecode::ltcBitsLayout()
{
    qint64 f = 0;
    QVERIFY(Timecode::parse(QStringLiteral("12:34:56:17"), Rate::Fps25, &f));
    const auto b = LtcEncoder::frameBits(f, Rate::Fps25, 0x12345678);
    auto val = [&](int first, int n) {
        int v = 0;
        for (int i = 0; i < n; ++i) v |= b[size_t(first + i)] << i;
        return v;
    };
    QCOMPARE(val(0, 4), 7);
    QCOMPARE(val(8, 2), 1);
    QCOMPARE(val(16, 4), 6);
    QCOMPARE(val(24, 3), 5);
    QCOMPARE(val(32, 4), 4);
    QCOMPARE(val(40, 3), 3);
    QCOMPARE(val(48, 4), 2);
    QCOMPARE(val(56, 2), 1);
    QCOMPARE(val(4, 4), 8);         // user bits group 1 = low nibble
    QCOMPARE(val(60, 4), 1);
    QCOMPARE(val(64, 16), 0xBFFC);  // sync word 0011 1111 1111 1101, LSB first
    QCOMPARE(int(b[10]), 0);
    int zeros = 0;
    for (auto bit : b) zeros += bit == 0;
    QCOMPARE(zeros % 2, 0);         // polarity correction
    const auto df = LtcEncoder::frameBits(1800, Rate::Fps29_97DF);
    QCOMPARE(int(df[10]), 1);
}

void TestRecordTimecode::ltcEncodeDecode_data()
{
    QTest::addColumn<int>("rateIndex");
    QTest::addColumn<QString>("start");
    QTest::newRow("25") << int(Rate::Fps25) << QStringLiteral("10:59:58:20");
    QTest::newRow("29.97 DF across a minute") << int(Rate::Fps29_97DF) << QStringLiteral("00:00:59;20");
}

void TestRecordTimecode::ltcEncodeDecode()
{
    QFETCH(int, rateIndex);
    QFETCH(QString, start);
    const Rate rate = Rate(rateIndex);
    const int sr = 48000;
    qint64 f0 = 0;
    QVERIFY(Timecode::parse(start, rate, &f0));

    LtcEncoder enc(sr, rate, 0.5f);
    enc.setFrame(f0);
    enc.setUserBits(0xCAFEF00D);
    std::vector<float> sig(size_t(sr) * 3);
    enc.generate(sig.data(), qint64(sig.size()));

    // Decode in uneven chunks, as audio arrives.
    LtcDecoder dec(sr);
    std::vector<LtcFrame> out;
    qint64 pos = 0;
    int chunk = 37;
    while (pos < qint64(sig.size())) {
        const qint64 n = std::min<qint64>(chunk, qint64(sig.size()) - pos);
        dec.feed(sig.data() + pos, n, 1, out);
        pos += n;
        chunk = chunk * 7 % 997 + 13;
    }
    const double frameLen = sr / Timecode::fps(rate);
    const int expected = int(3.0 * Timecode::fps(rate));
    QVERIFY2(int(out.size()) >= expected - 2, qPrintable(QStringLiteral("decoded %1 of %2").arg(out.size()).arg(expected)));

    qint64 prev = -1;
    for (const auto &fr : out) {
        qint64 n = -1;
        QVERIFY2(Timecode::fromParts(fr.hours, fr.minutes, fr.seconds, fr.frames, rate, &n),
                 qPrintable(QStringLiteral("%1:%2:%3:%4").arg(fr.hours).arg(fr.minutes).arg(fr.seconds).arg(fr.frames)));
        if (prev >= 0) QCOMPARE(n, prev + 1);
        prev = n;
        QCOMPARE(fr.dropFrame, Timecode::isDropFrame(rate));
        QCOMPARE(fr.userBits, quint32(0xCAFEF00D));
        // Frame k began at k frame lengths into the signal.
        const double want = double(n - f0) * frameLen;
        QVERIFY2(std::fabs(fr.startSample - want) < 2.0,
                 qPrintable(QStringLiteral("frame %1 start %2 want %3").arg(n).arg(fr.startSample).arg(want)));
    }
    if (rate == Rate::Fps29_97DF) {
        // Crossed 00:01:00 — which reads ;02.
        bool sawMinute = false;
        for (const auto &fr : out)
            if (fr.minutes == 1 && fr.seconds == 0) {
                QVERIFY(fr.frames >= 2);
                sawMinute = true;
            }
        QVERIFY(sawMinute);
    }
}

void TestRecordTimecode::ltcAllRates()
{
    // 50 / 59.94 / 60 ride on a half-rate carrier (frame pairs).
    QCOMPARE(ltcCarrierRate(Rate::Fps59_94DF), Rate::Fps29_97DF);
    QCOMPARE(ltcCarrierRate(Rate::Fps50), Rate::Fps25);
    QCOMPARE(ltcCarrierRate(Rate::Fps24), Rate::Fps24);
    for (Rate rate : Timecode::allRates()) {
        const Rate carrier = ltcCarrierRate(rate);
        const int step = carrier == rate ? 1 : 2;
        for (int sr : { 44100, 48000, 96000 }) {
            LtcEncoder enc(sr, rate);
            const qint64 first = (123456 % Timecode::framesPerDay(rate)) / 2 * 2;
            enc.setFrame(first);
            std::vector<float> sig(size_t(sr) * 2);
            enc.generate(sig.data(), qint64(sig.size()));
            LtcDecoder dec(sr);
            std::vector<LtcFrame> out;
            dec.feed(sig.data(), qint64(sig.size()), 1, out);
            const int expected = int(2.0 * Timecode::fps(carrier));
            QVERIFY2(int(out.size()) >= expected - 2,
                     qPrintable(QStringLiteral("%1 @ %2: %3 of %4").arg(Timecode::rateLabel(rate)).arg(sr).arg(out.size()).arg(expected)));
            qint64 prev = -1;
            for (const auto &fr : out) {
                qint64 n = -1;
                QVERIFY(ltcFrameCount(fr, rate, &n));
                if (prev >= 0) QCOMPARE(n, prev + step);
                else QVERIFY(n >= first && n <= first + 2 * step);
                prev = n;
            }
        }
    }
}

void TestRecordTimecode::ltcInvertedQuiet()
{
    // A quiet, inverted, DC-offset feed (a long cable, a -20 dB line) still decodes.
    const int sr = 48000;
    LtcEncoder enc(sr, Rate::Fps30, 0.05f);
    enc.setFrame(1000);
    std::vector<float> sig(size_t(sr) * 2);
    enc.generate(sig.data(), qint64(sig.size()));
    for (auto &s : sig) s = -s + 0.004f;
    LtcDecoder dec(sr);
    std::vector<LtcFrame> out;
    dec.feed(sig.data(), qint64(sig.size()), 1, out);
    QVERIFY(out.size() >= 55);
    qint64 n = 0;
    QVERIFY(Timecode::fromParts(out.back().hours, out.back().minutes, out.back().seconds, out.back().frames, Rate::Fps30, &n));
    QVERIFY(n > 1000 && n <= 1060);
}

namespace {
std::vector<std::vector<unsigned char>> quarterFrames(int h, int m, int s, int f, int rateCode)
{
    const int v[8] = { f & 0xF, (f >> 4) & 1, s & 0xF, (s >> 4) & 3, m & 0xF, (m >> 4) & 3,
                       h & 0xF, ((h >> 4) & 1) | (rateCode << 1) };
    std::vector<std::vector<unsigned char>> out;
    for (int p = 0; p < 8; ++p) out.push_back({ 0xF1, (unsigned char)((p << 4) | v[p]) });
    return out;
}
} // namespace

void TestRecordTimecode::mtcQuarterFrames()
{
    MtcDecoder d;
    const auto qf = quarterFrames(21, 34, 56, 23, 1);
    for (int p = 0; p < 7; ++p) QVERIFY(!d.feed(qf[size_t(p)].data(), 2));
    const auto t = d.feed(qf[7].data(), 2);
    QVERIFY(t.has_value());
    QCOMPARE(t->hours, 21);
    QCOMPARE(t->minutes, 34);
    QCOMPARE(t->seconds, 56);
    QCOMPARE(t->frames, 23);
    QCOMPARE(t->rateCode, 1);
    QVERIFY(t->quarterFrame);
    QCOMPARE(MtcDecoder::rateFromCode(1), Rate::Fps25);
    QCOMPARE(MtcDecoder::rateFromCode(2), Rate::Fps29_97DF);
    qint64 now = 0;
    QVERIFY(MtcDecoder::currentFrames(*t, Rate::Fps25, &now));
    qint64 base = 0;
    QVERIFY(Timecode::parse(QStringLiteral("21:34:56:23"), Rate::Fps25, &base));
    QCOMPARE(now, base + 2);    // the time of piece 0, two frames ago

    // A second full cycle reports again.
    const auto qf2 = quarterFrames(21, 34, 57, 0, 1);
    std::optional<MtcTime> t2;
    for (const auto &m : qf2) t2 = d.feed(m.data(), 2);
    QVERIFY(t2.has_value());
    QCOMPARE(t2->seconds, 57);
    QCOMPARE(t2->frames, 0);
}

void TestRecordTimecode::mtcOutOfOrder()
{
    MtcDecoder d;
    auto qf = quarterFrames(1, 2, 3, 4, 3);
    std::swap(qf[3], qf[4]);
    std::optional<MtcTime> t;
    for (const auto &m : qf) t = d.feed(m.data(), 2);
    QVERIFY(!t.has_value());
    // Starting mid-cycle: nothing until a full 0..7 run.
    MtcDecoder d2;
    const auto good = quarterFrames(1, 2, 3, 4, 3);
    for (int p = 4; p < 8; ++p) QVERIFY(!d2.feed(good[size_t(p)].data(), 2));
    for (int p = 0; p < 7; ++p) QVERIFY(!d2.feed(good[size_t(p)].data(), 2));
    QVERIFY(d2.feed(good[7].data(), 2).has_value());
}

void TestRecordTimecode::mtcFullFrame()
{
    MtcDecoder d;
    const unsigned char msg[] = { 0xF0, 0x7F, 0x7F, 0x01, 0x01, (unsigned char)((2 << 5) | 13), 59, 58, 29, 0xF7 };
    const auto t = d.feed(msg, sizeof msg);
    QVERIFY(t.has_value());
    QCOMPARE(t->hours, 13);
    QCOMPARE(t->minutes, 59);
    QCOMPARE(t->seconds, 58);
    QCOMPARE(t->frames, 29);
    QCOMPARE(t->rateCode, 2);
    QVERIFY(!t->quarterFrame);
    qint64 f = 0;
    QVERIFY(MtcDecoder::currentFrames(*t, Rate::Fps29_97DF, &f));
    QCOMPARE(Timecode::format(f, Rate::Fps29_97DF), QStringLiteral("13:59:58;29"));
    // Not MTC.
    const unsigned char other[] = { 0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7 };
    QVERIFY(!d.feed(other, sizeof other).has_value());
    const unsigned char note[] = { 0x90, 60, 100 };
    QVERIFY(!d.feed(note, sizeof note).has_value());
}

void TestRecordTimecode::mtcInputLatest()
{
    MtcInput in;
    MtcTime t;
    qint64 at = 0;
    QVERIFY(!in.latest(&t, &at));
    QVERIFY(!in.locked(steadyNowNs()));
    const qint64 now = steadyNowNs();
    for (const auto &m : quarterFrames(5, 6, 7, 8, 3)) in.feedForTesting(m.data(), m.size(), now);
    QVERIFY(in.latest(&t, &at));
    QCOMPARE(at, now);
    QCOMPARE(t.minutes, 6);
    QVERIFY(in.locked(now + 100'000'000));
    QVERIFY(!in.locked(now + 900'000'000));
}

QTEST_GUILESS_MAIN(TestRecordTimecode)
#include "test_record_timecode.moc"
