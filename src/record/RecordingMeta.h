#pragma once

// Everything known about one take, and every way it's written down: bext,
// iXML, LIST-INFO, the cue points, and the sidecars (.quewirec JSON, .csv
// markers, .txt cue log). See docs/dev/show-recorder.md.

#include "record/BwfFile.h"
#include "record/ShowRecorder.h"
#include "record/Timecode.h"

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace quewi::record {

struct DropoutEvent {
    qint64  sample = 0;         // where in the file
    qint64  frames = 0;         // how much was lost (filled with silence for "overflow")
    QString kind;               // "overflow" (the disk fell behind) / "gap" (the device stalled)
};

struct TakeMeta {
    QString wavPath;
    int     take = 1;

    QByteArray deviceId;
    QString deviceName;
    int     sampleRate = 48000;
    SampleFormat format = SampleFormat::Pcm24;
    QVector<int> channels;          // device channels, 1-based, file order
    QStringList channelNames;       // resolved ("Ch 3" when blank)
    RecordingInfo info;

    TimecodeSource tcChosen = TimecodeSource::TimeOfDay;
    TimecodeSource tcUsed = TimecodeSource::TimeOfDay;   // after any fallback
    Timecode::Rate tcRate = Timecode::Rate::Fps30;
    QString freeRunStart;
    int     ltcChannel = 0;
    QString mtcPort;
    QString tcNote;                 // e.g. why it fell back
    quint64 timeReference = 0;      // samples since midnight at the first sample

    QDateTime startUtc;
    QDateTime startLocal;

    qint64  frames = 0;
    qint64  dataBytes = 0;
    QVector<Marker> markers;
    QVector<DropoutEvent> dropouts;
    qint64  freeAtStart = -1;
    qint64  freeAtEnd = -1;

    QString quewiVersion;
    QString endReason;
    bool    finalized = false;
    bool    recovered = false;

    QString fileUid;
    QString familyUid;
    QString originatorReference;
    QByteArray umid;                // 32 bytes
    QString codingHistory;
    QStringList log;                // notable events, oldest first
    // RecorderSettings::alsoPerChannelFiles: the mono files written beside the
    // take (file names, in the take's folder), one per channel in file order.
    QStringList channelFiles;

    double seconds() const { return sampleRate > 0 ? double(frames) / sampleRate : 0.0; }
};

namespace meta {

QString sourceKey(TimecodeSource s);                    // "timeOfDay" / "freeRun" / "ltc" / "mtc"
bool    sourceFromKey(const QString &k, TimecodeSource *s);
QString sourceLabel(TimecodeSource s);                  // "time of day", "LTC" …
QString formatKey(SampleFormat f);                      // "pcm24" / "float32"
SampleFormat formatFromKey(const QString &k);

QString startTimecode(const TakeMeta &t);
QString timecodeAt(const TakeMeta &t, qint64 sample);
// What a marker shows: its name, or "Q 23 · Defying Gravity" for a GO.
QString markerName(const Marker &m);

// Fresh ids for a take.
QByteArray makeUmid();
QString makeUid();                                      // 32 hex chars

BextData bext(const TakeMeta &t);
QByteArray ixml(const TakeMeta &t);
InfoList infoChunk(const TakeMeta &t);
QVector<CuePoint> cuePoints(const TakeMeta &t);

QJsonObject toJson(const TakeMeta &t);
bool fromJson(const QJsonObject &o, TakeMeta *t);
QByteArray csv(const TakeMeta &t);
QByteArray cueLog(const TakeMeta &t);

QString sidecarPath(const QString &wavPath, const QString &ext);   // ext "quewirec" / "csv" / "txt"
// Keys the sidecar has that toJson() doesn't write (phase 2's "mix") are kept.
bool writeJson(const TakeMeta &t, QString *error);

// File-name safe on every OS ("<>:\"/\\|?*" and control characters → "-").
QString fileSafe(const QString &s);
// "<take> - <nn> <name>.wav" next to the take: channel `index` (0-based, file
// order) as its own mono file (alsoPerChannelFiles; stem exports use it too).
QString channelFilePath(const QString &takeWavPath, int index, const QString &name);
// The take's metadata as it describes channel `index` alone, in `path`.
TakeMeta channelFileMeta(const TakeMeta &t, int index, const QString &path);
bool writeSidecars(const TakeMeta &t, QString *error);   // json + csv + txt

} // namespace meta
} // namespace quewi::record
