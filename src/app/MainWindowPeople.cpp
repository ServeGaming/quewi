// Who's who: this computer's name chip (status bar corner), the Edit History
// dock (View → Edit History) and the "who plays what" roles in the host
// dialog / Collaboration panel. See docs/dev/collaboration.md, Part 2.
#include "MainWindow.h"

#include "collab/CollabGuest.h"
#include "collab/CollabHost.h"
#include "collab/Identity.h"
#include "collab/WorkspaceMirror.h"
#include "core/CueList.h"
#include "core/CueListModel.h"
#include "core/EditHistory.h"
#include "core/OutputRoles.h"
#include "core/Workspace.h"
#include "cues/Cue.h"
#include "ui/CollabDialog.h"
#include "ui/CollabPanel.h"
#include "ui/CueListView.h"
#include "ui/HistoryPanel.h"
#include "ui/NameChip.h"
#include "ui/RolesEditor.h"

#include <QAction>
#include <QDockWidget>
#include <QInputDialog>
#include <QMenu>
#include <QStatusBar>

using namespace quewi;

void MainWindow::setupPeople(QMenu *viewMenu)
{
    // ── The name chip ───────────────────────────────────────────────────
    m_nameChip = new ui::NameChip(this);
    m_nameChip->setObjectName(QStringLiteral("nameChip"));
    refreshNameChip();
    statusBar()->addPermanentWidget(m_nameChip);
    connect(m_nameChip, &ui::NameChip::clicked, this, [this] {
        if (collabHosting() || collabGuestJoined()) {
            m_collabDock->show();
            m_collabDock->raise();
            return;
        }
        QMenu menu(this);
        menu.addAction(tr("Host this show…"), this, &MainWindow::showHostDialog);
        menu.addAction(tr("Join a show…"), this, &MainWindow::showJoinDialog);
        menu.addSeparator();
        menu.addAction(tr("Rename this computer…"), this, [this] {
            bool ok = false;
            const QString name = QInputDialog::getText(
                this, tr("Rename this computer"),
                tr("The name others see in a shared show:"), QLineEdit::Normal,
                collab::Identity::myName(), &ok).trimmed();
            if (ok && !name.isEmpty()) {
                collab::Identity::setMyName(name.left(40));
                refreshNameChip();
            }
        });
        menu.exec(m_nameChip->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
    });

    // ── Edit History ────────────────────────────────────────────────────
    m_history = new core::EditHistory(this);
    m_historyPanel = new ui::HistoryPanel(this);
    m_historyDock = new QDockWidget(tr("Edit History"), this);
    m_historyDock->setObjectName(QStringLiteral("historyDock"));
    m_historyDock->setWidget(m_historyPanel);
    m_historyDock->setAllowedAreas(Qt::AllDockWidgetAreas);
    m_historyDock->setFeatures(QDockWidget::DockWidgetMovable
                               | QDockWidget::DockWidgetFloatable
                               | QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::RightDockWidgetArea, m_historyDock);
    m_historyDock->hide();
    if (viewMenu) {
        auto *act = m_historyDock->toggleViewAction();
        act->setText(tr("Edit &History"));
        viewMenu->addAction(act);
    }
    auto rowOf = [](const core::EditHistory::Entry &e) {
        return ui::HistoryRow{ e.when, e.whoId, e.whoName, e.cueId, e.text };
    };
    connect(m_history, &core::EditHistory::entryAdded, this, [this, rowOf](int i) {
        if (i >= 0 && i < m_history->count()) m_historyPanel->appendRow(rowOf(m_history->entries().at(i)));
    });
    connect(m_history, &core::EditHistory::cleared, m_historyPanel, &ui::HistoryPanel::clear);
    connect(m_historyPanel, &ui::HistoryPanel::cueActivated, this, &MainWindow::selectCueById);
    resetHistoryFeed(true);
}

void MainWindow::refreshNameChip()
{
    if (!m_nameChip) return;
    m_nameChip->setName(collab::Identity::myName());
    m_nameChip->setColor(ui::CollabPanel::colorFor(collab::Identity::machineId()));
    if (collabHosting())
        m_nameChip->setSessionText(tr("Hosting"));
    else if (collabGuestJoined())
        m_nameChip->setSessionText(tr("Joined %1").arg(m_collabGuest->hostName()));
    else
        m_nameChip->setSessionText({});
}

// Where history comes from: on its own, this computer's edits (a local
// mirror); hosting, CollabHost::changesApplied (the host's and every guest's,
// attributed); joined, CollabGuest::changesReceived (everyone's, mine
// included). Never two feeds at once, or edits would be counted twice.
void MainWindow::resetHistoryFeed(bool clear)
{
    if (!m_history || !m_workspace) return;
    if (clear) m_history->clear();
    m_history->setWorkspace(m_workspace.get());
    m_historyMirror.reset();
    if (!collabHosting() && !collabGuestJoined()) {
        m_historyMirror = std::make_unique<collab::WorkspaceMirror>(m_workspace.get());
        connect(m_historyMirror.get(), &collab::WorkspaceMirror::opsReady, this,
                [this](const QJsonArray &ops) {
            m_history->addOps(ops, m_workspace.get(), collab::Identity::machineId(),
                              collab::Identity::myName());
        });
    }
}

void MainWindow::selectCueById(const QUuid &cueId)
{
    if (cueId.isNull() || !m_workspace) return;
    for (const auto &list : m_workspace->cueLists())
        for (int r = 0; r < list->cueCount(); ++r)
            if (auto *c = list->cueAt(r); c && c->id() == cueId) {
                selectListTab(list.get());
                if (m_model && m_cueListView) {
                    const auto idx = m_model->indexForCue(c);
                    if (idx.isValid()) {
                        m_cueListView->setCurrentIndex(idx);
                        m_cueListView->scrollTo(idx);
                    }
                }
                return;
            }
    statusBar()->showMessage(tr("That cue isn't in the show any more."), 3000);
}

// ── Who plays what ──────────────────────────────────────────────────────

QString MainWindow::rolesLine() const
{
    if (!m_workspace || !m_workspace->outputRoles()) return {};
    auto *roles = m_workspace->outputRoles();
    if (roles->isEmpty()) return {};
    const QUuid me = collab::Identity::machineId();
    QStringList parts;
    for (const QString &role : core::OutputRoles::roleNames()) {
        const QUuid who = roles->machineFor(role);
        const QString name = who.isNull() ? tr("the host")
                           : who == me    ? tr("this computer")
                                          : roles->nameFor(who);
        parts << QStringLiteral("%1: %2").arg(ui::RolesEditor::roleTitle(role), name);
    }
    return parts.join(QStringLiteral(" · "));
}

void MainWindow::refreshRoles()
{
    if (m_collabPanel) m_collabPanel->setRolesLine(rolesLine());
    auto *dlg = m_collabDialog.data();
    auto *editor = dlg ? dlg->rolesEditor() : nullptr;
    if (!editor || !m_workspace || !m_workspace->outputRoles()) return;
    QVector<ui::RolesEditor::Machine> machines;
    const QUuid me = collab::Identity::machineId();
    if (m_collabHost) {
        for (const auto &m : m_collabHost->machines())
            machines.push_back({ m.id, m.name, m.connected, m.host });
    }
    const bool hostListed = std::any_of(machines.cbegin(), machines.cend(),
                                        [](const auto &m) { return m.isHost; });
    if (!hostListed) machines.prepend({ me, collab::Identity::myName(), true, true });
    editor->setMachines(machines);
    for (const QString &role : core::OutputRoles::roleNames())
        editor->setAssignment(role, m_workspace->outputRoles()->machineFor(role));
}

void MainWindow::wireRolesEditor(ui::CollabDialog *dlg)
{
    auto *editor = dlg ? dlg->rolesEditor() : nullptr;
    if (!editor) return;
    connect(editor, &ui::RolesEditor::assignmentChanged, this,
            [this, editor](const QString &role, const QUuid &machine) {
        if (!m_workspace || !m_workspace->outputRoles()) return;
        QString name;
        for (const auto &m : editor->machines())
            if (m.id == machine) name = m.name;
        // "This computer" (null, or the host's own id) = unassigned: the host plays it.
        const bool here = machine.isNull() || machine == collab::Identity::machineId();
        m_workspace->outputRoles()->setRole(role, here ? QUuid() : machine, here ? QString() : name);
    });
    refreshRoles();
}
