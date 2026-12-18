// Collaboration, Part 3 (docs/dev/collaboration.md): a guest's GO fires the
// guest's own standby cue; the host shares only the lists it ticks; each cue
// can choose which computer plays it ("plays on").
#include "MainWindow.h"

#include "GoEngine.h"
#include "License.h"
#include "collab/CollabGuest.h"
#include "collab/CollabHost.h"
#include "collab/WorkspaceJson.h"
#include "core/CollabShare.h"
#include "core/CueList.h"
#include "core/CueListModel.h"
#include "core/OutputRoles.h"
#include "core/UndoCommands.h"
#include "core/Workspace.h"
#include "cues/Cue.h"
#include "osc/OscEngine.h"
#include "ui/CollabDialog.h"
#include "ui/CollabPanel.h"
#include "ui/CueListView.h"
#include "ui/ShareListsEditor.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QSet>
#include <QSettings>
#include <QStatusBar>
#include <QUndoStack>

#include <algorithm>
#include <cstdio>
#include <variant>

using namespace quewi;

namespace {

core::CueList *listById(core::Workspace *ws, const QUuid &id)
{
    if (!ws || id.isNull()) return nullptr;
    for (const auto &l : ws->cueLists())
        if (l->id() == id) return l.get();
    return nullptr;
}

cues::Cue *cueIn(core::CueList *list, const QUuid &id)
{
    if (!list) return nullptr;
    for (int r = 0; r < list->cueCount(); ++r)
        if (auto *c = list->cueAt(r); c && c->id() == id) return c;
    return nullptr;
}

QString numberText(const cues::Cue *c)
{
    return c && c->number() != 0.0 ? QString::number(c->number()) : QString();
}

} // namespace

// ── A guest's GO fires the guest's own cue ──────────────────────────────

void MainWindow::collabGuestGo(cues::Cue *cue, core::CueList *list, bool visible)
{
    Q_UNUSED(visible);
    if (!license::stillValid()) {
        statusBar()->showMessage(tr("quewi needs a valid trial key. Restart quewi to enter one."), 6000);
        return;
    }
    if (!collabGuestJoined()) return;
    if (!m_collabGuest->canGo()) {
        statusBar()->showMessage(tr("Only the host can GO (the host can allow guests to)."), 3000);
        return;
    }
    // A host set to "the host's next cue" (or a 1.3.5 host): a plain GO, and
    // this guest's playhead stays where it is.
    if (!m_collabGuest->goFiresOwnCue()) {
        m_collabGuest->requestGo();
        statusBar()->showMessage(tr("GO sent to the host (it fires its own next cue)"), 1500);
        return;
    }
    if (!cue || !list) {
        statusBar()->showMessage(tr("No cue to fire"), 2000);
        return;
    }
    m_collabGuest->requestGo(cue->id(), list->id());

    // This guest's playhead moves on as a local GO would; the host's doesn't.
    // A Goto jumps to its target, as it does on the host.
    cues::Cue *next = nullptr;
    bool jumped = false;
    if (cue->typeKey() == QLatin1String("goto")) {
        const QUuid target = cue->field(QStringLiteral("targetId")).toUuid();
        if (auto *t = cueIn(list, target)) { next = t; jumped = true; }
    }
    if (!jumped && m_goEngine) next = m_goEngine->standbyAfter(cue);
    setListStandby(list, next);
    refreshListGoStates();
    noteCollabSelection();
    const QString num = numberText(cue);
    statusBar()->showMessage(num.isEmpty() ? tr("GO sent to the host")
                                           : tr("GO %1 sent to the host").arg(num), 1500);
}

void MainWindow::collabFireGuestCue(const QString &byName, const QUuid &cueId, const QUuid &listId)
{
    if (!m_workspace || !m_goEngine) return;
    if (!license::stillValid()) return;
    auto *cue = cueIn(listById(m_workspace.get(), listId), cueId);
    if (!cue) {
        statusBar()->showMessage(tr("%1 pressed GO on a cue this show doesn't have.").arg(byName), 4000);
        return;
    }
    // Exactly that cue, with its normal routing, pre-wait and follow-ons. The
    // host's own playhead stays where the host left it.
    m_goEngine->fire(cue);
    refreshListGoStates();
    const QString label = collabCueLabel(cue->id());
    statusBar()->showMessage(tr("GO %1 from %2").arg(label, byName), 2500);
}

// ── Lists shared with guests ────────────────────────────────────────────

void MainWindow::refreshShareLists()
{
    if (!m_workspace) return;
    auto *share = m_workspace->collabShare();
    QVector<ui::ShareListsEditor::Item> items;
    QString sig;
    for (const auto &l : m_workspace->cueLists()) {
        const bool shared = !share || share->isShared(l->id());
        items.push_back({ l->id(), l->name(), collab::WorkspaceJson::kindName(int(l->kind())), shared });
        sig += l->id().toString() + l->name() + QString::number(int(l->kind())) + (shared ? u'1' : u'0');
    }
    auto feed = [&](QObject *holder, ui::ShareListsEditor *editor) {
        if (!holder || !editor) return;
        if (holder->property("shareSig").toString() == sig) return;   // nothing changed: keep focus / scroll
        holder->setProperty("shareSig", sig);
        editor->setLists(items);
    };
    if (m_collabDialog) feed(m_collabDialog.data(), m_collabDialog->shareEditor());
    if (m_collabPanel) {
        feed(m_collabPanel, m_collabPanel->shareEditor());
        m_collabPanel->setShareVisible(collabHosting());
    }
}

void MainWindow::wireShareLists()
{
    auto set = [this](const QUuid &id, bool shared) {
        if (m_workspace && m_workspace->collabShare()) m_workspace->collabShare()->setShared(id, shared);
        if (collabHosting())
            statusBar()->showMessage(shared ? tr("Shared with guests") : tr("No longer shared with guests"), 2500);
        refreshShareLists();
    };
    // Once per editor (the panel lives as long as the window; each host
    // dialog is new).
    for (ui::ShareListsEditor *editor : { m_collabPanel ? m_collabPanel->shareEditor() : nullptr,
                                          m_collabDialog ? m_collabDialog->shareEditor() : nullptr }) {
        if (!editor || editor->property("shareWired").toBool()) continue;
        editor->setProperty("shareWired", true);
        connect(editor, &ui::ShareListsEditor::sharedChanged, this, set);
    }
}

// ── Plays on ────────────────────────────────────────────────────────────

QList<ui::PlaysOnPicker::Machine> MainWindow::playsOnMachines() const
{
    QList<ui::PlaysOnPicker::Machine> out;
    QSet<QString> seen;
    auto add = [&](const QUuid &id, const QString &name, bool connected) {
        if (id.isNull()) return;
        const QString v = id.toString();
        if (seen.contains(v)) return;
        seen.insert(v);
        out.append({ v, name, connected });
    };
    if (collabHosting()) {
        for (const auto &m : m_collabHost->machines())
            if (!m.host) add(m.id, m.name, m.connected);
    } else if (collabGuestJoined()) {
        // Everyone but the host (the host is "This computer (the host)").
        for (const auto &p : m_collabGuest->people())
            if (!p.host) add(p.machineId, p.name, true);
    }
    // Machines the show already names (a role, or a cue's choice), even when
    // they aren't connected: the show remembers them.
    if (m_workspace) {
        if (auto *roles = m_workspace->outputRoles())
            for (const QUuid &m : roles->roles()) add(m, roles->nameFor(m), false);
        for (const auto &l : m_workspace->cueLists())
            for (int r = 0; r < l->cueCount(); ++r) {
                auto *c = l->cueAt(r);
                const QUuid id(c ? c->playsOn() : QString());
                if (!id.isNull()) add(id, c->playsOnName(), false);
            }
    }
    // A host's own machine is "This computer (the host)", never a name in the list.
    if (collabHosting()) {
        const QString hostV = m_collabHost->hostMachineId().toString();
        out.erase(std::remove_if(out.begin(), out.end(),
                                 [&](const auto &m) { return m.value == hostV; }), out.end());
    }
    return out;
}

void MainWindow::applyPlaysOn(const QList<cues::Cue *> &cueList, const QString &value, const QString &name)
{
    if (!m_workspace || cueList.isEmpty()) return;
    auto *stack = m_workspace->undoStack();
    stack->beginMacro(tr("Set where cues play"));
    for (auto *c : cueList) {
        if (!c) continue;
        if (c->playsOn() != value)
            stack->push(new core::EditCueFieldCommand(c, QStringLiteral("playsOn"), c->playsOn(), value));
        if (c->playsOnName() != name)
            stack->push(new core::EditCueFieldCommand(c, QStringLiteral("playsOnName"), c->playsOnName(), name));
    }
    stack->endMacro();
}

// ── Test hooks (QUEWI_TEST_HOOKS, tests/e2e/collab_part3.py) ────────────
//   /quewi/test/guestGoMode i      host: 1 = guests GO their own cue, 0 = the host's
//   /quewi/test/share s i          host: share (1) / unshare (0) the list with that name
//   /quewi/test/showList s         show the list with that name (cue/add goes there)
//   /quewi/test/playsOn f s        cue number in the shown list; "host", "-" (default)
//                                  or a connected machine's name
//   /quewi/test/collabState        reply /quewi/test/reply/collabState s JSON:
//                                  {standby, list, lists:[names], listStandby:{name: number}}
void MainWindow::registerCollabPart3TestHooks()
{
    if (!qEnvironmentVariableIsSet("QUEWI_TEST_HOOKS") || !m_oscEngine) return;
    auto str = [](const osc::Message &m, int i) -> QString {
        return int(m.args.size()) > i && std::holds_alternative<QString>(m.args[size_t(i)].value)
                   ? std::get<QString>(m.args[size_t(i)].value) : QString();
    };
    auto integer = [](const osc::Message &m, int i) -> int {
        return int(m.args.size()) > i && std::holds_alternative<qint32>(m.args[size_t(i)].value)
                   ? std::get<qint32>(m.args[size_t(i)].value) : -1;
    };
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/guestGoMode"), [this, integer](const osc::Message &m) {
        const bool own = integer(m, 0) != 0;
        QMetaObject::invokeMethod(this, [this, own] {
            m_collabGuestGoOwn = own;
            if (m_collabDialog) m_collabDialog->setGuestGoOwn(own);
            updateCollabState();
        }, Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/share"), [this, str, integer](const osc::Message &m) {
        const QString name = str(m, 0);
        const bool shared = integer(m, 1) != 0;
        QMetaObject::invokeMethod(this, [this, name, shared] {
            if (!m_workspace || !m_workspace->collabShare()) return;
            for (const auto &l : m_workspace->cueLists())
                if (l->name() == name) m_workspace->collabShare()->setShared(l->id(), shared);
            refreshShareLists();
        }, Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/showList"), [this, str](const osc::Message &m) {
        const QString name = str(m, 0);
        QMetaObject::invokeMethod(this, [this, name] {
            if (!m_workspace) return;
            for (const auto &l : m_workspace->cueLists())
                if (l->name() == name) { selectListTab(l.get()); return; }
        }, Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/playsOn"), [this, str](const osc::Message &m) {
        const auto num = osc::firstNumber(m);
        const QString who = str(m, 1);
        if (!num) return;
        QMetaObject::invokeMethod(this, [this, n = *num, who] {
            auto *list = m_model ? m_model->cueList() : nullptr;
            if (!list) return;
            cues::Cue *cue = nullptr;
            for (int r = 0; r < list->cueCount(); ++r)
                if (auto *c = list->cueAt(r); c && qAbs(c->number() - n) < 1e-6) cue = c;
            if (!cue) return;
            if (who == QLatin1String("-")) { applyPlaysOn({ cue }, QString(), QString()); return; }
            if (who == QLatin1String("host")) { applyPlaysOn({ cue }, QStringLiteral("host"), QString()); return; }
            for (const auto &mc : playsOnMachines())
                if (mc.name == who) { applyPlaysOn({ cue }, mc.value, mc.name); return; }
            fprintf(stderr, "PLAYSON: nobody called %s is known\n", qPrintable(who));
        }, Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/collabState"), [this](const osc::Message &) {
        osc::Destination to;
        to.host = m_oscEngine->lastSenderHost();
        to.port = m_oscEngine->lastSenderPort();
        to.transport = osc::Destination::Udp;
        QMetaObject::invokeMethod(this, [this, to] {
            QJsonObject o;
            auto *next = m_cueListView ? m_cueListView->nextCue() : nullptr;
            o.insert(QStringLiteral("standby"), next ? next->number() : -1.0);
            o.insert(QStringLiteral("list"), m_model && m_model->cueList() ? m_model->cueList()->name() : QString());
            QJsonArray lists;
            QJsonObject standbys;
            if (m_workspace)
                for (const auto &l : m_workspace->cueLists()) {
                    lists.append(l->name());
                    auto *s = standbyCueFor(l.get());
                    standbys.insert(l->name(), s ? s->number() : -1.0);
                }
            o.insert(QStringLiteral("lists"), lists);
            o.insert(QStringLiteral("listStandby"), standbys);
            osc::Message r;
            r.address = QStringLiteral("/quewi/test/reply/collabState");
            r.args = { osc::Argument::s(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))) };
            m_oscEngine->sendReply(to, r);
        }, Qt::QueuedConnection);
    });
}
