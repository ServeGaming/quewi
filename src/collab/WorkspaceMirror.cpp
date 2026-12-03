#include "collab/WorkspaceMirror.h"

#include "collab/WorkspaceJson.h"
#include "core/CartGrid.h"
#include "core/CueList.h"
#include "core/OutputRoles.h"
#include "core/PatchManager.h"
#include "core/ScriptModel.h"
#include "core/UndoCommands.h"
#include "core/Workspace.h"
#include "cues/Cue.h"
#include "mix/MixShow.h"
#include "show/ShowFile.h"

#include <QTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QSet>
#include <QStringList>
#include <QUuid>

#include <utility>

namespace quewi::collab {

namespace {

using core::CueList;

QString S(const char *s) { return QString::fromLatin1(s); }

CueList *findList(const core::Workspace &ws, const QUuid &id)
{
    for (const auto &l : ws.cueLists())
        if (l->id() == id) return l.get();
    return nullptr;
}

cues::Cue *findCue(const CueList &list, const QUuid &id, int *rowOut = nullptr)
{
    for (int r = 0; r < list.cueCount(); ++r) {
        auto *c = list.cueAt(r);
        if (c->id() == id) {
            if (rowOut) *rowOut = r;
            return c;
        }
    }
    if (rowOut) *rowOut = -1;
    return nullptr;
}

QJsonValue idOrNull(const QUuid &id)
{
    return id.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(id.toString());
}

} // namespace

WorkspaceMirror::WorkspaceMirror(core::Workspace *ws, QObject *parent)
    : QObject(parent), m_ws(ws)
{
    if (!ws) return;

    for (const auto &l : ws->cueLists()) attachList(l.get());
    m_lastLists = currentLists();
    for (const auto &n : WorkspaceJson::sectionNames())
        m_lastSection.insert(n, WorkspaceJson::section(*ws, n));

    connect(ws, &core::Workspace::cueListsChanged, this, &WorkspaceMirror::onListsChanged);
    connect(ws, &core::Workspace::nameChanged, this, [this] { onSectionChanged(S("name")); });
    if (auto *p = ws->patches())
        connect(p, &core::PatchManager::patchesChanged, this,
                [this] { onSectionChanged(S("patches")); });
    if (auto *sc = ws->scriptModel()) {
        connect(sc, &core::ScriptModel::scriptChanged, this, [this] { onSectionChanged(S("script")); });
        connect(sc, &core::ScriptModel::annotationsChanged, this, [this] { onSectionChanged(S("script")); });
    }
    if (auto *c = ws->cart())
        connect(c, &core::CartGrid::modified, this, [this] { onSectionChanged(S("cart")); });
    if (auto *o = ws->outputRoles())
        connect(o, &core::OutputRoles::changed, this, [this] { onSectionChanged(S("outputs")); });
    if (auto *m = ws->mixShow()) {
        connect(m, &mix::MixShow::channelsChanged, this, [this] { onSectionChanged(S("mix")); });
        connect(m, &mix::MixShow::ensemblesChanged, this, [this] { onSectionChanged(S("mix")); });
        connect(m, &mix::MixShow::dcaCountChanged, this, [this] { onSectionChanged(S("mix")); });
    }
}

WorkspaceMirror::~WorkspaceMirror() = default;

QStringList WorkspaceMirror::derivedKeys(const QString &cueType)
{
    if (cueType == QLatin1String("audio")) return { S("durationSeconds") };
    if (cueType == QLatin1String("video")) return { S("sound.durationSeconds") };
    return {};
}

QJsonObject WorkspaceMirror::stripDerived(const QString &cueType, QJsonObject payload)
{
    for (const QString &key : derivedKeys(cueType)) {
        const int dot = int(key.indexOf(QLatin1Char('.')));
        if (dot < 0) {
            payload.remove(key);
        } else {
            const QString outer = key.left(dot);
            if (payload.value(outer).isObject()) {
                QJsonObject inner = payload.value(outer).toObject();
                inner.remove(key.mid(dot + 1));
                payload.insert(outer, inner);
            }
        }
    }
    return payload;
}

bool WorkspaceMirror::hasRealChange(const QJsonArray &ops) const
{
    for (const auto &v : ops) {
        const auto op = v.toObject();
        if (op.value(S("op")).toString() != QLatin1String("cueSet")) return true;
        QString type;
        if (m_ws) {
            if (auto *list = findList(*m_ws, QUuid(op.value(S("list")).toString())))
                if (auto *cue = findCue(*list, QUuid(op.value(S("id")).toString()))) type = cue->typeKey();
        }
        if (!stripDerived(type, op.value(S("fields")).toObject()).isEmpty()) return true;
    }
    return false;
}

QJsonArray WorkspaceMirror::currentLists() const
{
    QJsonArray a;
    if (m_ws)
        for (const auto &l : m_ws->cueLists()) a.append(WorkspaceJson::listMeta(*l));
    return a;
}

// ── Watching ────────────────────────────────────────────────────────────

void WorkspaceMirror::attachList(CueList *list)
{
    if (!list || m_attached.contains(list)) return;
    m_attached.insert(list);

    connect(list, &CueList::cueInserted, this, [this, list](int row) { onCueInserted(list, row); });
    connect(list, &CueList::aboutToRemoveCue, this, [this, list](int row) { onCueAboutToRemove(list, row); });
    connect(list, &CueList::cueRemoved, this, [this, list](int row) { onCueRemoved(list, row); });
    connect(list, &CueList::nameChanged, this, &WorkspaceMirror::onListsChanged);
    connect(list, &CueList::matrixConfigChanged, this, &WorkspaceMirror::onListsChanged);

    for (int r = 0; r < list->cueCount(); ++r) attachCue(list, list->cueAt(r));
}

void WorkspaceMirror::detachList(CueList *list)
{
    if (!list || !m_attached.contains(list)) return;
    disconnect(list, nullptr, this, nullptr);
    for (int r = 0; r < list->cueCount(); ++r) {
        auto *cue = list->cueAt(r);
        disconnect(cue, &cues::Cue::changed, this, nullptr);
        m_lastPayload.remove(cue->id());
        m_cueList.remove(cue->id());
    }
    m_removing.remove(list);
    m_attached.remove(list);
}

void WorkspaceMirror::attachCue(CueList *list, cues::Cue *cue)
{
    if (!cue) return;
    disconnect(cue, &cues::Cue::changed, this, nullptr);
    connect(cue, &cues::Cue::changed, this, [this, cue] { onCueChanged(cue); });
    m_lastPayload.insert(cue->id(), stripDerived(cue->typeKey(), cue->toPayload()));
    m_cueList.insert(cue->id(), list->id());
}

void WorkspaceMirror::onCueInserted(CueList *list, int row)
{
    auto *cue = list->cueAt(row);
    if (!cue) return;
    attachCue(list, cue);

    QJsonObject op {
        { S("op"),      S("cueInsert") },
        { S("list"),    list->id().toString() },
        { S("after"),   row > 0 ? idOrNull(list->cueAt(row - 1)->id()) : QJsonValue(QJsonValue::Null) },
        { S("id"),      cue->id().toString() },
        { S("type"),    cue->typeKey() },
        { S("payload"), m_lastPayload.value(cue->id()) },
    };
    queue(op);
}

void WorkspaceMirror::onCueAboutToRemove(CueList *list, int row)
{
    auto *cue = list->cueAt(row);
    if (!cue) return;
    m_removing.insert(list, cue->id());
    disconnect(cue, &cues::Cue::changed, this, nullptr);
}

void WorkspaceMirror::onCueRemoved(CueList *list, int /*row*/)
{
    const QUuid id = m_removing.take(list);
    if (id.isNull()) return;
    // number + name ride along (appliers ignore them) so the edit history can
    // say which cue was removed.
    const QJsonObject last = m_lastPayload.take(id);
    m_cueList.remove(id);
    queue({ { S("op"), S("cueRemove") }, { S("list"), list->id().toString() }, { S("id"), id.toString() },
            { S("number"), last.value(S("number")) }, { S("name"), last.value(S("name")) } });
}

void WorkspaceMirror::onCueChanged(cues::Cue *cue)
{
    const QUuid id = cue->id();
    auto it = m_lastPayload.find(id);
    if (it == m_lastPayload.end()) return;

    const QJsonObject now = stripDerived(cue->typeKey(), cue->toPayload());
    const QJsonObject &last = it.value();
    QJsonObject fields;
    for (auto n = now.begin(); n != now.end(); ++n)
        if (!last.contains(n.key()) || last.value(n.key()) != n.value())
            fields.insert(n.key(), n.value());
    for (auto o = last.begin(); o != last.end(); ++o)
        if (!now.contains(o.key())) fields.insert(o.key(), QJsonValue(QJsonValue::Null));

    if (fields.isEmpty()) return;   // nothing saved changed (decoding, a voice starting…)
    it.value() = now;
    queue({ { S("op"),     S("cueSet") },
            { S("list"),   m_cueList.value(id).toString() },
            { S("id"),     id.toString() },
            { S("fields"), fields } });
}

void WorkspaceMirror::onListsChanged()
{
    if (!m_ws) return;

    QSet<CueList *> now;
    for (const auto &l : m_ws->cueLists()) now.insert(l.get());
    for (auto *l : QList<CueList *>(m_attached.begin(), m_attached.end()))
        if (!now.contains(l)) detachList(l);
    for (const auto &l : m_ws->cueLists()) {
        if (m_attached.contains(l.get())) continue;
        attachList(l.get());
        if (l->cueCount() > 0) m_announce.append(l->id());
    }
    if (m_holdLists > 0) return;

    const QJsonArray cur = currentLists();
    if (cur != m_lastLists) {
        m_lastLists = cur;
        queue({ { S("op"), S("lists") }, { S("lists"), cur } });
    }

    // A list that arrived already holding cues (the receiver adds it empty).
    const auto announce = std::exchange(m_announce, {});
    for (const auto &lid : announce) {
        auto *p = findList(*m_ws, lid);
        if (!p || !m_attached.contains(p)) continue;
        for (int r = 0; r < p->cueCount(); ++r) {
            auto *cue = p->cueAt(r);
            queue({ { S("op"),      S("cueInsert") },
                    { S("list"),    p->id().toString() },
                    { S("after"),   r > 0 ? idOrNull(p->cueAt(r - 1)->id()) : QJsonValue(QJsonValue::Null) },
                    { S("id"),      cue->id().toString() },
                    { S("type"),    cue->typeKey() },
                    { S("payload"), m_lastPayload.value(cue->id()) } });
        }
    }
}

void WorkspaceMirror::onSectionChanged(const QString &name)
{
    if (!m_ws) return;
    const QJsonObject data = WorkspaceJson::section(*m_ws, name);
    if (m_lastSection.contains(name) && m_lastSection.value(name) == data) return;
    m_lastSection.insert(name, data);
    queue({ { S("op"), S("section") }, { S("name"), name }, { S("data"), data } });
}

// ── Output ──────────────────────────────────────────────────────────────

void WorkspaceMirror::queue(const QJsonObject &op)
{
    if (m_muted || m_applying > 0) return;

    // Several edits to one cue in a turn travel as one cueSet.
    if (op.value(S("op")).toString() == QLatin1String("cueSet")) {
        const auto id = op.value(S("id"));
        for (int i = int(m_pending.size()) - 1; i >= 0; --i) {
            auto o = m_pending.at(i).toObject();
            if (o.value(S("id")) != id) continue;
            if (o.value(S("op")).toString() == QLatin1String("cueSet")) {
                auto fields = o.value(S("fields")).toObject();
                const auto more = op.value(S("fields")).toObject();
                for (auto it = more.begin(); it != more.end(); ++it) fields.insert(it.key(), it.value());
                o.insert(S("fields"), fields);
                m_pending.replace(i, o);
                return;
            }
            break;   // an insert/remove of this cue sits in between: keep the order
        }
    }
    m_pending.append(op);
    scheduleFlush();
}

void WorkspaceMirror::scheduleFlush()
{
    if (m_flushScheduled) return;
    m_flushScheduled = true;
    QTimer::singleShot(0, this, [this] { flush(); });
}

void WorkspaceMirror::flush()
{
    m_flushScheduled = false;
    if (m_pending.isEmpty()) return;
    const QJsonArray batch = std::exchange(m_pending, {});
    emit opsReady(batch);
}

// ── Input ───────────────────────────────────────────────────────────────

void WorkspaceMirror::applyLists(const QJsonArray &desired)
{
    ++m_holdLists;

    for (const auto &v : desired) {
        const auto d = v.toObject();
        const QUuid id(d.value(S("id")).toString());
        if (findList(*m_ws, id)) continue;
        auto l = std::make_unique<CueList>(d.value(S("name")).toString());
        l->setId(id);
        l->setKind(static_cast<CueList::Kind>(WorkspaceJson::kindFromName(d.value(S("kind")).toString())));
        if (l->kind() == CueList::Kind::Matrix)
            l->setMatrixConfig(core::matrix::Config::fromJson(d.value(S("matrix")).toObject()));
        m_ws->addCueList(std::move(l));
    }

    // Never remove the last list (an empty "lists" op is ignored).
    if (!desired.isEmpty()) {
        QSet<QUuid> want;
        for (const auto &v : desired) want.insert(QUuid(v.toObject().value(S("id")).toString()));
        QList<QUuid> drop;
        for (const auto &l : m_ws->cueLists())
            if (!want.contains(l->id())) drop.append(l->id());
        for (const auto &id : drop) m_ws->takeCueList(id);
    }

    for (const auto &v : desired) {
        const auto d = v.toObject();
        auto *l = findList(*m_ws, QUuid(d.value(S("id")).toString()));
        if (!l) continue;
        l->setName(d.value(S("name")).toString());
        l->setKind(static_cast<CueList::Kind>(WorkspaceJson::kindFromName(d.value(S("kind")).toString())));
        if (l->kind() == CueList::Kind::Matrix)
            l->setMatrixConfig(core::matrix::Config::fromJson(d.value(S("matrix")).toObject()));
    }

    for (int i = 0; i < desired.size(); ++i) {
        const QUuid id(desired.at(i).toObject().value(S("id")).toString());
        int cur = -1;
        for (int k = 0; k < int(m_ws->cueLists().size()); ++k)
            if (m_ws->cueLists()[size_t(k)]->id() == id) { cur = k; break; }
        if (cur >= 0 && cur != i) m_ws->moveCueList(cur, i);
    }

    --m_holdLists;
    onListsChanged();
}

WorkspaceMirror::ApplyResult WorkspaceMirror::applyOps(const QJsonArray &ops, bool undo,
                                                       const QString &undoText)
{
    ApplyResult res;
    if (!m_ws) {
        res.ok = false;
        res.error = S("no workspace");
        return res;
    }
    core::Workspace &ws = *m_ws;
    auto fail = [&](const QString &e) {
        if (res.ok) { res.ok = false; res.error = e; }
    };

    if (!undo) ++m_applying;
    bool macroOpen = false;
    auto push = [&](QUndoCommand *cmd) {
        if (!macroOpen) {
            ws.undoStack()->beginMacro(undoText.isEmpty() ? tr("Collaborator edit") : undoText);
            macroOpen = true;
        }
        ws.undoStack()->push(cmd);
    };

    // A cueRemove with a cueInsert of the same cue in the same list later in
    // the batch is the first half of a move: skip it, the insert repositions
    // the existing cue (a playing cue isn't destroyed).
    QSet<int> moveHalves;
    {
        QSet<int> usedInserts;
        for (int i = 0; i < ops.size(); ++i) {
            const auto a = ops.at(i).toObject();
            if (a.value(S("op")).toString() != QLatin1String("cueRemove")) continue;
            for (int j = i + 1; j < ops.size(); ++j) {
                const auto b = ops.at(j).toObject();
                if (usedInserts.contains(j) || b.value(S("op")).toString() != QLatin1String("cueInsert")) continue;
                if (b.value(S("id")) == a.value(S("id")) && b.value(S("list")) == a.value(S("list"))) {
                    moveHalves.insert(i);
                    usedInserts.insert(j);
                    break;
                }
            }
        }
    }

    // Replace a cue's payload as a whole.
    auto setPayload = [&](cues::Cue *cue, const QJsonObject &payload) {
        const QJsonObject cur = cue->toPayload();
        const QString type = cue->typeKey();
        if (stripDerived(type, cur) == stripDerived(type, payload)) return;
        if (undo) {
            push(new core::SetCuePayloadCommand(cue, cur, payload));
        } else {
            cue->fromPayload(payload);
            cue->notifyChanged();
        }
        m_lastPayload.insert(cue->id(), stripDerived(type, cue->toPayload()));
    };

    for (int i = 0; i < ops.size(); ++i) {
        const auto op = ops.at(i).toObject();
        const QString kind = op.value(S("op")).toString();

        if (kind == QLatin1String("cueSet")) {
            auto *list = findList(ws, QUuid(op.value(S("list")).toString()));
            if (!list) { fail(S("cueSet: unknown list")); continue; }
            auto *cue = findCue(*list, QUuid(op.value(S("id")).toString()));
            if (!cue) { fail(S("cueSet: unknown cue")); continue; }
            QJsonObject merged = cue->toPayload();
            const auto fields = op.value(S("fields")).toObject();
            for (auto it = fields.begin(); it != fields.end(); ++it) {
                if (it.value().isNull()) merged.remove(it.key());
                else merged.insert(it.key(), it.value());
            }
            setPayload(cue, merged);

        } else if (kind == QLatin1String("cueInsert")) {
            auto *list = findList(ws, QUuid(op.value(S("list")).toString()));
            if (!list) { fail(S("cueInsert: unknown list")); continue; }
            const QUuid id(op.value(S("id")).toString());
            const QUuid afterId(op.value(S("after")).toString());   // null UUID = top
            const QString type = op.value(S("type")).toString();
            const QJsonObject payload = op.value(S("payload")).toObject();

            int row = -1;
            auto *existing = findCue(*list, id, &row);
            if (existing && existing->typeKey() != type) {
                // Same id, different type (a cue converted in place): replace it.
                if (undo) push(new core::RemoveCueCommand(list, row));
                else list->takeCue(row);
                res.structural = true;
                existing = nullptr;
            }

            if (existing) {
                // Already here: a move (or an echo of our own insert). Find the
                // row it should end up on once it is out of the way.
                int target = row;
                if (!afterId.isNull()) {
                    int afterRow = -1;
                    auto *after = findCue(*list, afterId, &afterRow);
                    if (after && after != existing)
                        target = afterRow - (row < afterRow ? 1 : 0) + 1;
                } else {
                    target = 0;
                }
                if (target != row) {
                    if (undo) {
                        push(new core::MoveCueCommand(list, row, target > row ? target + 1 : target));
                    } else if (auto c = list->takeCue(row)) {
                        list->insertCue(target, std::move(c));
                    }
                    res.structural = true;
                }
                setPayload(existing, payload);
                continue;
            }

            auto cue = show::ShowFile::cueFromTypeAndPayload(type, payload);
            if (!cue) { fail(S("cueInsert: cannot build cue")); continue; }
            if (!id.isNull()) cue->setId(id);
            int at = 0;
            if (!afterId.isNull()) {
                int afterRow = -1;
                findCue(*list, afterId, &afterRow);
                at = afterRow >= 0 ? afterRow + 1 : list->cueCount();   // unknown: append
            }
            if (undo) push(new core::InsertCueCommand(list, at, std::move(cue)));
            else list->insertCue(at, std::move(cue));
            res.structural = true;

        } else if (kind == QLatin1String("cueRemove")) {
            auto *list = findList(ws, QUuid(op.value(S("list")).toString()));
            if (!list) { fail(S("cueRemove: unknown list")); continue; }
            if (moveHalves.contains(i)) continue;
            int row = -1;
            // Already gone is fine (the echo of a removal we made ourselves).
            if (!findCue(*list, QUuid(op.value(S("id")).toString()), &row)) continue;
            if (undo) push(new core::RemoveCueCommand(list, row));
            else list->takeCue(row);
            res.structural = true;

        } else if (kind == QLatin1String("lists")) {
            const auto desired = op.value(S("lists")).toArray();
            const auto before = currentLists();
            QSet<QUuid> idsBefore;
            for (const auto &l : ws.cueLists()) idsBefore.insert(l->id());
            applyLists(desired);
            if (currentLists() != before) res.structural = true;
            QSet<QUuid> idsAfter;
            for (const auto &l : ws.cueLists()) idsAfter.insert(l->id());
            for (const auto &id : idsBefore)
                if (!idsAfter.contains(id)) res.listRemoved = true;

        } else if (kind == QLatin1String("section")) {
            const QString name = op.value(S("name")).toString();
            const QJsonObject data = op.value(S("data")).toObject();
            if (!WorkspaceJson::sectionNames().contains(name)) { fail(S("section: unknown name")); continue; }
            if (WorkspaceJson::section(ws, name) != data) WorkspaceJson::applySection(ws, name, data);
            // Some sections change without a signal we watch: settle the cache
            // (and, unguarded, emit) from the result.
            onSectionChanged(name);

        } else {
            fail(S("unknown op '%1'").arg(kind));
        }
    }

    if (macroOpen) ws.undoStack()->endMacro();
    // Undo commands hold raw CueList* / row numbers: once a list is gone they
    // would dangle. (MainWindow::removeCueListAt does the same.)
    if (res.listRemoved) ws.undoStack()->clear();
    if (!undo) --m_applying;
    return res;
}

} // namespace quewi::collab
