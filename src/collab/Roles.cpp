#include "collab/Roles.h"

#include "core/CueList.h"
#include "core/Workspace.h"
#include "cues/Cue.h"

#include <QSet>

namespace quewi::collab {

namespace {

QString S(const char *s) { return QString::fromLatin1(s); }

bool isTargeting(const QString &t)
{
    static const QSet<QString> types { S("fade"), S("start"), S("stop"), S("pause"),
                                       S("load"), S("reset"), S("devamp") };
    return types.contains(t);
}

const cues::Cue *findTarget(const core::Workspace *ws, const cues::Cue *context, const QUuid &id)
{
    if (!ws || id.isNull()) return nullptr;
    // The firing cue's own list first, then every list (as GoEngine does).
    if (auto *own = qobject_cast<core::CueList *>(context ? context->parent() : nullptr))
        for (int r = 0; r < own->cueCount(); ++r)
            if (auto *c = own->cueAt(r); c && c->id() == id) return c;
    for (const auto &l : ws->cueLists())
        for (int r = 0; r < l->cueCount(); ++r)
            if (auto *c = l->cueAt(r); c && c->id() == id) return c;
    return nullptr;
}

// Add a destination unless the same machine already has one; two parts on one
// machine become one All.
void addDest(QList<RouteDest> &out, const QUuid &machine, RunPart part)
{
    for (auto &d : out)
        if (d.machine == machine) {
            if (d.part != part) d.part = RunPart::All;
            return;
        }
    out.append({ machine, part });
}

bool routable(const QString &t)
{
    static const QSet<QString> types { S("audio"), S("video"), S("image"), S("text"), S("osc"),
                                       S("midi"), S("msc"), S("light"), S("light-fade") };
    return types.contains(t);
}

// Where the parts of `c` (type `t`) play (null = here). Its own "plays on"
// choice, if it has one, wins over the roles: all of it goes there.
void destsFor(QList<RouteDest> &out, const cues::Cue *c, const QString &t, bool picture, bool sound,
              const std::function<QUuid(const QString &)> &machineFor,
              const PlaysOnOverride &override)
{
    if (override && c && routable(t)) {
        if (const auto chosen = override(c)) {
            addDest(out, *chosen, RunPart::All);
            return;
        }
    }
    if (t == QLatin1String("audio")) {
        addDest(out, machineFor(S("sound")), RunPart::All);
    } else if (t == QLatin1String("video")) {
        const QUuid p = machineFor(S("video")), s = machineFor(S("sound"));
        if (p == s) {
            addDest(out, p, RunPart::All);
        } else {
            if (picture) addDest(out, p, RunPart::Picture);
            if (sound)   addDest(out, s, RunPart::Sound);
        }
    } else if (t == QLatin1String("image") || t == QLatin1String("text")) {
        addDest(out, machineFor(S("video")), RunPart::All);
    } else if (t == QLatin1String("osc") || t == QLatin1String("midi") || t == QLatin1String("msc")
               || t == QLatin1String("light") || t == QLatin1String("light-fade")) {
        addDest(out, machineFor(S("control")), RunPart::All);
    }
}

} // namespace

QString partName(RunPart p)
{
    switch (p) {
    case RunPart::Picture: return S("picture");
    case RunPart::Sound:   return S("sound");
    case RunPart::All:     break;
    }
    return S("all");
}

RunPart partFromName(const QString &name)
{
    if (name == QLatin1String("picture")) return RunPart::Picture;
    if (name == QLatin1String("sound"))   return RunPart::Sound;
    return RunPart::All;
}

QString roleForCue(const cues::Cue *cue)
{
    if (!cue) return {};
    const QString t = cue->typeKey();
    if (t == QLatin1String("audio")) return S("sound");
    if (t == QLatin1String("video") || t == QLatin1String("image") || t == QLatin1String("text"))
        return S("video");
    if (t == QLatin1String("osc") || t == QLatin1String("midi") || t == QLatin1String("msc")
        || t == QLatin1String("light") || t == QLatin1String("light-fade") || t == QLatin1String("mix"))
        return S("control");
    return {};
}

std::optional<QUuid> parsePlaysOn(const QString &value)
{
    const QString v = value.trimmed();
    if (v.isEmpty()) return std::nullopt;
    if (v == QLatin1String(kPlaysOnHost)) return QUuid();
    const QUuid id(v);
    if (id.isNull()) return std::nullopt;
    return id;
}

QList<RouteDest> routeCue(const core::Workspace *ws, const cues::Cue *cue,
                          const std::function<QUuid(const QString &role)> &machineFor,
                          const PlaysOnOverride &override)
{
    QList<RouteDest> out;
    if (!cue || !machineFor) return out;
    const QString t = cue->typeKey();

    if (isTargeting(t)) {
        const auto *target = findTarget(ws, cue, cue->field(S("targetId")).toUuid());
        if (!target) return out;
        const QString tt = target->typeKey();
        bool picture = true, sound = true;
        if (t == QLatin1String("fade") && tt == QLatin1String("video")) {
            const QString param = cue->field(S("parameter")).toString();
            if (param == QLatin1String("opacity")) sound = false;
            else if (param == QLatin1String("gainDb")) picture = false;
        }
        // A targeting cue's action isn't split into halves: whichever machine
        // gets it runs the whole cue (a Stop reaches both voices there).
        QList<RouteDest> parts;
        destsFor(parts, target, tt, picture, sound, machineFor, override);
        for (const auto &d : parts) addDest(out, d.machine, RunPart::All);
    } else {
        destsFor(out, cue, t, true, true, machineFor, override);
    }

    // Nothing but "here, everything": run it the normal way.
    bool allHere = true;
    for (const auto &d : out)
        if (!d.machine.isNull() || d.part != RunPart::All) allHere = false;
    if (allHere) out.clear();
    // A split where only one half is here and the other is too (both null)
    // can't happen: equal machines merge into one All above.
    return out;
}

} // namespace quewi::collab
