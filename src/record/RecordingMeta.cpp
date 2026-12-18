#include "record/RecordingMeta.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QUuid>
#include <QXmlStreamWriter>

namespace quewi::record::meta {

// ─── Small helpers ────────────────────────────────────────────────────────

QString sourceKey(TimecodeSource s)
{
    switch (s) {
    case TimecodeSource::TimeOfDay: return QStringLiteral("timeOfDay");
    case TimecodeSource::FreeRun:   return QStringLiteral("freeRun");
    case TimecodeSource::Ltc:       return QStringLiteral("ltc");
    case TimecodeSource::Mtc:       return QStringLiteral("mtc");
    }
    return QStringLiteral("timeOfDay");
}

bool sourceFromKey(const QString &k, TimecodeSource *s)
{
    for (auto x : { TimecodeSource::TimeOfDay, TimecodeSource::FreeRun, TimecodeSource::Ltc, TimecodeSource::Mtc }) {
        if (sourceKey(x).compare(k, Qt::CaseInsensitive) == 0) {
            if (s) *s = x;
            return true;
        }
    }
    return false;
}

QString sourceLabel(TimecodeSource s)
{
    switch (s) {
    case TimecodeSource::TimeOfDay: return QStringLiteral("time of day");
    case TimecodeSource::FreeRun:   return QStringLiteral("free run");
    case TimecodeSource::Ltc:       return QStringLiteral("LTC");
    case TimecodeSource::Mtc:       return QStringLiteral("MTC");
    }
    return {};
}

QString formatKey(SampleFormat f) { return f == SampleFormat::Float32 ? QStringLiteral("float32") : QStringLiteral("pcm24"); }

SampleFormat formatFromKey(const QString &k)
{
    return k.compare(QLatin1String("float32"), Qt::CaseInsensitive) == 0 ? SampleFormat::Float32 : SampleFormat::Pcm24;
}

QString timecodeAt(const TakeMeta &t, qint64 sample)
{
    const qint64 f = Timecode::framesFromSamples(t.timeReference + quint64(qMax<qint64>(0, sample)), t.tcRate, t.sampleRate);
    return Timecode::format(f, t.tcRate);
}

QString startTimecode(const TakeMeta &t) { return timecodeAt(t, 0); }

QString markerName(const Marker &m)
{
    if (!m.name.isEmpty()) return m.name;
    if (m.kind == QLatin1String("go")) {
        QString s = m.cueNumber.isEmpty() ? QStringLiteral("GO") : QStringLiteral("Q %1").arg(m.cueNumber);
        if (!m.cueName.isEmpty()) s += QStringLiteral(" · ") + m.cueName;
        return s;
    }
    if (m.kind == QLatin1String("panic")) return QStringLiteral("Panic");
    if (m.kind == QLatin1String("fadeAll")) return QStringLiteral("Fade All");
    if (m.kind == QLatin1String("stop")) return QStringLiteral("Stop");
    if (m.kind == QLatin1String("manual")) return QStringLiteral("Marker");
    return m.kind;
}

QByteArray makeUmid()
{
    // SMPTE 330M basic UMID: universal label (12) · length 0x13 · instance
    // number (3) · material number (16, here a random UUID).
    QByteArray u = QByteArray::fromHex("060A2B340101010501010220");
    u.append(char(0x13));
    u.append(QByteArray(3, '\0'));
    u.append(QUuid::createUuid().toRfc4122());
    return u;
}

QString makeUid()
{
    return QUuid::createUuid().toString(QUuid::Id128).toUpper();
}

namespace {
QString joinNonEmpty(const QStringList &parts, const QString &sep)
{
    QStringList p;
    for (const auto &s : parts)
        if (!s.trimmed().isEmpty()) p << s.trimmed();
    return p.join(sep);
}

QString csvField(const QString &s)
{
    if (s.contains(QLatin1Char(',')) || s.contains(QLatin1Char('"')) || s.contains(QLatin1Char('\n'))) {
        QString q = s;
        q.replace(QLatin1String("\""), QLatin1String("\"\""));
        return QLatin1Char('"') + q + QLatin1Char('"');
    }
    return s;
}

QString cueLogLine(const Marker &m)
{
    QString line = m.timecode + QStringLiteral("  ");
    if (m.kind == QLatin1String("go")) {
        line += m.cueNumber.isEmpty() ? QStringLiteral("GO") : QStringLiteral("Q %1").arg(m.cueNumber);
        QString n = m.cueName;
        if (n.isEmpty() && m.name != QStringLiteral("Q %1").arg(m.cueNumber) && m.name != QLatin1String("GO"))
            n = m.name;
        if (!n.isEmpty()) line += QStringLiteral("  ") + n;
        if (!m.cueList.isEmpty()) line += QStringLiteral("  [%1]").arg(m.cueList);
    } else {
        line += m.kind.toUpper() + QStringLiteral("  ") + markerName(m);
    }
    if (!m.who.isEmpty()) line += QStringLiteral("  (%1)").arg(m.who);
    return line;
}

QString userText(const TakeMeta &t)
{
    QStringList u;
    if (!t.info.engineer.isEmpty()) u << QStringLiteral("Engineer: %1").arg(t.info.engineer);
    if (!t.info.console.isEmpty()) u << QStringLiteral("Console: %1").arg(t.info.console);
    if (!t.deviceName.isEmpty()) u << QStringLiteral("Input device: %1").arg(t.deviceName);
    u << QStringLiteral("Recorded by: quewi %1").arg(t.quewiVersion);
    u << QStringLiteral("Timecode: %1 at %2, starts %3").arg(sourceLabel(t.tcUsed), Timecode::rateLabel(t.tcRate), startTimecode(t));
    if (!t.tcNote.isEmpty()) u << t.tcNote;
    if (!t.dropouts.isEmpty()) u << QStringLiteral("Dropouts: %1").arg(t.dropouts.size());
    if (!t.markers.isEmpty()) {
        u << QStringLiteral("Cue log:");
        for (const auto &m : t.markers) u << cueLogLine(m);
    }
    return u.join(QLatin1Char('\n'));
}
} // namespace

// ─── bext / iXML / INFO / cue ─────────────────────────────────────────────

BextData bext(const TakeMeta &t)
{
    BextData b;
    b.description = joinNonEmpty({ t.info.show, t.info.venue, t.info.performance }, QStringLiteral(" · "));
    if (b.description.isEmpty()) b.description = QFileInfo(t.wavPath).completeBaseName();
    b.originator = QStringLiteral("quewi");
    b.originatorReference = t.originatorReference;
    b.originationDate = t.startLocal.toString(QStringLiteral("yyyy-MM-dd"));
    b.originationTime = t.startLocal.toString(QStringLiteral("hh:mm:ss"));
    b.timeReference = t.timeReference;
    b.version = 2;
    b.umid = t.umid;
    b.codingHistory = t.codingHistory;
    return b;
}

QByteArray ixml(const TakeMeta &t)
{
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.setAutoFormatting(true);
    w.writeStartDocument();
    w.writeStartElement(QStringLiteral("BWFXML"));
    w.writeTextElement(QStringLiteral("IXML_VERSION"), QStringLiteral("2.10"));
    w.writeTextElement(QStringLiteral("PROJECT"), t.info.show);
    w.writeTextElement(QStringLiteral("SCENE"), t.info.performance);
    w.writeTextElement(QStringLiteral("TAKE"), QString::number(t.take));
    w.writeTextElement(QStringLiteral("TAPE"), t.startLocal.toString(QStringLiteral("yyMMdd")));
    w.writeTextElement(QStringLiteral("CIRCLED"), QStringLiteral("FALSE"));
    w.writeTextElement(QStringLiteral("FILE_UID"), t.fileUid);
    w.writeTextElement(QStringLiteral("NOTE"), t.info.notes);

    const QString rate = Timecode::ixmlRate(t.tcRate);
    const QString sr = QString::number(t.sampleRate);
    w.writeStartElement(QStringLiteral("SPEED"));
    w.writeTextElement(QStringLiteral("NOTE"), QStringLiteral("Timecode from %1").arg(sourceLabel(t.tcUsed)));
    w.writeTextElement(QStringLiteral("MASTER_SPEED"), rate);
    w.writeTextElement(QStringLiteral("CURRENT_SPEED"), rate);
    w.writeTextElement(QStringLiteral("TIMECODE_RATE"), rate);
    w.writeTextElement(QStringLiteral("TIMECODE_FLAG"), Timecode::ixmlFlag(t.tcRate));
    w.writeTextElement(QStringLiteral("FILE_SAMPLE_RATE"), sr);
    w.writeTextElement(QStringLiteral("AUDIO_BIT_DEPTH"), t.format == SampleFormat::Float32 ? QStringLiteral("32") : QStringLiteral("24"));
    w.writeTextElement(QStringLiteral("DIGITIZER_SAMPLE_RATE"), sr);
    w.writeTextElement(QStringLiteral("TIMESTAMP_SAMPLE_RATE"), sr);
    w.writeTextElement(QStringLiteral("TIMESTAMP_SAMPLES_SINCE_MIDNIGHT_HI"), QString::number(quint32(t.timeReference >> 32)));
    w.writeTextElement(QStringLiteral("TIMESTAMP_SAMPLES_SINCE_MIDNIGHT_LO"), QString::number(quint32(t.timeReference & 0xFFFFFFFFu)));
    w.writeEndElement();

    w.writeStartElement(QStringLiteral("TRACK_LIST"));
    w.writeTextElement(QStringLiteral("TRACK_COUNT"), QString::number(t.channels.size()));
    for (int i = 0; i < t.channels.size(); ++i) {
        w.writeStartElement(QStringLiteral("TRACK"));
        w.writeTextElement(QStringLiteral("CHANNEL_INDEX"), QString::number(t.channels[i]));
        w.writeTextElement(QStringLiteral("INTERLEAVE_INDEX"), QString::number(i + 1));
        w.writeTextElement(QStringLiteral("NAME"), t.channelNames.value(i));
        w.writeTextElement(QStringLiteral("FUNCTION"), QString());
        w.writeEndElement();
    }
    w.writeEndElement();

    w.writeStartElement(QStringLiteral("HISTORY"));
    w.writeTextElement(QStringLiteral("ORIGINAL_FILENAME"), QFileInfo(t.wavPath).fileName());
    w.writeEndElement();

    w.writeStartElement(QStringLiteral("FILE_SET"));
    w.writeTextElement(QStringLiteral("TOTAL_FILES"), QStringLiteral("1"));
    w.writeTextElement(QStringLiteral("FAMILY_UID"), t.familyUid);
    w.writeTextElement(QStringLiteral("FILE_SET_INDEX"), QStringLiteral("A"));
    w.writeEndElement();

    w.writeStartElement(QStringLiteral("LOCATION"));
    w.writeTextElement(QStringLiteral("LOCATION_NAME"), t.info.venue);
    w.writeEndElement();

    w.writeTextElement(QStringLiteral("USER"), userText(t));
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

InfoList infoChunk(const TakeMeta &t)
{
    InfoList l;
    l.append({ "INAM", QFileInfo(t.wavPath).completeBaseName() });
    l.append({ "IPRD", t.info.show });
    l.append({ "IART", t.info.engineer });
    l.append({ "IENG", t.info.engineer });
    l.append({ "ICMT", t.info.notes });
    l.append({ "ICRD", t.startLocal.toString(QStringLiteral("yyyy-MM-dd")) });
    l.append({ "ISFT", QStringLiteral("quewi %1").arg(t.quewiVersion) });
    l.append({ "ISBJ", joinNonEmpty({ t.info.venue, t.info.performance }, QStringLiteral(" · ")) });
    l.append({ "ISRF", joinNonEmpty({ t.info.console, t.deviceName }, QStringLiteral(" · ")) });
    return l;
}

QVector<CuePoint> cuePoints(const TakeMeta &t)
{
    QVector<CuePoint> out;
    quint32 id = 1;
    for (const auto &m : t.markers) {
        CuePoint c;
        c.id = id++;
        c.sample = quint32(qBound<qint64>(0, m.sample, 0xFFFFFFFFLL));
        c.label = markerName(m);
        c.note = joinNonEmpty({ m.timecode, m.cueList, m.who }, QStringLiteral(" · "));
        out.append(c);
    }
    return out;
}

// ─── JSON ─────────────────────────────────────────────────────────────────

namespace {
QJsonObject markerJson(const Marker &m)
{
    return QJsonObject{
        { QStringLiteral("sample"), double(m.sample) },
        { QStringLiteral("seconds"), m.seconds },
        { QStringLiteral("timecode"), m.timecode },
        { QStringLiteral("kind"), m.kind },
        { QStringLiteral("name"), markerName(m) },
        { QStringLiteral("cueNumber"), m.cueNumber },
        { QStringLiteral("cueName"), m.cueName },
        { QStringLiteral("cueList"), m.cueList },
        { QStringLiteral("who"), m.who },
    };
}

Marker markerFromJson(const QJsonObject &o)
{
    Marker m;
    m.sample = qint64(o.value(QStringLiteral("sample")).toDouble());
    m.seconds = o.value(QStringLiteral("seconds")).toDouble();
    m.timecode = o.value(QStringLiteral("timecode")).toString();
    m.kind = o.value(QStringLiteral("kind")).toString();
    m.name = o.value(QStringLiteral("name")).toString();
    m.cueNumber = o.value(QStringLiteral("cueNumber")).toString();
    m.cueName = o.value(QStringLiteral("cueName")).toString();
    m.cueList = o.value(QStringLiteral("cueList")).toString();
    m.who = o.value(QStringLiteral("who")).toString();
    return m;
}
} // namespace

QJsonObject toJson(const TakeMeta &t)
{
    QJsonArray chans, names, markers, drops, log;
    for (int c : t.channels) chans.append(c);
    for (const auto &n : t.channelNames) names.append(n);
    for (const auto &m : t.markers) markers.append(markerJson(m));
    for (const auto &d : t.dropouts)
        drops.append(QJsonObject{ { QStringLiteral("sample"), double(d.sample) },
                                  { QStringLiteral("seconds"), t.sampleRate > 0 ? double(d.sample) / t.sampleRate : 0.0 },
                                  { QStringLiteral("frames"), double(d.frames) },
                                  { QStringLiteral("kind"), d.kind } });
    for (const auto &l : t.log) log.append(l);

    QJsonObject o;
    o[QStringLiteral("format")] = QStringLiteral("quewirec");
    o[QStringLiteral("version")] = 1;
    o[QStringLiteral("finalized")] = t.finalized;
    o[QStringLiteral("recovered")] = t.recovered;
    o[QStringLiteral("file")] = QFileInfo(t.wavPath).fileName();
    o[QStringLiteral("path")] = t.wavPath;
    o[QStringLiteral("take")] = t.take;
    o[QStringLiteral("quewiVersion")] = t.quewiVersion;
    o[QStringLiteral("endReason")] = t.endReason;

    o[QStringLiteral("audio")] = QJsonObject{
        { QStringLiteral("deviceId"), QString::fromLatin1(t.deviceId.toBase64()) },
        { QStringLiteral("device"), t.deviceName },
        { QStringLiteral("sampleRate"), t.sampleRate },
        { QStringLiteral("format"), formatKey(t.format) },
        { QStringLiteral("bitDepth"), t.format == SampleFormat::Float32 ? 32 : 24 },
        { QStringLiteral("channelCount"), int(t.channels.size()) },
        { QStringLiteral("channels"), chans },
        { QStringLiteral("channelNames"), names },
        { QStringLiteral("frames"), double(t.frames) },
        { QStringLiteral("bytes"), double(t.dataBytes) },
        { QStringLiteral("seconds"), t.seconds() },
    };
    o[QStringLiteral("info")] = QJsonObject{
        { QStringLiteral("show"), t.info.show },
        { QStringLiteral("venue"), t.info.venue },
        { QStringLiteral("performance"), t.info.performance },
        { QStringLiteral("engineer"), t.info.engineer },
        { QStringLiteral("console"), t.info.console },
        { QStringLiteral("notes"), t.info.notes },
    };
    o[QStringLiteral("start")] = QJsonObject{
        { QStringLiteral("utc"), t.startUtc.toString(Qt::ISODateWithMs) },
        { QStringLiteral("local"), t.startLocal.toString(Qt::ISODateWithMs) },
        { QStringLiteral("utcOffsetSeconds"), t.startLocal.offsetFromUtc() },
        { QStringLiteral("timecode"), startTimecode(t) },
    };
    o[QStringLiteral("timecode")] = QJsonObject{
        { QStringLiteral("source"), sourceKey(t.tcChosen) },
        { QStringLiteral("used"), sourceKey(t.tcUsed) },
        { QStringLiteral("rate"), Timecode::rateLabel(t.tcRate) },
        { QStringLiteral("fps"), Timecode::fps(t.tcRate) },
        { QStringLiteral("dropFrame"), Timecode::isDropFrame(t.tcRate) },
        { QStringLiteral("start"), startTimecode(t) },
        { QStringLiteral("timeReferenceSamples"), QString::number(t.timeReference) },
        { QStringLiteral("freeRunStart"), t.freeRunStart },
        { QStringLiteral("ltcChannel"), t.ltcChannel },
        { QStringLiteral("mtcPort"), t.mtcPort },
        { QStringLiteral("note"), t.tcNote },
    };
    o[QStringLiteral("ids")] = QJsonObject{
        { QStringLiteral("fileUid"), t.fileUid },
        { QStringLiteral("familyUid"), t.familyUid },
        { QStringLiteral("originatorReference"), t.originatorReference },
        { QStringLiteral("umid"), QString::fromLatin1(t.umid.toHex()) },
        { QStringLiteral("codingHistory"), t.codingHistory },
    };
    o[QStringLiteral("disk")] = QJsonObject{
        { QStringLiteral("folder"), QFileInfo(t.wavPath).absolutePath() },
        { QStringLiteral("freeAtStart"), double(t.freeAtStart) },
        { QStringLiteral("freeAtEnd"), double(t.freeAtEnd) },
    };
    o[QStringLiteral("markers")] = markers;
    o[QStringLiteral("dropouts")] = drops;
    o[QStringLiteral("log")] = log;
    if (!t.channelFiles.isEmpty()) {
        QJsonArray files;
        for (const auto &f : t.channelFiles) files.append(f);
        o[QStringLiteral("channelFiles")] = files;
    }
    return o;
}

bool fromJson(const QJsonObject &o, TakeMeta *t)
{
    if (!t || o.value(QStringLiteral("format")).toString() != QLatin1String("quewirec")) return false;
    TakeMeta m;
    m.finalized = o.value(QStringLiteral("finalized")).toBool();
    m.recovered = o.value(QStringLiteral("recovered")).toBool();
    m.wavPath = o.value(QStringLiteral("path")).toString();
    m.take = o.value(QStringLiteral("take")).toInt(1);
    m.quewiVersion = o.value(QStringLiteral("quewiVersion")).toString();
    m.endReason = o.value(QStringLiteral("endReason")).toString();

    const auto a = o.value(QStringLiteral("audio")).toObject();
    m.deviceId = QByteArray::fromBase64(a.value(QStringLiteral("deviceId")).toString().toLatin1());
    m.deviceName = a.value(QStringLiteral("device")).toString();
    m.sampleRate = a.value(QStringLiteral("sampleRate")).toInt(48000);
    m.format = formatFromKey(a.value(QStringLiteral("format")).toString());
    for (const auto &v : a.value(QStringLiteral("channels")).toArray()) m.channels << v.toInt();
    for (const auto &v : a.value(QStringLiteral("channelNames")).toArray()) m.channelNames << v.toString();
    m.frames = qint64(a.value(QStringLiteral("frames")).toDouble());
    m.dataBytes = qint64(a.value(QStringLiteral("bytes")).toDouble());

    const auto i = o.value(QStringLiteral("info")).toObject();
    m.info.show = i.value(QStringLiteral("show")).toString();
    m.info.venue = i.value(QStringLiteral("venue")).toString();
    m.info.performance = i.value(QStringLiteral("performance")).toString();
    m.info.engineer = i.value(QStringLiteral("engineer")).toString();
    m.info.console = i.value(QStringLiteral("console")).toString();
    m.info.notes = i.value(QStringLiteral("notes")).toString();

    const auto s = o.value(QStringLiteral("start")).toObject();
    m.startUtc = QDateTime::fromString(s.value(QStringLiteral("utc")).toString(), Qt::ISODateWithMs);
    m.startLocal = QDateTime::fromString(s.value(QStringLiteral("local")).toString(), Qt::ISODateWithMs);

    const auto tc = o.value(QStringLiteral("timecode")).toObject();
    sourceFromKey(tc.value(QStringLiteral("source")).toString(), &m.tcChosen);
    sourceFromKey(tc.value(QStringLiteral("used")).toString(), &m.tcUsed);
    Timecode::rateFromLabel(tc.value(QStringLiteral("rate")).toString(), &m.tcRate);
    m.timeReference = tc.value(QStringLiteral("timeReferenceSamples")).toString().toULongLong();
    m.freeRunStart = tc.value(QStringLiteral("freeRunStart")).toString();
    m.ltcChannel = tc.value(QStringLiteral("ltcChannel")).toInt();
    m.mtcPort = tc.value(QStringLiteral("mtcPort")).toString();
    m.tcNote = tc.value(QStringLiteral("note")).toString();

    const auto ids = o.value(QStringLiteral("ids")).toObject();
    m.fileUid = ids.value(QStringLiteral("fileUid")).toString();
    m.familyUid = ids.value(QStringLiteral("familyUid")).toString();
    m.originatorReference = ids.value(QStringLiteral("originatorReference")).toString();
    m.umid = QByteArray::fromHex(ids.value(QStringLiteral("umid")).toString().toLatin1());
    m.codingHistory = ids.value(QStringLiteral("codingHistory")).toString();

    const auto d = o.value(QStringLiteral("disk")).toObject();
    m.freeAtStart = qint64(d.value(QStringLiteral("freeAtStart")).toDouble(-1));
    m.freeAtEnd = qint64(d.value(QStringLiteral("freeAtEnd")).toDouble(-1));

    for (const auto &v : o.value(QStringLiteral("markers")).toArray()) m.markers << markerFromJson(v.toObject());
    for (const auto &v : o.value(QStringLiteral("dropouts")).toArray()) {
        const auto x = v.toObject();
        m.dropouts << DropoutEvent{ qint64(x.value(QStringLiteral("sample")).toDouble()),
                                    qint64(x.value(QStringLiteral("frames")).toDouble()),
                                    x.value(QStringLiteral("kind")).toString() };
    }
    for (const auto &v : o.value(QStringLiteral("log")).toArray()) m.log << v.toString();
    for (const auto &v : o.value(QStringLiteral("channelFiles")).toArray()) m.channelFiles << v.toString();
    *t = m;
    return true;
}

// ─── CSV / cue log ────────────────────────────────────────────────────────

QByteArray csv(const TakeMeta &t)
{
    QString s = QStringLiteral("#,Name,Start(timecode),Start(seconds),Sample,Kind\n");
    int n = 1;
    for (const auto &m : t.markers) {
        s += QStringLiteral("M%1,%2,%3,%4,%5,%6\n")
                 .arg(n++)
                 .arg(csvField(markerName(m)), m.timecode,
                      QString::number(m.seconds, 'f', 3), QString::number(m.sample), csvField(m.kind));
    }
    return s.toUtf8();
}

QByteArray cueLog(const TakeMeta &t)
{
    QStringList l;
    l << QStringLiteral("quewi show recording — %1").arg(QFileInfo(t.wavPath).fileName());
    if (!t.info.show.isEmpty()) l << QStringLiteral("Show: %1").arg(t.info.show);
    if (!t.info.venue.isEmpty()) l << QStringLiteral("Venue: %1").arg(t.info.venue);
    if (!t.info.performance.isEmpty()) l << QStringLiteral("Performance: %1").arg(t.info.performance);
    if (!t.info.engineer.isEmpty()) l << QStringLiteral("Engineer: %1").arg(t.info.engineer);
    if (!t.info.console.isEmpty()) l << QStringLiteral("Console: %1").arg(t.info.console);
    if (!t.deviceName.isEmpty()) l << QStringLiteral("Input: %1").arg(t.deviceName);
    l << QStringLiteral("Started: %1").arg(t.startLocal.toString(QStringLiteral("yyyy-MM-dd hh:mm:ss")));
    l << QStringLiteral("Timecode: %1 (%2, %3)").arg(startTimecode(t), Timecode::rateLabel(t.tcRate), sourceLabel(t.tcUsed));
    if (!t.tcNote.isEmpty()) l << t.tcNote;
    QStringList ch;
    for (int i = 0; i < t.channels.size(); ++i)
        ch << QStringLiteral("%1 %2").arg(i + 1).arg(t.channelNames.value(i));
    l << QStringLiteral("Tracks: %1").arg(ch.join(QStringLiteral(", ")));
    l << QString();
    for (const auto &m : t.markers) l << cueLogLine(m);
    l << QString();
    const qint64 secs = qint64(t.seconds());
    l << QStringLiteral("Length: %1:%2:%3")
             .arg(secs / 3600, 2, 10, QLatin1Char('0'))
             .arg((secs / 60) % 60, 2, 10, QLatin1Char('0'))
             .arg(secs % 60, 2, 10, QLatin1Char('0'));
    l << QStringLiteral("Dropouts: %1").arg(t.dropouts.size());
    if (!t.endReason.isEmpty()) l << QStringLiteral("Ended: %1").arg(t.endReason);
    if (t.recovered) l << QStringLiteral("Recovered after quewi closed unexpectedly.");
    return (l.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
}

QString sidecarPath(const QString &wavPath, const QString &ext)
{
    const QFileInfo fi(wavPath);
    return fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QLatin1Char('.') + ext;
}

namespace {
bool saveFile(const QString &path, const QByteArray &data, QString *error)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        if (error) *error = QStringLiteral("Couldn't write %1 (%2)").arg(path, f.errorString());
        return false;
    }
    return true;
}
} // namespace

bool writeJson(const TakeMeta &t, QString *error)
{
    const QString path = sidecarPath(t.wavPath, QStringLiteral("quewirec"));
    QJsonObject o = toJson(t);
    // Keep what others put in the sidecar (the stem mix, saved by a
    // RecordingSession) — recovery rewrites the json too.
    QFile old(path);
    if (old.open(QIODevice::ReadOnly)) {
        const QJsonObject prev = QJsonDocument::fromJson(old.readAll()).object();
        for (auto it = prev.begin(); it != prev.end(); ++it)
            if (!o.contains(it.key())) o.insert(it.key(), it.value());
    }
    old.close();
    return saveFile(path, QJsonDocument(o).toJson(QJsonDocument::Indented), error);
}

QString fileSafe(const QString &s)
{
    QString out;
    out.reserve(s.size());
    for (QChar c : s) {
        if (c.unicode() < 0x20 || QStringLiteral("<>:\"/\\|?*").contains(c)) out += QLatin1Char('-');
        else out += c;
    }
    out = out.simplified();
    while (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char(' '))) out.chop(1);
    return out;
}

QString channelFilePath(const QString &takeWavPath, int index, const QString &name)
{
    const QFileInfo fi(takeWavPath);
    QString n = fileSafe(name);
    if (n.isEmpty()) n = QStringLiteral("Ch %1").arg(index + 1);
    return fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName()
         + QStringLiteral(" - %1 ").arg(index + 1, 2, 10, QLatin1Char('0')) + n + QStringLiteral(".wav");
}

TakeMeta channelFileMeta(const TakeMeta &t, int index, const QString &path)
{
    TakeMeta m = t;
    m.wavPath = path;
    m.channels = { t.channels.value(index, index + 1) };
    m.channelNames = { t.channelNames.value(index) };
    m.channelFiles.clear();
    // Its own FILE_UID, the same every time it's asked for (start and finalize).
    m.fileUid = QString::fromLatin1(QCryptographicHash::hash((t.fileUid + QString::number(index)).toUtf8(),
                                                             QCryptographicHash::Md5).toHex().toUpper());
    m.codingHistory.replace(QLatin1String("M=multi"), QLatin1String("M=mono"));
    return m;
}

bool writeSidecars(const TakeMeta &t, QString *error)
{
    bool ok = writeJson(t, error);
    ok = saveFile(sidecarPath(t.wavPath, QStringLiteral("csv")), csv(t), error) && ok;
    ok = saveFile(sidecarPath(t.wavPath, QStringLiteral("txt")), cueLog(t), error) && ok;
    return ok;
}

} // namespace quewi::record::meta
