#include "record/Timecode.h"

#include <QList>
#include <QRegularExpression>

#include <cmath>

namespace quewi::record {

namespace {
// Frames skipped per minute by drop-frame counting (0 = not drop-frame).
int dropPerMinute(Timecode::Rate r)
{
    switch (r) {
    case Timecode::Rate::Fps29_97DF: return 2;
    case Timecode::Rate::Fps59_94DF: return 4;
    default: return 0;
    }
}
} // namespace

qint64 Timecode::rateNum(Rate r)
{
    switch (r) {
    case Rate::Fps23_976:  return 24000;
    case Rate::Fps24:      return 24;
    case Rate::Fps25:      return 25;
    case Rate::Fps29_97:
    case Rate::Fps29_97DF: return 30000;
    case Rate::Fps30:      return 30;
    case Rate::Fps50:      return 50;
    case Rate::Fps59_94:
    case Rate::Fps59_94DF: return 60000;
    case Rate::Fps60:      return 60;
    }
    return 30;
}

qint64 Timecode::rateDen(Rate r)
{
    switch (r) {
    case Rate::Fps23_976:
    case Rate::Fps29_97:
    case Rate::Fps29_97DF:
    case Rate::Fps59_94:
    case Rate::Fps59_94DF: return 1001;
    default:               return 1;
    }
}

double Timecode::fps(Rate r) { return double(rateNum(r)) / double(rateDen(r)); }

int Timecode::nominalFps(Rate r)
{
    switch (r) {
    case Rate::Fps23_976:
    case Rate::Fps24:      return 24;
    case Rate::Fps25:      return 25;
    case Rate::Fps29_97:
    case Rate::Fps29_97DF:
    case Rate::Fps30:      return 30;
    case Rate::Fps50:      return 50;
    case Rate::Fps59_94:
    case Rate::Fps59_94DF:
    case Rate::Fps60:      return 60;
    }
    return 30;
}

bool Timecode::isDropFrame(Rate r) { return dropPerMinute(r) != 0; }

QString Timecode::rateLabel(Rate r)
{
    switch (r) {
    case Rate::Fps23_976:  return QStringLiteral("23.976");
    case Rate::Fps24:      return QStringLiteral("24");
    case Rate::Fps25:      return QStringLiteral("25");
    case Rate::Fps29_97:   return QStringLiteral("29.97");
    case Rate::Fps29_97DF: return QStringLiteral("29.97 DF");
    case Rate::Fps30:      return QStringLiteral("30");
    case Rate::Fps50:      return QStringLiteral("50");
    case Rate::Fps59_94:   return QStringLiteral("59.94");
    case Rate::Fps59_94DF: return QStringLiteral("59.94 DF");
    case Rate::Fps60:      return QStringLiteral("60");
    }
    return {};
}

QString Timecode::ixmlRate(Rate r)
{
    return QStringLiteral("%1/%2").arg(rateNum(r)).arg(rateDen(r));
}

QString Timecode::ixmlFlag(Rate r) { return isDropFrame(r) ? QStringLiteral("DF") : QStringLiteral("NDF"); }

QList<Timecode::Rate> Timecode::allRates()
{
    return { Rate::Fps23_976, Rate::Fps24, Rate::Fps25, Rate::Fps29_97, Rate::Fps29_97DF,
             Rate::Fps30, Rate::Fps50, Rate::Fps59_94, Rate::Fps59_94DF, Rate::Fps60 };
}

bool Timecode::rateFromLabel(const QString &label, Rate *r)
{
    const QString l = label.trimmed();
    for (Rate x : allRates()) {
        if (rateLabel(x).compare(l, Qt::CaseInsensitive) == 0) {
            if (r) *r = x;
            return true;
        }
    }
    return false;
}

qint64 Timecode::framesPerDay(Rate r)
{
    const int nom = nominalFps(r);
    const int d = dropPerMinute(r);
    // Per ten minutes: 10 minutes of nominal frames, minus the drop on 9 of them.
    const qint64 per10 = qint64(nom) * 600 - qint64(d) * 9;
    return per10 * 6 * 24;
}

bool Timecode::fromParts(int h, int m, int s, int f, Rate r, qint64 *frames)
{
    const int nom = nominalFps(r);
    if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59 || f < 0 || f >= nom)
        return false;
    const int d = dropPerMinute(r);
    if (d && s == 0 && (m % 10) != 0 && f < d)
        return false;   // a label drop-frame never uses
    const qint64 totalMinutes = qint64(h) * 60 + m;
    qint64 n = (qint64(h) * 3600 + qint64(m) * 60 + s) * nom + f;
    n -= qint64(d) * (totalMinutes - totalMinutes / 10);
    if (frames) *frames = n;
    return true;
}

void Timecode::toParts(qint64 frames, Rate r, int *h, int *m, int *s, int *f)
{
    const qint64 day = framesPerDay(r);
    frames %= day;
    if (frames < 0) frames += day;
    const int nom = nominalFps(r);
    const int d = dropPerMinute(r);
    if (d) {
        const qint64 per10 = qint64(nom) * 600 - qint64(d) * 9;
        const qint64 perMin = qint64(nom) * 60 - d;
        const qint64 tens = frames / per10;
        const qint64 rem = frames % per10;
        frames += qint64(d) * 9 * tens;
        if (rem > d)
            frames += qint64(d) * ((rem - d) / perMin);
    }
    const qint64 fr = frames % nom;
    const qint64 totalSec = frames / nom;
    if (f) *f = int(fr);
    if (s) *s = int(totalSec % 60);
    if (m) *m = int((totalSec / 60) % 60);
    if (h) *h = int((totalSec / 3600) % 24);
}

QString Timecode::format(qint64 frames, Rate r)
{
    int h = 0, m = 0, s = 0, f = 0;
    toParts(frames, r, &h, &m, &s, &f);
    return QStringLiteral("%1:%2:%3%4%5")
        .arg(h, 2, 10, QLatin1Char('0'))
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'))
        .arg(isDropFrame(r) ? QLatin1Char(';') : QLatin1Char(':'))
        .arg(f, 2, 10, QLatin1Char('0'));
}

bool Timecode::parse(const QString &tc, Rate r, qint64 *frames)
{
    static const QRegularExpression re(
        QStringLiteral("^\\s*(\\d{1,2})[:;.](\\d{1,2})[:;.](\\d{1,2})[:;.,](\\d{1,2})\\s*$"));
    const auto mt = re.match(tc);
    if (!mt.hasMatch()) return false;
    return fromParts(mt.captured(1).toInt(), mt.captured(2).toInt(), mt.captured(3).toInt(),
                     mt.captured(4).toInt(), r, frames);
}

qint64 Timecode::framesFromSeconds(double seconds, Rate r)
{
    return qint64(std::floor(seconds * double(rateNum(r)) / double(rateDen(r)) + 1e-9));
}

double Timecode::secondsFromFrames(qint64 frames, Rate r)
{
    return double(frames) * double(rateDen(r)) / double(rateNum(r));
}

quint64 Timecode::samplesSinceMidnight(qint64 frames, Rate r, int sampleRate)
{
    if (frames < 0) frames = 0;
    // Ceil, so framesFromSamples(samplesSinceMidnight(n)) == n exactly.
    const qint64 num = rateNum(r);
    const qint64 x = frames * qint64(sampleRate) * rateDen(r);
    return quint64((x + num - 1) / num);
}

qint64 Timecode::framesFromSamples(quint64 samples, Rate r, int sampleRate)
{
    if (sampleRate <= 0) return 0;
    return qint64(samples) * rateNum(r) / (rateDen(r) * qint64(sampleRate));
}

QString Timecode::at(qint64 startFrames, qint64 sampleOffset, int sampleRate, Rate r)
{
    if (sampleRate <= 0) return format(startFrames, r);
    const qint64 add = sampleOffset * rateNum(r) / (rateDen(r) * qint64(sampleRate));
    return format(startFrames + add, r);
}

} // namespace quewi::record
