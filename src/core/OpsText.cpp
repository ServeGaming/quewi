#include "core/OpsText.h"

#include "core/CueList.h"
#include "core/Workspace.h"
#include "cues/Cue.h"

#include <QSet>
#include <QStringList>

#include <iterator>

namespace quewi::core {

namespace {

QString S(const char *s) { return QString::fromLatin1(s); }

QString kindName(CueList::Kind k)
{
    switch (k) {
    case CueList::Kind::Soundboard: return S("soundboard");
    case CueList::Kind::Mix:        return S("mix");
    case CueList::Kind::Matrix:     return S("matrix");
    case CueList::Kind::Normal:     break;
    }
    return S("normal");
}

QJsonObject metaOf(const CueList &l)
{
    QJsonObject o { { S("id"), l.id().toString() }, { S("name"), l.name() },
                    { S("kind"), kindName(l.kind()) } };
    if (l.kind() == CueList::Kind::Matrix) o.insert(S("matrix"), l.matrixConfig().toJson());
    return o;
}

QString numberText(double n)
{
    return QString::number(n, 'g', 10);
}

} // namespace

QString OpsDescriber::friendlyField(const QString &key)
{
    static const QHash<QString, QString> names {
        { S("name"), S("name") },           { S("number"), S("number") },
        { S("gainDb"), S("level") },        { S("filePath"), S("file") },
        { S("preWait"), S("pre-wait/post-wait") }, { S("postWait"), S("pre-wait/post-wait") },
        { S("continueMode"), S("continue") }, { S("notes"), S("notes") },
        { S("color"), S("colour") },        { S("armed"), S("armed") },
        { S("trimIn"), S("trim") },         { S("trimOut"), S("trim") },
        { S("trimInSeconds"), S("trim") },  { S("trimOutSeconds"), S("trim") },
        { S("loop"), S("loop") },           { S("pan"), S("pan") },
        { S("fadeInSeconds"), S("fade in") }, { S("fadeOutSeconds"), S("fade out") },
        { S("durationSeconds"), S("duration") }, { S("targetId"), S("target") },
        { S("targetValue"), S("target value") }, { S("linkedCueId"), S("link") },
    };
    return names.value(key, key);
}

void OpsDescriber::reset()
{
    m_primed = false;
    m_cues.clear();
    m_lists.clear();
}

void OpsDescriber::prime(const Workspace *ws)
{
    m_cues.clear();
    m_lists.clear();
    m_primed = true;
    if (!ws) return;
    for (const auto &l : ws->cueLists()) {
        m_lists.append({ l->id(), l->name(), metaOf(*l) });
        for (int r = 0; r < l->cueCount(); ++r)
            if (auto *c = l->cueAt(r)) m_cues.insert(c->id(), { c->number(), c->name(), l->id() });
    }
}

// "cue 12 Thunder" (withName) or "cue 12"; a cue without a number is "cue
// Thunder"; with neither, "a cue".
QString OpsDescriber::labelOf(const QUuid &id, bool withName, const Workspace *ws) const
{
    CueInfo info;
    bool known = false;
    if (auto it = m_cues.constFind(id); it != m_cues.constEnd()) {
        info = it.value();
        known = true;
    } else if (ws) {
        for (const auto &l : ws->cueLists())
            for (int r = 0; r < l->cueCount() && !known; ++r)
                if (auto *c = l->cueAt(r); c && c->id() == id) {
                    info = { c->number(), c->name(), l->id() };
                    known = true;
                }
    }
    if (!known) return S("a cue");
    QStringList parts;
    parts << S("cue");
    if (info.number != 0.0) parts << numberText(info.number);
    if (withName && !info.name.isEmpty()) parts << info.name;
    if (parts.size() == 1) return S("a cue");
    return parts.join(QLatin1Char(' '));
}

QList<OpDescription> OpsDescriber::describe(const QJsonArray &ops, const Workspace *ws)
{
    if (!m_primed) prime(ws);
    QList<OpDescription> out;

    // A cueRemove + cueInsert of one id in a batch is a move.
    QSet<QUuid> removed, inserted;
    for (const auto &v : ops) {
        const auto o = v.toObject();
        const QString kind = o.value(S("op")).toString();
        const QUuid id(o.value(S("id")).toString());
        if (kind == QLatin1String("cueRemove")) removed.insert(id);
        else if (kind == QLatin1String("cueInsert")) inserted.insert(id);
    }

    auto add = [&out](const QUuid &cue, const QUuid &list, const QString &text) {
        out.append({ cue, list, text });
    };

    for (const auto &v : ops) {
        const auto o = v.toObject();
        const QString kind = o.value(S("op")).toString();
        const QUuid listId(o.value(S("list")).toString());
        const QUuid id(o.value(S("id")).toString());

        if (kind == QLatin1String("cueSet")) {
            const QJsonObject fields = o.value(S("fields")).toObject();
            if (fields.isEmpty()) continue;
            CueInfo &info = m_cues[id];
            if (info.list.isNull()) {
                // Not seen before (a primed-late describer): take it from the workspace.
                if (ws)
                    for (const auto &l : ws->cueLists())
                        for (int r = 0; r < l->cueCount(); ++r)
                            if (auto *c = l->cueAt(r); c && c->id() == id)
                                info = { c->number(), c->name(), l->id() };
                if (info.list.isNull()) info.list = listId;
            }
            if (fields.contains(S("name"))) info.name = fields.value(S("name")).toString();
            if (fields.contains(S("number"))) info.number = fields.value(S("number")).toDouble();
            QString text;
            if (fields.size() == 1 && fields.contains(S("name"))) {
                text = S("Renamed %1 to %2").arg(labelOf(id, false, ws), fields.value(S("name")).toString());
            } else {
                QStringList names;
                for (auto it = fields.begin(); it != fields.end(); ++it) {
                    const QString f = friendlyField(it.key());
                    if (!names.contains(f)) names << f;
                }
                names.sort(Qt::CaseInsensitive);   // QJsonObject iterates by key; stable order
                text = S("Changed %1 on %2").arg(names.join(S(", ")), labelOf(id, true, ws));
            }
            add(id, listId, text);

        } else if (kind == QLatin1String("cueInsert")) {
            const QJsonObject payload = o.value(S("payload")).toObject();
            m_cues.insert(id, { payload.value(S("number")).toDouble(), payload.value(S("name")).toString(), listId });
            add(id, listId, removed.contains(id) ? S("Moved %1").arg(labelOf(id, true, ws))
                                                 : S("Added %1").arg(labelOf(id, true, ws)));

        } else if (kind == QLatin1String("cueRemove")) {
            if (inserted.contains(id)) continue;       // the first half of a move
            QString label;
            if (o.contains(S("number")) || o.contains(S("name"))) {
                CueInfo info = m_cues.value(id);
                info.number = o.value(S("number")).toDouble(info.number);
                info.name = o.value(S("name")).toString(info.name);
                m_cues.insert(id, info);
            }
            label = labelOf(id, true, ws);
            m_cues.remove(id);
            add(id, listId, S("Removed %1").arg(label));

        } else if (kind == QLatin1String("lists")) {
            QList<ListInfo> now;
            for (const auto &lv : o.value(S("lists")).toArray()) {
                const auto lo = lv.toObject();
                now.append({ QUuid(lo.value(S("id")).toString()), lo.value(S("name")).toString(), lo });
            }
            auto find = [](const QList<ListInfo> &in, const QUuid &lid) -> const ListInfo * {
                for (const auto &i : in) if (i.id == lid) return &i;
                return nullptr;
            };
            bool anyOther = false;
            for (const auto &n : now) {
                const ListInfo *was = find(m_lists, n.id);
                if (!was) {
                    add({}, n.id, S("Added list %1").arg(n.name));
                    anyOther = true;
                } else if (was->name != n.name) {
                    add({}, n.id, S("Renamed list %1 to %2").arg(was->name, n.name));
                    anyOther = true;
                } else if (was->meta != n.meta) {
                    add({}, n.id, S("Changed list %1").arg(n.name));
                    anyOther = true;
                }
            }
            for (const auto &was : m_lists)
                if (!find(now, was.id)) {
                    add({}, was.id, S("Removed list %1").arg(was.name));
                    anyOther = true;
                    // Its cues are gone from the cache with it.
                    for (auto it = m_cues.begin(); it != m_cues.end();)
                        it = (it.value().list == was.id) ? m_cues.erase(it) : std::next(it);
                }
            if (!anyOther) {
                bool orderChanged = now.size() == m_lists.size();
                if (orderChanged) {
                    orderChanged = false;
                    for (int i = 0; i < now.size(); ++i)
                        if (now[i].id != m_lists[i].id) { orderChanged = true; break; }
                }
                if (orderChanged) add({}, {}, S("Reordered the lists"));
            }
            m_lists = now;

        } else if (kind == QLatin1String("section")) {
            const QString name = o.value(S("name")).toString();
            const QJsonObject data = o.value(S("data")).toObject();
            QString text;
            if (name == QLatin1String("name"))         text = S("Renamed the show to %1").arg(data.value(S("name")).toString());
            else if (name == QLatin1String("patches")) text = S("Changed the patches");
            else if (name == QLatin1String("script"))  text = S("Changed the script");
            else if (name == QLatin1String("cart"))    text = S("Changed the cart");
            else if (name == QLatin1String("mix"))     text = S("Changed the mix channels");
            else if (name == QLatin1String("outputs")) text = S("Changed who plays what");
            else                                       text = S("Changed %1").arg(name);
            add({}, {}, text);
        }
        // anything else (resync markers…): not an edit
    }
    return out;
}

QList<OpDescription> describeOps(const QJsonArray &ops, const Workspace *ws)
{
    OpsDescriber d;
    d.prime(ws);
    return d.describe(ops, ws);
}

} // namespace quewi::core
