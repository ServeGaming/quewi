#include "show/QLabImport.h"

#include "audio/AudioCue.h"
#include "audio/Db.h"
#include "core/CueList.h"
#include "core/Workspace.h"
#include "cues/Cue.h"
#include "cues/FadeCue.h"
#include "cues/GroupCue.h"
#include "cues/MemoCue.h"
#include "cues/TargetingCue.h"
#include "cues/WaitCue.h"
#include "midi/MidiCue.h"
#include "osc/OscCue.h"
#include "show/BinaryPlist.h"
#include "video/VideoCue.h"

#include <QByteArray>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <vector>

namespace quewi::show {

namespace {

// ---- reading helpers ---------------------------------------------------

QString str(const QVariantMap &m, const char *key) { return m.value(QLatin1String(key)).toString(); }
double  num(const QVariantMap &m, const char *key, double def = 0.0)
{
    const QVariant v = m.value(QLatin1String(key));
    return v.isValid() && !v.isNull() ? v.toDouble() : def;
}
int  integer(const QVariantMap &m, const char *key, int def = 0)
{
    const QVariant v = m.value(QLatin1String(key));
    return v.isValid() && !v.isNull() ? v.toInt() : def;
}
bool flag(const QVariantMap &m, const char *key, bool def = false)
{
    const QVariant v = m.value(QLatin1String(key));
    return v.isValid() && !v.isNull() ? v.toBool() : def;
}
QVariantMap  map(const QVariantMap &m, const char *key)  { return m.value(QLatin1String(key)).toMap(); }
QVariantList list(const QVariantMap &m, const char *key) { return m.value(QLatin1String(key)).toList(); }

bool isMap(const QVariant &v) { return v.metaType() == QMetaType::fromType<QVariantMap>(); }

// QLab colour names -> a tint that sits well on quewi's dark rows.
QColor colourFor(const QString &name)
{
    static const QHash<QString, QColor> table = {
        { QStringLiteral("red"),    QColor(0xC0, 0x4A, 0x45) },
        { QStringLiteral("orange"), QColor(0xCC, 0x84, 0x3A) },
        { QStringLiteral("yellow"), QColor(0xC9, 0xB4, 0x3C) },
        { QStringLiteral("green"),  QColor(0x4F, 0xA3, 0x6A) },
        { QStringLiteral("blue"),   QColor(0x4A, 0x82, 0xC4) },
        { QStringLiteral("purple"), QColor(0x8A, 0x63, 0xB8) },
        { QStringLiteral("pink"),   QColor(0xC4, 0x6F, 0x9E) },
    };
    return table.value(name.toLower());
}

// The master level (row 0, column 0) of a QLab level matrix, as linear gain.
bool masterLevel(const QVariantMap &levels, double *linear)
{
    const QVariantMap entries = map(levels, "entries");
    const QVariant e = entries.value(QStringLiteral("0"));
    if (!isMap(e)) return false;
    const QVariantMap em = e.toMap();
    if (!em.contains(QStringLiteral("initialLevel"))) return false;
    *linear = em.value(QStringLiteral("initialLevel")).toDouble();
    return true;
}

double linearToDbClamped(double lin)
{
    double db = audio::linearToDb(lin);
    db = std::clamp(db, -90.0, 24.0);
    return std::round(db * 100.0) / 100.0;
}

bool isImageFile(const QString &path)
{
    static const QSet<QString> ext = { QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
                                       QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("tif"),
                                       QStringLiteral("tiff"), QStringLiteral("webp"), QStringLiteral("heic") };
    return ext.contains(QFileInfo(path).suffix().toLower());
}

QString baseNameOf(const QString &path)
{
    // The Mac path's separators are '/', whatever platform we're on.
    const QString p = QString(path).replace(QLatin1Char('\\'), QLatin1Char('/'));
    return QFileInfo(p).completeBaseName();
}

QString typeLabel(const QString &cls)
{
    QString s = cls;
    if (s.endsWith(QLatin1String("Cue"))) s.chop(3);
    return s;
}

// Splits an OSC message line ("/address arg1 "two words" 3") into tokens;
// quoted runs stay together (quotes kept, so quewi types them as strings).
QStringList oscTokens(const QString &text)
{
    QStringList out;
    QString cur;
    bool inQuote = false;
    for (QChar c : text) {
        if (c == QLatin1Char('"')) { inQuote = !inQuote; cur += c; }
        else if (c.isSpace() && !inQuote) { if (!cur.isEmpty()) { out << cur; cur.clear(); } }
        else cur += c;
    }
    if (!cur.isEmpty()) out << cur;
    return out;
}

QByteArray hexBytes(const QString &text)
{
    QString clean;
    for (QChar c : text) if (c.isLetterOrNumber()) clean += c;
    if (clean.size() % 2) clean.chop(1);
    return QByteArray::fromHex(clean.toLatin1());
}

// ---- the importer ------------------------------------------------------

class Importer {
public:
    Importer(const QString &qlabPath, QLabImport *out)
        : m_dir(QFileInfo(qlabPath).absolutePath()), m_out(out) {}

    void addList(const QVariantMap &listCue, core::Workspace *ws)
    {
        auto list = std::make_unique<core::CueList>(str(listCue, "name").isEmpty()
                                                        ? QStringLiteral("Cue List") : str(listCue, "name"));
        core::CueList *raw = list.get();
        for (const QVariant &c : list_(listCue)) if (isMap(c)) addCue(c.toMap(), raw);
        ws->addCueList(std::move(list));
    }

    void addLooseCues(const QVariantList &cs, core::Workspace *ws)
    {
        auto list = std::make_unique<core::CueList>(QStringLiteral("Imported cues"));
        core::CueList *raw = list.get();
        for (const QVariant &c : cs) if (isMap(c)) addCue(c.toMap(), raw);
        ws->addCueList(std::move(list));
    }

    // Points targeting cues at their targets once every cue exists.
    void resolveTargets()
    {
        int dangling = 0;
        for (const auto &p : m_pending) {
            const QUuid id = m_idMap.value(QUuid(p.second), QUuid());
            if (id.isNull()) { ++dangling; continue; }
            p.first->setField(QStringLiteral("targetId"), QVariant::fromValue(id));
        }
        if (dangling > 0)
            m_out->notes << QStringLiteral("%1 cue(s) pointed at a cue that isn't in the workspace; their target is empty.")
                                .arg(dangling);
    }

    void finish()
    {
        auto add = [&](int n, const QString &fmt) { if (n > 0) m_out->notes << fmt.arg(n); };
        add(m_nonNumeric, QStringLiteral("%1 cue(s) had numbers quewi can't use (like \"A1\"); they're numbered 0 and the original is in their notes."));
        add(m_blankNumbers, QStringLiteral("%1 cue(s) had no number; they're numbered 0."));
        add(m_playCount, QStringLiteral("%1 audio/video cue(s) played more than once in QLab; quewi plays them once (noted on each cue)."));
        add(m_slices, QStringLiteral("%1 cue(s) had loop slices, which aren't imported (noted on each cue)."));
        add(m_rate, QStringLiteral("%1 cue(s) had a playback rate other than 1, which isn't imported (noted on each cue)."));
        add(m_stopWhenDone, QStringLiteral("%1 fade/devamp cue(s) stop their target when done in QLab; quewi doesn't do that (noted on each cue)."));
        add(m_fadeExtra, QStringLiteral("%1 fade cue(s) also changed rotation, scale, position or rate, which quewi's Fade cue can't (noted on each cue)."));
        add(m_noFile, QStringLiteral("%1 file cue(s) had no file."));
        add(m_oscNoDest, QStringLiteral("%1 network cue(s) had no destination saved; they send to 127.0.0.1:53000 until you set one."));
        add(m_oscDest, QStringLiteral("%1 network cue(s) got their host and port from QLab's saved patch; check them."));
        add(m_midiPort, QStringLiteral("%1 MIDI/MSC cue(s) need a MIDI output chosen (QLab's MIDI patch isn't imported)."));
        add(m_groupModes, QStringLiteral("%1 group(s) used a QLab group mode quewi doesn't have exactly; see each group's notes."));
        if (m_anyAudio)
            m_out->notes << QStringLiteral("Audio: only each cue's master level, trims and loop were imported; output routing, "
                                           "per-channel levels, fades and effects were not.");
        if (m_anyVideo)
            m_out->notes << QStringLiteral("Video: file, loop and trims were imported; position, scale, crop, layer, blend mode and effects were not.");
        if (m_out->filesMissing > 0)
            m_out->notes << QStringLiteral("%1 file(s) weren't found next to the workspace; use Tools > Relink to point quewi at them.")
                                .arg(m_out->filesMissing);
        for (auto it = m_out->unsupported.cbegin(); it != m_out->unsupported.cend(); ++it)
            m_out->notes << QStringLiteral("%1 %2 cue(s) imported as memos (not supported in quewi).").arg(it.value()).arg(it.key());
    }

private:
    static QVariantList list_(const QVariantMap &m) { return list(m, "cues"); }

    // Resolves a QLab file alias to a path. relativePath first (resolved
    // against the workspace folder), then the last known absolute path, then
    // the file's name next to the workspace.
    QString resolveFile(const QVariantMap &alias, bool *hasFile)
    {
        const QString rel  = str(alias, "relativePath");
        const QString last = str(alias, "lastKnownPath");
        *hasFile = !rel.isEmpty() || !last.isEmpty();
        if (!*hasFile) return {};

        QString relPath;
        if (!rel.isEmpty()) {
            relPath = QDir::cleanPath(QDir(m_dir).absoluteFilePath(rel));
            if (QFileInfo::exists(relPath)) { ++m_out->filesFound; return relPath; }
        }
        if (!last.isEmpty() && QFileInfo::exists(last)) { ++m_out->filesFound; return last; }
        const QString base = QString(last.isEmpty() ? rel : last).replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
        if (!base.isEmpty()) {
            const QString beside = QDir(m_dir).absoluteFilePath(base);
            if (QFileInfo::exists(beside)) { ++m_out->filesFound; return beside; }
        }
        ++m_out->filesMissing;
        return !relPath.isEmpty() ? relPath : last;
    }

    // Adds a cue (and, for groups, its children right after it) to `list`.
    QUuid addCue(const QVariantMap &q, core::CueList *list)
    {
        const QString cls = str(q, "$class");
        QStringList extra;           // lines appended to the cue's notes
        QString defaultName;         // used when QLab left the name blank
        QString targetKey;           // QLab uniqueID this cue points at
        QVariantList children;
        std::unique_ptr<cues::Cue> cue = make(cls, q, extra, defaultName, targetKey, children);

        // Common fields
        const QString number = str(q, "number").trimmed();
        static const QRegularExpression plain(QStringLiteral("^\\d{1,9}(\\.\\d{1,6})?$"));
        double n = 0.0;
        if (number.isEmpty()) ++m_blankNumbers;
        else if (plain.match(number).hasMatch()) n = number.toDouble();
        else { ++m_nonNumeric; extra.prepend(QStringLiteral("QLab number: %1").arg(number)); }
        cue->setField(QStringLiteral("number"), n);

        QString name = str(q, "name");
        if (name.isEmpty()) name = defaultName;
        cue->setField(QStringLiteral("name"), name);

        QString notes = str(q, "notes");
        if (!extra.isEmpty()) notes += (notes.isEmpty() ? QString() : QStringLiteral("\n")) + extra.join(QLatin1Char('\n'));
        cue->setField(QStringLiteral("notes"), notes);
        cue->setField(QStringLiteral("armed"), flag(q, "armed", true));
        cue->setField(QStringLiteral("preWait"), std::max(0.0, num(q, "preWait")));
        cue->setField(QStringLiteral("postWait"), std::max(0.0, num(q, "postWait")));
        const int cm = integer(q, "continueMode");
        cue->setField(QStringLiteral("continueMode"), (cm == 1 || cm == 2) ? cm : 0);
        const QColor col = colourFor(str(q, "colorName"));
        if (col.isValid()) cue->setField(QStringLiteral("color"), col);

        // Identity: keep QLab's uniqueID so cue references map directly.
        const QUuid qid(str(q, "uniqueID"));
        QUuid id = qid;
        if (id.isNull() || m_used.contains(id)) id = QUuid::createUuid();
        m_used.insert(id);
        cue->setId(id);
        if (!qid.isNull() && !m_idMap.contains(qid)) m_idMap.insert(qid, id);

        cues::Cue *raw = cue.get();
        list->insertCue(list->cueCount(), std::move(cue));
        ++m_out->cues;
        if (!targetKey.isEmpty()) m_pending.push_back({ raw, targetKey });

        if (!children.isEmpty()) {
            QStringList ids;
            for (const QVariant &c : children)
                if (isMap(c)) ids << addCue(c.toMap(), list).toString();
            raw->setField(QStringLiteral("childIds"), ids);
        }
        return id;
    }

    std::unique_ptr<cues::Cue> memo(const QString &cls, const QVariantMap &q, QStringList &extra, QString &defaultName)
    {
        ++m_out->unsupported[cls];
        defaultName = typeLabel(cls) + QStringLiteral(" cue");
        extra << QStringLiteral("Imported from QLab: %1 cue — not supported in quewi").arg(typeLabel(cls));
        if (cls == QLatin1String("ScriptCue")) {
            const QString src = str(q, "source");
            if (!src.isEmpty()) extra << QStringLiteral("Script source:") << src;
        }
        return std::make_unique<cues::MemoCue>();
    }

    std::unique_ptr<cues::Cue> make(const QString &cls, const QVariantMap &q, QStringList &extra,
                                    QString &defaultName, QString &targetKey, QVariantList &children)
    {
        const QString target = str(q, "cueTargetUniqueID");

        // ---- audio / video / image
        if (cls == QLatin1String("AudioCue")) return makeAudio(q, extra, defaultName);
        if (cls == QLatin1String("VideoCue")) return makeVideo(q, extra, defaultName);

        if (cls == QLatin1String("TitlesCue")) {
            auto c = std::make_unique<video::TextCue>();
            c->setField(QStringLiteral("text"), str(q, "titlesAttributedString"));
            extra << QStringLiteral("QLab: text styling (font, size, colour, position) wasn't imported.");
            m_anyVideo = true;
            return c;
        }

        // ---- control cues
        if (cls == QLatin1String("WaitCue")) {
            auto c = std::make_unique<cues::WaitCue>();
            c->setField(QStringLiteral("durationSeconds"), std::max(0.0, num(q, "duration")));
            return c;
        }
        if (cls == QLatin1String("MemoCue")) return std::make_unique<cues::MemoCue>();

        if (cls == QLatin1String("FadeCue")) {
            auto c = std::make_unique<cues::FadeCue>();
            c->setField(QStringLiteral("durationSeconds"), std::max(0.0, num(q, "duration")));
            targetKey = target;
            double lin = 0.0;
            if (flag(q, "doOpacity")) {
                c->setField(QStringLiteral("parameter"), QStringLiteral("opacity"));
                c->setField(QStringLiteral("targetValue"), std::clamp(num(q, "opacity", 1.0), 0.0, 1.0));
            } else if (masterLevel(map(q, "levels"), &lin)) {
                c->setField(QStringLiteral("parameter"), QStringLiteral("gainDb"));
                c->setField(QStringLiteral("targetValue"), linearToDbClamped(lin));
            }
            if (flag(q, "stopTargetWhenDone") || flag(map(q, "fade"), "stopTargetWhenDone")) {
                ++m_stopWhenDone;
                extra << QStringLiteral("QLab: stops the target when the fade is done.");
            }
            if (flag(q, "doRotation") || flag(q, "doScale") || flag(q, "doTranslation") || flag(q, "doRate")) {
                ++m_fadeExtra;
                extra << QStringLiteral("QLab: this fade also changed rotation, scale, position or rate.");
            }
            return c;
        }

        struct TargetKind { const char *cls; const char *type; };
        static const TargetKind kinds[] = {
            { "StartCue", "start" }, { "StopCue", "stop" }, { "PauseCue", "pause" }, { "LoadCue", "load" },
            { "ResetCue", "reset" }, { "GotoCue", "goto" }, { "DevampCue", "devamp" },
        };
        for (const auto &k : kinds) {
            if (cls != QLatin1String(k.cls)) continue;
            targetKey = target;
            std::unique_ptr<cues::Cue> c;
            const QString t = QLatin1String(k.type);
            if (t == QLatin1String("start"))      c = std::make_unique<cues::StartCue>();
            else if (t == QLatin1String("stop"))  c = std::make_unique<cues::StopCue>();
            else if (t == QLatin1String("pause")) c = std::make_unique<cues::PauseCue>();
            else if (t == QLatin1String("load"))  c = std::make_unique<cues::LoadCue>();
            else if (t == QLatin1String("reset")) c = std::make_unique<cues::ResetCue>();
            else if (t == QLatin1String("goto"))  c = std::make_unique<cues::GotoCue>();
            else                                  c = std::make_unique<cues::DevampCue>();
            if (t == QLatin1String("devamp") && flag(q, "stopTargetWhenDone")) {
                ++m_stopWhenDone;
                extra << QStringLiteral("QLab: stops the target when done.");
            }
            return c;
        }

        if (cls == QLatin1String("GroupCue")) return makeGroup(q, extra, children);
        if (cls == QLatin1String("OSCCue"))   return makeOsc(q, extra, defaultName);
        if (cls == QLatin1String("MIDICue"))  return makeMidi(q, extra, defaultName);

        // Light, Script, Mic, Camera, Timecode, MIDIFile, Arm, Disarm, Target
        // and anything we've never heard of.
        return memo(cls, q, extra, defaultName);
    }

    void noteMedia(const QVariantMap &q, QStringList &extra)
    {
        const int plays = integer(q, "playCount", 1);
        if (plays > 1) { ++m_playCount; extra << QStringLiteral("QLab: plays %1 times (quewi plays once).").arg(plays); }
        if (!list(q, "slices").isEmpty()) { ++m_slices; extra << QStringLiteral("QLab: has loop slices (not imported)."); }
        const double rate = num(q, "rate", 1.0);
        if (std::abs(rate - 1.0) > 1e-6) { ++m_rate; extra << QStringLiteral("QLab: playback rate %1 (not imported).").arg(rate, 0, 'g', 4); }
    }

    // Trim end in quewi is an end point in seconds (0 = play to the end), the
    // same as QLab's endTime — except QLab stores the file's own length when
    // the end isn't trimmed.
    static double trimOut(const QVariantMap &q, double fileDuration)
    {
        const double end = num(q, "endTime");
        if (end <= 0.0) return 0.0;
        if (fileDuration > 0.0 && end >= fileDuration - 0.01) return 0.0;
        return end;
    }

    std::unique_ptr<cues::Cue> makeAudio(const QVariantMap &q, QStringList &extra, QString &defaultName)
    {
        bool hasFile = false;
        const QString path = resolveFile(map(q, "fileTarget"), &hasFile);
        if (!hasFile) ++m_noFile;
        m_anyAudio = true;
        if (hasFile) defaultName = baseNameOf(path);
        noteMedia(q, extra);

        // A QLab video cue pointing at a picture is an image; an audio cue
        // never is, but be tolerant.
        auto c = std::make_unique<audio::AudioCue>();
        c->setField(QStringLiteral("filePath"), path);
        double lin = 0.0;
        if (masterLevel(map(q, "levels"), &lin)) c->setField(QStringLiteral("gainDb"), linearToDbClamped(lin));
        c->setField(QStringLiteral("trimInSeconds"), std::max(0.0, num(q, "startTime")));
        c->setField(QStringLiteral("trimOutSeconds"), trimOut(q, num(q, "lastSeenFileDuration")));
        c->setField(QStringLiteral("loop"), flag(q, "infiniteLoop"));
        return c;
    }

    std::unique_ptr<cues::Cue> makeVideo(const QVariantMap &q, QStringList &extra, QString &defaultName)
    {
        bool hasFile = false;
        const QString path = resolveFile(map(q, "fileTarget"), &hasFile);
        if (!hasFile) ++m_noFile;
        m_anyVideo = true;
        if (hasFile) defaultName = baseNameOf(path);
        noteMedia(q, extra);

        if (isImageFile(path)) {
            auto c = std::make_unique<video::ImageCue>();
            c->setField(QStringLiteral("filePath"), path);
            return c;
        }
        auto c = std::make_unique<video::VideoCue>();
        c->setField(QStringLiteral("filePath"), path);
        c->setField(QStringLiteral("loop"), flag(q, "infiniteLoop"));
        c->setField(QStringLiteral("trimInSeconds"), std::max(0.0, num(q, "startTime")));
        c->setField(QStringLiteral("trimOutSeconds"), trimOut(q, num(q, "lastSeenFileDuration")));
        c->setField(QStringLiteral("opacity"), std::clamp(num(q, "opacity", 1.0), 0.0, 1.0));
        return c;
    }

    std::unique_ptr<cues::Cue> makeGroup(const QVariantMap &q, QStringList &extra, QVariantList &children)
    {
        auto c = std::make_unique<cues::GroupCue>();
        children = list(q, "cues");
        // QLab groupMode (as far as the samples show): 0 cue list, 1 start
        // first child and enter the group, 2 start first child and go to the
        // next cue, 3 start all children at once, 4 random child, 6 playlist.
        // 5 is a guess (another playlist-like mode); anything else is unknown.
        const int gm = integer(q, "groupMode");
        using Mode = cues::GroupCue::Mode;
        Mode mode = Mode::Parallel;
        QString note;
        switch (gm) {
        case 1: mode = Mode::StartFirst; note = QStringLiteral("QLab: started the first child and entered the group; quewi starts the first child."); break;
        case 2: mode = Mode::StartFirst; break;
        case 3: mode = Mode::Parallel;   break;
        case 4: mode = Mode::StartRandom; break;
        case 5:
        case 6: mode = Mode::Sequential; note = QStringLiteral("QLab: playlist group; imported as a sequential group (crossfades and shuffle aren't imported)."); break;
        case 0: mode = Mode::Sequential; note = QStringLiteral("QLab: cue-list-mode group; imported as a sequential group."); break;
        default: mode = Mode::Parallel;  note = QStringLiteral("QLab: group mode %1 isn't known; imported as start-all.").arg(gm); break;
        }
        if (!note.isEmpty()) { ++m_groupModes; extra << note; }
        c->setField(QStringLiteral("mode"), static_cast<int>(mode));
        return c;
    }

    std::unique_ptr<cues::Cue> makeOsc(const QVariantMap &q, QStringList &extra, QString &defaultName)
    {
        const QVariantMap all = map(q, "allParameterValues");
        const QVariantMap patch = map(all, "f53.lastSeenPatchInfo");
        QString text = str(q, "oscString").trimmed();
        if (text.isEmpty() || text == QLatin1String("{custom}"))
            text = str(map(all, "com.figure53.oscmessage"), "custom").trimmed();

        if (text.isEmpty() && (!str(q, "plainTextString").isEmpty() || !str(q, "hexCodesString").isEmpty())) {
            auto m = memo(QStringLiteral("OSCCue"), q, extra, defaultName);
            extra << QStringLiteral("(a plain-text or raw-bytes network message, not OSC)");
            const QString t = !str(q, "plainTextString").isEmpty() ? str(q, "plainTextString") : str(q, "hexCodesString");
            extra << t;
            return m;
        }

        auto c = std::make_unique<osc::OscCue>();
        const QStringList tok = oscTokens(text);
        if (!tok.isEmpty() && tok.first().startsWith(QLatin1Char('/'))) {
            c->setField(QStringLiteral("address"), tok.first());
            c->setField(QStringLiteral("rawArgs"), tok.mid(1).join(QStringLiteral(", ")));
        } else if (!text.isEmpty()) {
            extra << QStringLiteral("QLab message (not an OSC address): %1").arg(text);
        }

        const QVariantList clients = patch.value(QStringLiteral("clientStates")).toList();
        if (!clients.isEmpty() && isMap(clients.first())) {
            const QVariantMap cs = clients.first().toMap();
            QString host = cs.value(QStringLiteral("host")).toString();
            const int port = cs.value(QStringLiteral("port")).toInt();
            if (!host.isEmpty() && port > 0 && port < 65536) {
                if (host == QLatin1String("localhost")) host = QStringLiteral("127.0.0.1");
                c->setField(QStringLiteral("host"), host);
                c->setField(QStringLiteral("port"), port);
                if (cs.value(QStringLiteral("useTcp")).toBool()) {
                    c->setField(QStringLiteral("transport"), 1);
                    extra << QStringLiteral("QLab sent this over TCP; check the transport.");
                }
                ++m_oscDest;
                return c;
            }
        }
        ++m_oscNoDest;
        return c;
    }

    std::unique_ptr<cues::Cue> makeMidi(const QVariantMap &q, QStringList &extra, QString &defaultName)
    {
        // messageType: 1 voice message, 2 MIDI Show Control, 3 SysEx (from the
        // template; 2 and 3 are inferred from QLab's menu order).
        const int type = integer(q, "messageType", 1);
        if (type == 2) {
            auto c = std::make_unique<midi::MscCue>();
            c->setField(QStringLiteral("deviceId"), std::clamp(integer(q, "deviceID"), 0, 127));
            c->setField(QStringLiteral("commandFormat"), std::clamp(integer(q, "commandFormat", 1), 0, 127));
            c->setField(QStringLiteral("command"), std::clamp(integer(q, "command", 1), 0, 127));
            c->setField(QStringLiteral("qNumber"), str(q, "qNumber"));
            c->setField(QStringLiteral("qList"), str(q, "qList"));
            c->setField(QStringLiteral("qPath"), str(q, "qPath"));
            ++m_midiPort;
            return c;
        }
        QByteArray bytes;
        if (type == 3) {
            bytes = hexBytes(str(q, "rawString"));
            if (bytes.isEmpty()) return memo(QStringLiteral("MIDICue"), q, extra, defaultName);
            if (static_cast<uchar>(bytes.front()) != 0xF0) bytes.prepend(static_cast<char>(0xF0));
            if (static_cast<uchar>(bytes.back()) != 0xF7) bytes.append(static_cast<char>(0xF7));
        } else if (type == 1) {
            // status: 1 note on, 2 note off, 3 program change, 4 control
            // change, 5 key pressure, 6 channel pressure, 7 pitch bend.
            const int ch = std::clamp(integer(q, "channel", 1), 1, 16) - 1;
            const int b1 = std::clamp(integer(q, "byte1"), 0, 127);
            const int b2 = std::clamp(integer(q, "byte2"), 0, 127);
            auto add = [&](int status, std::initializer_list<int> data) {
                bytes.append(char(status | ch));
                for (int d : data) bytes.append(char(d));
            };
            switch (integer(q, "status", 1)) {
            case 1: add(0x90, { b1, b2 }); break;
            case 2: add(0x80, { b1, b2 }); break;
            case 3: add(0xC0, { b1 }); break;
            case 4: add(0xB0, { b1, b2 }); break;
            case 5: add(0xA0, { b1, b2 }); break;
            case 6: add(0xD0, { b1 }); break;
            case 7: add(0xE0, { b1, b2 }); break;
            default: return memo(QStringLiteral("MIDICue"), q, extra, defaultName);
            }
        } else {
            return memo(QStringLiteral("MIDICue"), q, extra, defaultName);
        }
        auto c = std::make_unique<midi::MidiCue>();
        c->setField(QStringLiteral("bytes"), QString::fromLatin1(bytes.toHex()));
        ++m_midiPort;
        return c;
    }

    QString m_dir;
    QLabImport *m_out;
    QSet<QUuid> m_used;
    QHash<QUuid, QUuid> m_idMap;                         // QLab uniqueID -> quewi id
    std::vector<std::pair<cues::Cue *, QString>> m_pending;
    int m_nonNumeric = 0, m_blankNumbers = 0, m_playCount = 0, m_slices = 0, m_rate = 0;
    int m_stopWhenDone = 0, m_fadeExtra = 0, m_noFile = 0, m_oscNoDest = 0, m_oscDest = 0;
    int m_midiPort = 0, m_groupModes = 0;
    bool m_anyAudio = false, m_anyVideo = false;

public:
    // Finishing steps share the counters, so they live on the class.
    void run(const QVariantList &lists, core::Workspace *ws)
    {
        // A cue list is a group at the top level; anything else is a stray cue.
        QVariantList stray;
        for (const QVariant &l : lists) {
            if (!isMap(l)) continue;
            if (str(l.toMap(), "$class") == QLatin1String("GroupCue")) addList(l.toMap(), ws);
            else stray << l;
        }
        if (!stray.isEmpty()) addLooseCues(stray, ws);
        resolveTargets();
        finish();
    }
};

} // namespace

bool importQLab(const QString &path, QLabImport *out, QString *error)
{
    auto fail = [&](const QString &m) {
        if (error) *error = m;
        return false;
    };
    const QString notQLab = QStringLiteral("That isn't a QLab workspace file.");

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return fail(QStringLiteral("Couldn't open %1.").arg(QFileInfo(path).fileName()));
    if (f.size() > qint64(1) << 30) return fail(QStringLiteral("That file is too big to be a QLab workspace."));
    const QByteArray bytes = f.readAll();
    f.close();
    if (!bytes.startsWith("bplist00")) return fail(notQLab);

    QString err;
    const QVariant rootV = keyedarchive::unarchive(bytes, &err);
    if (!isMap(rootV)) return fail(notQLab);
    const QVariantMap root = rootV.toMap();
    if (!root.contains(QStringLiteral("cueLists"))) return fail(notQLab);

    // cueLists is NSData holding a second archive (QLab 5); tolerate an
    // already-expanded value too.
    QVariant lists = root.value(QStringLiteral("cueLists"));
    if (lists.metaType() == QMetaType::fromType<QByteArray>()) {
        lists = keyedarchive::unarchive(lists.toByteArray(), &err);
        if (!lists.isValid()) return fail(QStringLiteral("This QLab workspace's cue lists are damaged (%1).").arg(err));
    }
    QVariantList listCues;
    if (isMap(lists)) listCues = lists.toMap().value(QStringLiteral("cues")).toList();
    else if (lists.metaType() == QMetaType::fromType<QVariantList>()) listCues = lists.toList();
    if (listCues.isEmpty()) return fail(QStringLiteral("That QLab workspace has no cue lists."));

    QLabImport result;
    result.workspace = std::make_unique<core::Workspace>();
    result.qlabVersion = root.value(QStringLiteral("QLabShortVersionString")).toString();
    QString name = root.value(QStringLiteral("workspaceName")).toString().trimmed();
    if (name.isEmpty()) name = QFileInfo(path).completeBaseName();
    result.workspace->setName(name);

    Importer imp(path, &result);
    imp.run(listCues, result.workspace.get());

    if (result.workspace->cueLists().empty()) return fail(QStringLiteral("That QLab workspace has no cue lists."));
    result.workspace->markClean();
    if (out) *out = std::move(result);
    return true;
}

} // namespace quewi::show
