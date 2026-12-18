#pragma once

// SMPTE timecode math — see docs/dev/show-recorder.md. Pure, unit-tested.

#include <QList>
#include <QString>
#include <QtGlobal>

namespace quewi::record {

class Timecode {
public:
    enum class Rate { Fps23_976, Fps24, Fps25, Fps29_97, Fps29_97DF, Fps30, Fps50, Fps59_94, Fps59_94DF, Fps60 };

    static double  fps(Rate r);                 // 30000/1001 for 29.97 …
    static int     nominalFps(Rate r);          // 24, 25, 30, 50, 60
    static bool    isDropFrame(Rate r);
    static QString rateLabel(Rate r);           // "29.97 DF"
    static QString ixmlRate(Rate r);            // "30000/1001"
    static QString ixmlFlag(Rate r);            // "DF" / "NDF"
    static QList<Rate> allRates();

    // Frame count since 00:00:00:00 ↔ "HH:MM:SS:FF" (";" before FF when DF).
    static QString format(qint64 frames, Rate r);
    static bool    parse(const QString &tc, Rate r, qint64 *frames);
    // Real seconds since midnight ↔ frames (wall-clock; DF-aware).
    static qint64  framesFromSeconds(double seconds, Rate r);
    static double  secondsFromFrames(qint64 frames, Rate r);
    // Samples since midnight (bext TimeReference) for a timecode.
    static quint64 samplesSinceMidnight(qint64 frames, Rate r, int sampleRate);
    // The timecode `sampleOffset` samples after a start of `startFrames`.
    static QString at(qint64 startFrames, qint64 sampleOffset, int sampleRate, Rate r);

    // ── Added by the engine (not part of the original contract) ─────────
    // Exact rate as a fraction: fps = rateNum / rateDen (30000/1001 …).
    static qint64  rateNum(Rate r);
    static qint64  rateDen(Rate r);
    // Frames in 24 hours at this rate (the wrap point).
    static qint64  framesPerDay(Rate r);
    // Label fields ↔ frame count. fromParts fails on out-of-range fields and
    // on the labels drop-frame skips (frames 0/1 — 0..3 at 59.94 — of every
    // minute that isn't a multiple of ten).
    static bool    fromParts(int h, int m, int s, int f, Rate r, qint64 *frames);
    static void    toParts(qint64 frames, Rate r, int *h, int *m, int *s, int *f);
    // Samples since midnight → the frame running at that sample (floor).
    static qint64  framesFromSamples(quint64 samples, Rate r, int sampleRate);
    // Settings / json key ("29.97 DF" etc. — the rateLabel) back to a rate.
    static bool    rateFromLabel(const QString &label, Rate *r);
};

} // namespace quewi::record
