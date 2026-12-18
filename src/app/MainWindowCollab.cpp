// Collaboration: host this show / join a show on the local network
// (docs/dev/collaboration.md). The MainWindow side: menus, the dialog and
// panel, feeding the host's state out, and running a guest (its mirror
// workspace, GO / Panic / Save going to the host, read-only when the host says).
#include "MainWindow.h"

#include "GoEngine.h"
#include "audio/AudioCue.h"
#include "collab/CollabGuest.h"
#include "collab/CollabHost.h"
#include "collab/Identity.h"
#include "core/CueList.h"
#include "core/CueListModel.h"
#include "core/OutputRoles.h"
#include "core/Workspace.h"
#include "core/EditHistory.h"
#include "core/OutputRoles.h"
#include "cues/Cue.h"
#include "ui/CollabDialog.h"
#include "ui/ActiveCuesPanel.h"
#include "ui/CollabPanel.h"
#include "ui/CueListView.h"
#include "ui/Inspector.h"
#include "ui/TransportBar.h"
#include "osc/OscEngine.h"
#include "ui/MixView.h"
#include "ui/Notifications.h"
#include "video/VideoCue.h"

#include <QAction>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPushButton>
#include <cstdio>
#include <QSignalBlocker>
#include <QMetaObject>
#include <QPixmap>
#include <QPointer>
#include <QVariant>
#include <QDockWidget>
#include <QFileInfo>
#include <QHostInfo>
#include <QMenu>
#include <QScrollArea>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QLineEdit>
#include <QSettings>
#include <QStatusBar>
#include <QSysInfo>
#include <QTimer>
#include <QUndoStack>

using namespace quewi;

namespace {
QString computerName()
{
    const QString n = QSysInfo::machineHostName();
    return n.isEmpty() ? QStringLiteral("quewi") : n;
}
} // namespace

void MainWindow::setupCollab(QMenu *toolsMenu)
{
    toolsMenu->addSeparator();
    m_actHost  = toolsMenu->addAction(tr("&Host this show…"), this, &MainWindow::showHostDialog);
    m_actJoin  = toolsMenu->addAction(tr("&Join a show…"), this, &MainWindow::showJoinDialog);
    m_actLeave = toolsMenu->addAction(tr("&Leave the session"), this, &MainWindow::leaveCollab);
    m_actLeave->setEnabled(false);

    m_collabPanel = new ui::CollabPanel(this);
    m_collabDock = new QDockWidget(tr("Collaboration"), this);
    m_collabDock->setObjectName(QStringLiteral("collabDock"));
    m_collabDock->setWidget(m_collabPanel);
    m_collabDock->setAllowedAreas(Qt::AllDockWidgetAreas);
    m_collabDock->setFeatures(QDockWidget::DockWidgetMovable
                              | QDockWidget::DockWidgetFloatable
                              | QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::RightDockWidgetArea, m_collabDock);
    m_collabDock->hide();
    connect(m_collabPanel, &ui::CollabPanel::leaveRequested, this, &MainWindow::leaveCollab);

    // The host's standby / playing / lock / dirty, to the guests. Cheap: the
    // host only sends when something changed.
    m_collabStateTimer = new QTimer(this);
    m_collabStateTimer->setInterval(150);
    connect(m_collabStateTimer, &QTimer::timeout, this, &MainWindow::updateCollabState);

    // Part 3: which cue a guest's GO fires (remembered on this computer), the
    // panel's "Shared with guests" ticks, and the cue list's "Plays on ▸".
    m_collabGuestGoOwn = QSettings(QStringLiteral("ServeGaming"), QStringLiteral("quewi"))
                             .value(QStringLiteral("collab/guestGoOwn"), true).toBool();
    wireShareLists();
    if (m_cueListView)
        m_cueListView->setPlaysOnProvider([this] { return playsOnMachines(); });
}

QString MainWindow::collabCueLabel(const QUuid &id) const
{
    if (id.isNull() || !m_workspace) return {};
    for (const auto &list : m_workspace->cueLists())
        for (int r = 0; r < list->cueCount(); ++r)
            if (auto *c = list->cueAt(r); c && c->id() == id) {
                const QString num = c->number() == 0.0 ? QString() : QString::number(c->number());
                const QString name = c->name().isEmpty() ? c->typeName() : c->name();
                return num.isEmpty() ? name : QStringLiteral("%1 · %2").arg(num, name);
            }
    return {};
}

bool MainWindow::collabGuestJoined() const
{
    return m_collabGuest && m_collabGuest->isJoined();
}

bool MainWindow::collabHosting() const
{
    return m_collabHost && m_collabHost->isRunning();
}

bool MainWindow::collabBlocksLocalFire()
{
    if (!collabGuestJoined()) return false;
    statusBar()->showMessage(tr("Joined %1's show: cues run on the host.")
                                 .arg(m_collabGuest->hostName()), 3000);
    return true;
}

bool MainWindow::collabGuestRefusesSwap()
{
    if (!collabGuestJoined()) return false;
    statusBar()->showMessage(tr("You're in %1's show. Leave the session first "
                                "(Tools → Leave the session).").arg(m_collabGuest->hostName()), 5000);
    return true;
}

void MainWindow::collabKeepFetchedFiles()
{
    if (!m_workspace) return;
    for (const auto &list : m_workspace->cueLists())
        for (int r = 0; r < list->cueCount(); ++r) {
            auto *c = list->cueAt(r);
            if (!c) continue;
            const QString hostPath = c->field(QStringLiteral("filePath")).toString();
            if (hostPath.isEmpty() || QFileInfo::exists(hostPath)) continue;
            const QString cached = collab::CollabGuest::cachePathFor(hostPath);
            if (QFileInfo::exists(cached)) c->setField(QStringLiteral("filePath"), cached);
        }
}

// ── Hosting ─────────────────────────────────────────────────────────────────

bool MainWindow::startHosting(quint16 port, const QString &code)
{
    if (collabGuestJoined()) {
        statusBar()->showMessage(tr("Leave the show you joined before hosting one."), 4000);
        return false;
    }
    ensureCollabHost();
    // This computer's funny name and machine id (shared outputs, edit history).
    m_collabHost->setIdentity(collab::Identity::machineId(), collab::Identity::myName());
    if (!code.isEmpty()) m_collabHost->setCode(code);
    // Test hook: start with "Guests can GO" on.
    if (qEnvironmentVariableIsSet("QUEWI_COLLAB_ALLOW_GO")) m_collabAllowGo = true;
    // Test hook: QUEWI_COLLAB_GUEST_GO=host|own — which cue a guest's GO fires.
    if (qEnvironmentVariableIsSet("QUEWI_COLLAB_GUEST_GO"))
        m_collabGuestGoOwn = qEnvironmentVariable("QUEWI_COLLAB_GUEST_GO") != QLatin1String("host");
    if (!m_collabHost->isRunning()
        && !m_collabHost->start(m_workspace.get(), computerName(), port,
                                // Test copies listen on this computer only
                                // (no firewall prompt): QUEWI_COLLAB_BIND=127.0.0.1.
                                qEnvironmentVariableIsSet("QUEWI_COLLAB_BIND")
                                    ? QHostAddress(qEnvironmentVariable("QUEWI_COLLAB_BIND"))
                                    : QHostAddress(QHostAddress::AnyIPv4))) {
        statusBar()->showMessage(tr("Couldn't host: %1").arg(m_collabHost->error()), 8000);
        return false;
    }
    if (!code.isEmpty() && m_collabHost->code() != code) m_collabHost->setCode(code);
    m_collabStateTimer->start();
    resetHistoryFeed(false);      // from now on the host's feed (attributed)
    refreshNameChip();
    refreshRoles();
    updateCollabState();
    m_collabPanel->clearHostState();
    m_collabPanel->setLeaveText(tr("Stop hosting"));
    m_collabPanel->setSessionLine(tr("Hosting · code %1").arg(m_collabHost->code()));
    m_collabDock->show();
    m_actJoin->setEnabled(false);
    m_actLeave->setEnabled(true);
    m_actLeave->setText(tr("&Stop hosting"));
    refreshCollabPeople();
    refreshShareLists();
    if (auto *cue = m_cueListView ? m_cueListView->nextCue() : nullptr)
        m_collabHost->setHostCue(cue->id());
    return true;
}

void MainWindow::ensureCollabHost()
{
    if (!m_collabHost) {
        m_collabHost = std::make_unique<collab::CollabHost>();
        connect(m_collabHost.get(), &collab::CollabHost::peopleChanged, this, &MainWindow::refreshCollabPeople);
        connect(m_collabHost.get(), &collab::CollabHost::peopleChanged, this, &MainWindow::refreshRoles);
        connect(m_collabHost.get(), &collab::CollabHost::changesApplied, this,
                [this](const QJsonArray &ops, const QUuid &byId, const QString &byName) {
            if (m_history && m_workspace) m_history->addOps(ops, m_workspace.get(), byId, byName);
        });
        connect(m_collabHost.get(), &collab::CollabHost::notice, this, [this](const QString &t) {
            statusBar()->showMessage(t, 6000);
        });
        connect(m_collabHost.get(), &collab::CollabHost::guestJoined, this, [this](const QString &n) {
            statusBar()->showMessage(tr("%1 joined the show").arg(n), 4000);
        });
        connect(m_collabHost.get(), &collab::CollabHost::guestLeft, this, [this](const QString &n) {
            statusBar()->showMessage(tr("%1 left the show").arg(n), 4000);
        });
        connect(m_collabHost.get(), &collab::CollabHost::editedBy, this, [this](const QString &n) {
            statusBar()->showMessage(tr("Edited by %1").arg(n), 2000);
        });
        // Shared outputs (docs/dev/collaboration.md, Part 2). The router and the
        // transport forwarder can stay installed: with nothing hosted or no roles
        // assigned the host answers "run it here".
        if (m_goEngine) {
            QPointer<collab::CollabHost> host(m_collabHost.get());
            m_goEngine->setRouter(
                [host](const cues::Cue *c) {
                    return host ? host->route(c) : QList<collab::RouteDest>();
                },
                [host](const QUuid &machine, const cues::Cue *c, collab::RunPart part) {
                    return host && c && host->sendRun(machine, c->id(), part);
                });
            m_goEngine->setTransportForwarder([host](const QString &what, double seconds) {
                if (host) host->sendTransport(what, seconds);
            });
        }
        // A machine playing for us ended a cue by itself: auto-follow carries on here.
        connect(m_collabHost.get(), &collab::CollabHost::remoteCueFinished, this,
                [this](const QUuid &cue, const QUuid &) {
            if (m_goEngine) m_goEngine->noteRemoteFinished(cue);
        });
        // What the other machines are playing shows on the cue list and goes to every guest.
        connect(m_collabHost.get(), &collab::CollabHost::remotePlayingChanged, this, [this] {
            m_hostPlaying = collabHosting() ? m_collabHost->remotePlaying() : QSet<QUuid>();
            const QSet<QUuid> shown = m_runningCueIds | m_hostPlaying;
            if (m_model) m_model->setRunningCueIds(shown);
            for (auto &m : m_detachedModels) if (m) m->setRunningCueIds(shown);
            updateCollabState();
        });
        connect(m_collabHost.get(), &collab::CollabHost::notice, this, [this](const QString &t) {
            statusBar()->showMessage(t, 8000);
        });
        // A guest's GO is this computer's GO: same cue, same engine. It skips
        // the safe key (that's a guard on this keyboard, not on the guest).
        connect(m_collabHost.get(), &collab::CollabHost::goRequested, this, [this](const QString &n) {
            onGoRequested();
            statusBar()->showMessage(tr("GO from %1").arg(n), 2000);
        });
        // Part 3: a guest's GO on the guest's own standby: that exact cue,
        // and the host's playhead stays put.
        connect(m_collabHost.get(), &collab::CollabHost::goCueRequested, this, &MainWindow::collabFireGuestCue);
        connect(m_collabHost.get(), &collab::CollabHost::panicRequested, this, [this](const QString &n) {
            if (m_actPanic) m_actPanic->trigger();
            statusBar()->showMessage(tr("Panic from %1").arg(n), 3000);
        });
        connect(m_collabHost.get(), &collab::CollabHost::saveRequested, this, [this](const QString &n) {
            if (m_currentPath.isEmpty()) {
                statusBar()->showMessage(tr("%1 asked to save; save the show here first "
                                            "(it has no file yet)").arg(n), 6000);
                return;
            }
            if (saveTo(m_currentPath)) statusBar()->showMessage(tr("Saved for %1").arg(n), 3000);
        });
    }
}

void MainWindow::showHostDialog()
{
    if (collabGuestJoined()) {
        statusBar()->showMessage(tr("Leave the show you joined before hosting one."), 4000);
        return;
    }
    auto *dlg = new ui::CollabDialog(ui::CollabDialog::Mode::Host, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    m_collabDialog = dlg;
    wireRolesEditor(dlg);
    dlg->setAllowEdit(m_collabAllowEdit);
    dlg->setAllowGo(m_collabAllowGo);
    dlg->setGuestGoOwn(m_collabGuestGoOwn);
    connect(dlg, &ui::CollabDialog::guestGoOwnChanged, this, [this](bool own) {
        m_collabGuestGoOwn = own;
        QSettings(QStringLiteral("ServeGaming"), QStringLiteral("quewi"))
            .setValue(QStringLiteral("collab/guestGoOwn"), own);
        updateCollabState();
    });
    wireShareLists();
    refreshShareLists();
    auto refresh = [this, dlg] {
        const bool on = collabHosting();
        dlg->setRunning(on);
        if (on) {
            dlg->setCode(m_collabHost->code());
            QStringList addrs;
            for (const auto &a : QHostInfo::fromName(QHostInfo::localHostName()).addresses())
                if (a.protocol() == QAbstractSocket::IPv4Protocol && !a.isLoopback())
                    addrs << a.toString();
            dlg->setAddressLine(tr("%1 · %2 · port %3")
                                    .arg(computerName(),
                                         addrs.isEmpty() ? tr("no network address") : addrs.join(QStringLiteral(", ")))
                                    .arg(m_collabHost->port()));
            dlg->setPeople(m_collabHost->people());
        }
    };
    connect(dlg, &ui::CollabDialog::startRequested, this, [this, refresh, dlg] {
        dlg->setBusy(true);
        if (!startHosting(0, {})) dlg->setStatus(tr("Couldn't start: %1").arg(m_collabHost ? m_collabHost->error() : QString()), true);
        dlg->setBusy(false);
        refresh();
    });
    connect(dlg, &ui::CollabDialog::stopRequested, this, [this, refresh] {
        leaveCollab();
        refresh();
    });
    connect(dlg, &ui::CollabDialog::allowEditChanged, this, [this](bool on) {
        m_collabAllowEdit = on;
        updateCollabState();
    });
    connect(dlg, &ui::CollabDialog::allowGoChanged, this, [this](bool on) {
        m_collabAllowGo = on;
        updateCollabState();
    });
    ensureCollabHost();
    connect(m_collabHost.get(), &collab::CollabHost::peopleChanged, dlg, refresh);
    refresh();
    dlg->show();
}

void MainWindow::updateCollabState()
{
    if (!collabHosting()) return;
    collab::HostState s;
    if (auto *cue = m_cueListView ? m_cueListView->nextCue() : nullptr) s.standby = cue->id();
    const QSet<QUuid> playingNow = m_runningCueIds | m_collabHost->remotePlaying();
    s.playing = QList<QUuid>(playingNow.cbegin(), playingNow.cend());
    std::sort(s.playing.begin(), s.playing.end());
    s.locked = m_showMode;
    s.allowEdit = m_collabAllowEdit;
    s.allowGo = m_collabAllowGo;
    s.guestGoOwn = m_collabGuestGoOwn;
    s.dirty = m_workspace && m_workspace->isDirty();
    s.path = m_currentPath;
    m_collabHost->setState(s);
    refreshShareLists();     // lists added / renamed: the ticks follow (cheap when nothing changed)
}

void MainWindow::refreshCollabPeople()
{
    if (m_inspector) m_inspector->refreshPlaysOn();   // who can be picked changed
    auto label = [this](const QUuid &id) { return collabCueLabel(id); };
    // The panel colours people by id: use the computer's id (as the name
    // chip and Edit History do), so one person is one colour everywhere.
    auto byMachine = [](QVector<collab::Person> people) {
        for (auto &p : people)
            if (!p.machineId.isNull()) p.id = p.machineId;
        return people;
    };
    if (collabHosting()) m_collabPanel->setPeople(byMachine(m_collabHost->people()), label);
    else if (m_collabGuest) m_collabPanel->setPeople(byMachine(m_collabGuest->people()), label);
}

// The host opened / closed / made a new show: the guests follow.
void MainWindow::collabWorkspaceSwapped()
{
    if (collabHosting()) {
        m_collabHost->setWorkspace(m_workspace.get());
        updateCollabState();
    }
    // A new show: its own history, and its own "who plays what".
    resetHistoryFeed(true);
    if (m_workspace && m_workspace->outputRoles())
        connect(m_workspace->outputRoles(), &core::OutputRoles::changed, this, &MainWindow::refreshRoles,
                Qt::UniqueConnection);
    refreshRoles();
    refreshShareLists();
}

// ── Joining ─────────────────────────────────────────────────────────────────

void MainWindow::showJoinDialog()
{
    if (collabHosting()) {
        statusBar()->showMessage(tr("Stop hosting before joining another show."), 4000);
        return;
    }
    auto *dlg = new ui::CollabDialog(ui::CollabDialog::Mode::Join, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    m_collabDialog = dlg;
    dlg->setMyName(collab::Identity::myName());

    if (!m_collabDiscovery) m_collabDiscovery = std::make_unique<collab::CollabDiscovery>();
    if (!m_collabDiscovery->start())
        dlg->setStatus(tr("Can't look for shows on this network (port busy); type the host's address."), false);
    connect(m_collabDiscovery.get(), &collab::CollabDiscovery::hostsChanged, dlg,
            [this, dlg] { dlg->setHosts(m_collabDiscovery->hosts()); });
    dlg->setHosts(m_collabDiscovery->hosts());
    connect(dlg, &QDialog::finished, this, [this] {
        if (m_collabDiscovery) m_collabDiscovery->stop();
    });
    connect(dlg, &ui::CollabDialog::joinRequested, this,
            [this, dlg](const QString &address, quint16 port, const QString &name, const QString &code) {
        collab::Identity::setMyName(name);
        // Joining replaces the open show with the host's.
        if (!maybeSaveChanges()) return;
        QHostAddress addr(address);
        if (addr.isNull()) {
            const auto info = QHostInfo::fromName(address);
            for (const auto &a : info.addresses())
                if (a.protocol() == QAbstractSocket::IPv4Protocol) { addr = a; break; }
            if (addr.isNull() && !info.addresses().isEmpty()) addr = info.addresses().first();
        }
        if (addr.isNull()) {
            dlg->setStatus(tr("Can't find %1 on the network.").arg(address), true);
            return;
        }
        dlg->setBusy(true);
        dlg->setStatus(tr("Connecting…"), false);
        joinSession(addr, port, name, code);
    });
    dlg->show();
}

void MainWindow::joinSession(const QHostAddress &address, quint16 port,
                             const QString &name, const QString &code)
{
    if (collabHosting()) return;
    if (!m_collabGuest) {
        m_collabGuest = std::make_unique<collab::CollabGuest>();
        connect(m_collabGuest.get(), &collab::CollabGuest::changesReceived, this,
                [this](const QJsonArray &ops, const QUuid &byId, const QString &byName) {
            if (m_history && m_workspace) m_history->addOps(ops, m_workspace.get(), byId, byName);
        });
        connect(m_collabGuest.get(), &collab::CollabGuest::snapshotReady, this, &MainWindow::onGuestSnapshot);
        connect(m_collabGuest.get(), &collab::CollabGuest::refused, this, [this](const QString &why) {
            if (m_collabDialog) {
                m_collabDialog->setBusy(false);
                m_collabDialog->setStatus(why, true);
            } else {
                statusBar()->showMessage(tr("Couldn't join: %1").arg(why), 8000);
            }
        });
        connect(m_collabGuest.get(), &collab::CollabGuest::left, this, &MainWindow::onGuestLeft);
        connect(m_collabGuest.get(), &collab::CollabGuest::stateChanged, this, [this] {
            const auto st = m_collabGuest->state();
            m_hostPlaying = QSet<QUuid>(st.playing.cbegin(), st.playing.cend());
            const QSet<QUuid> shown = m_runningCueIds | m_hostPlaying;
            if (m_model) m_model->setRunningCueIds(shown);
            for (auto &m : m_detachedModels) if (m) m->setRunningCueIds(shown);
            m_collabPanel->setHostState(st, [this](const QUuid &id) { return collabCueLabel(id); });
            applyCollabReadOnly();
            updateTitle();
        });
        connect(m_collabGuest.get(), &collab::CollabGuest::peopleChanged, this, &MainWindow::refreshCollabPeople);
        // Shared outputs: the host asks this computer to play (part of) a cue.
        // This is the one exception to "a guest's copy never fires", so it goes
        // straight to the engine, past collabBlocksLocalFire().
        connect(m_collabGuest.get(), &collab::CollabGuest::runRequested, this,
                [this](const QUuid &cue, collab::RunPart part) {
            if (m_goEngine && !m_goEngine->fireRemoteAction(cue, part))
                statusBar()->showMessage(tr("The host asked for a cue this copy doesn't have."), 4000);
        });
        connect(m_collabGuest.get(), &collab::CollabGuest::transportRequested, this,
                [this](const QString &what, double seconds) {
            if (m_goEngine) m_goEngine->applyTransport(what, seconds);
        });
        if (m_goEngine)
            connect(m_goEngine.get(), &GoEngine::remoteCueFinished, this, [this](const QUuid &cue) {
                if (collabGuestJoined()) m_collabGuest->reportFinished(cue);
            });
        // Tell the host what this computer is playing for it (only on change).
        auto *playTimer = new QTimer(this);
        playTimer->setObjectName(QStringLiteral("collabRolePlayTimer"));
        playTimer->setInterval(150);
        connect(playTimer, &QTimer::timeout, this, [this, playTimer] {
            if (!collabGuestJoined() || !m_goEngine) return;
            const auto ids = m_goEngine->remotePlayingIds();
            QVariantList cur;
            for (const auto &id : ids) cur << id.toString();
            if (playTimer->property("last").toList() == cur) return;
            playTimer->setProperty("last", cur);
            m_collabGuest->reportPlaying(ids);
        });
        playTimer->start();
        connect(m_collabGuest.get(), &collab::CollabGuest::notice, this, [this](const QString &t) {
            statusBar()->showMessage(t, 6000);
        });
        connect(m_collabGuest.get(), &collab::CollabGuest::undoReset, this, [this] {
            statusBar()->showMessage(tr("Someone changed the cue order; your undo history starts again here."), 4000);
        });
        // A file the host sent: the cues that use it can load now.
        connect(m_collabGuest.get(), &collab::CollabGuest::fileArrived, this,
                [this](const QString &hostPath, const QString &) {
            if (!m_workspace) return;
            for (const auto &list : m_workspace->cueLists())
                for (int r = 0; r < list->cueCount(); ++r)
                    if (auto *ac = video::VideoCue::audioOf(list->cueAt(r));
                        ac && ac->filePath() == hostPath)
                        ac->reloadFile();
        });
    }
    // Test hook: fetch every file from the host even if the same path exists
    // here (two quewis on one computer share a disk).
    m_collabGuest->setUseLocalFiles(!qEnvironmentVariableIsSet("QUEWI_COLLAB_FETCH_ALL"));
    m_collabGuest->connectTo(address, port, name, code);
}

void MainWindow::onGuestSnapshot()
{
    auto ws = m_collabGuest->takeWorkspace();
    if (!ws) return;
    // A fresh session with the host: it knows nothing of what we were playing for it.
    if (auto *t = findChild<QTimer *>(QStringLiteral("collabRolePlayTimer"))) t->setProperty("last", QVariant());
    const bool first = !m_collabPanel->property("guest").toBool();   // not a resync
    // Host paths stay in the cues; this maps them to a file here (the same
    // path if it exists on this computer, else the copy fetched from the host).
    collab::CollabGuest *guest = m_collabGuest.get();
    audio::AudioCue::setPathResolver([guest](const QString &p) { return guest->resolve(p); });
    installWorkspace(std::move(ws));
    m_currentPath.clear();
    if (m_mixView) m_mixView->setFireBlocked(tr("Joined %1's show: the host runs the console.")
                                                 .arg(m_collabGuest->hostName()));
    m_collabGuest->attach(m_workspace.get());
    m_workspace->undoStack()->clear();
    m_workspace->markClean();
    prewarmAudioCues();          // asks the host for the files it'll need
    m_collabPanel->setProperty("guest", true);
    m_collabPanel->setLeaveText(tr("Leave"));
    m_collabPanel->setSessionLine(tr("Joined %1 · %2").arg(m_collabGuest->hostName(), m_workspace->name()));
    m_collabPanel->setHostState(m_collabGuest->state(), [this](const QUuid &id) { return collabCueLabel(id); });
    m_collabDock->show();
    m_actHost->setEnabled(false);
    m_actJoin->setEnabled(false);
    m_actLeave->setEnabled(true);
    m_actLeave->setText(tr("&Leave the session"));
    refreshCollabPeople();
    applyCollabReadOnly();
    updateTitle();
    resetHistoryFeed(first);      // joined: everyone's edits, attributed
    if (m_workspace->outputRoles())
        connect(m_workspace->outputRoles(), &core::OutputRoles::changed, this, &MainWindow::refreshRoles,
                Qt::UniqueConnection);
    refreshNameChip();
    refreshRoles();
    if (first && m_collabDialog) m_collabDialog->accept();
    statusBar()->showMessage(first ? tr("Joined %1").arg(m_collabGuest->hostName())
                                   : tr("Back in step with the host"), 4000);
}

void MainWindow::onGuestLeft(const QString &why)
{
    // A join that never got as far as the host's show (wrong code, refused,
    // no answer) leaves the user's own show exactly as it was.
    if (!m_collabPanel->property("guest").toBool()) {
        audio::AudioCue::setPathResolver({});
        if (m_collabDialog) {
            m_collabDialog->setBusy(false);
            if (!why.isEmpty()) m_collabDialog->setStatus(why, true);
        } else if (!why.isEmpty()) {
            statusBar()->showMessage(tr("Couldn't join: %1").arg(why), 8000);
        }
        return;
    }
    collabKeepFetchedFiles();
    audio::AudioCue::setPathResolver({});
    if (m_mixView) m_mixView->setFireBlocked({});
    m_hostPlaying.clear();
    if (m_model) m_model->setRunningCueIds(m_runningCueIds);
    m_collabPanel->setProperty("guest", false);
    m_collabPanel->clearHostState();
    m_collabDock->hide();
    m_actHost->setEnabled(true);
    m_actJoin->setEnabled(true);
    m_actLeave->setEnabled(false);
    m_collabReadOnly = false;
    applyShowMode();
    // What's on screen is now a copy, not the host's show: keep it, but make
    // closing it ask.
    if (m_workspace) m_workspace->markModified();
    resetHistoryFeed(false);
    refreshNameChip();
    updateTitle();
    if (m_collabDialog) {
        m_collabDialog->setBusy(false);
        if (!why.isEmpty()) m_collabDialog->setStatus(why, true);
    }
    statusBar()->showMessage(why.isEmpty()
        ? tr("Left the show. What's on screen is a copy; save it if you want to keep it.")
        : tr("Disconnected from the host: %1. What's on screen is a copy.").arg(why), 10000);
}

void MainWindow::applyCollabReadOnly()
{
    const bool ro = collabGuestJoined() && !m_collabGuest->canEdit();
    if (ro == m_collabReadOnly) return;
    m_collabReadOnly = ro;
    applyShowMode();
}

void MainWindow::leaveCollab()
{
    if (collabHosting()) {
        m_collabHost->stop();
        m_collabStateTimer->stop();
        if (!m_hostPlaying.isEmpty()) {
            m_hostPlaying.clear();
            if (m_model) m_model->setRunningCueIds(m_runningCueIds);
            for (auto &m : m_detachedModels) if (m) m->setRunningCueIds(m_runningCueIds);
        }
        m_collabDock->hide();
        m_actJoin->setEnabled(true);
        m_actLeave->setEnabled(false);
        m_actLeave->setText(tr("&Leave the session"));
        statusBar()->showMessage(tr("Stopped hosting"), 3000);
        resetHistoryFeed(false);
        refreshNameChip();
        refreshShareLists();
        return;
    }
    if (collabGuestJoined()) m_collabGuest->leave();   // → left("") → onGuestLeft
}

// End-to-end test hooks, only with QUEWI_TEST_HOOKS set (tests/e2e):
//   /quewi/test/showMode i     — Show Mode on/off, no PIN (a PIN prompt would
//                                hang an offscreen test copy)
//   /quewi/test/grab s         — save a picture of the window to that path
void MainWindow::registerTestHooks()
{
    if (!qEnvironmentVariableIsSet("QUEWI_TEST_HOOKS") || !m_oscEngine) return;
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/showMode"), [this](const osc::Message &m) {
        const bool on = !m.args.empty() && std::holds_alternative<qint32>(m.args[0].value)
                        && std::get<qint32>(m.args[0].value) != 0;
        QMetaObject::invokeMethod(this, [this, on] {
            m_showMode = on;
            if (m_actShowMode) { QSignalBlocker b(m_actShowMode); m_actShowMode->setChecked(on); }
            applyShowMode();
            updateCollabState();
        }, Qt::QueuedConnection);
    });
    // [s role, s machineName] assigns a role ("sound" / "video" / "control") to
    // the connected machine (or the host) with that name; a name of "-" clears it.
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/setRole"), [this](const osc::Message &m) {
        if (m.args.size() < 2 || !std::holds_alternative<QString>(m.args[0].value)
            || !std::holds_alternative<QString>(m.args[1].value)) return;
        const QString role = std::get<QString>(m.args[0].value);
        const QString who = std::get<QString>(m.args[1].value);
        QMetaObject::invokeMethod(this, [this, role, who] {
            if (!collabHosting() || !m_workspace || !m_workspace->outputRoles()) return;
            if (who == QLatin1String("-")) {
                m_workspace->outputRoles()->setRole(role, QUuid());
                return;
            }
            const QUuid id = m_collabHost->connectedMachineByName(who);
            if (!id.isNull()) m_workspace->outputRoles()->setRole(role, id, who);
            else fprintf(stderr, "SETROLE: nobody called %s is here\n", qPrintable(who));
        }, Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/importQLab"), [this](const osc::Message &m) {
        if (m.args.empty() || !std::holds_alternative<QString>(m.args[0].value)) return;
        const QString path = std::get<QString>(m.args[0].value);
        QMetaObject::invokeMethod(this, [this, path] {
            QString summary, error;
            const bool ok = importQLabFrom(path, &summary, &error);
            fprintf(stderr, "QLAB IMPORT %s: %s\n", ok ? "ok" : "failed",
                    qPrintable(ok ? summary : error));
            fflush(stderr);
        }, Qt::QueuedConnection);
    });
    // [i width] sets the Inspector dock's width (as dragging the divider
    // would); replies /quewi/test/reply/inspectorWidth i with the width.
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/inspectorWidth"), [this](const osc::Message &m) {
        osc::Destination to;
        to.host = m_oscEngine->lastSenderHost();
        to.port = m_oscEngine->lastSenderPort();
        to.transport = osc::Destination::Udp;
        int set = -1;
        if (!m.args.empty() && std::holds_alternative<qint32>(m.args[0].value))
            set = std::get<qint32>(m.args[0].value);
        QMetaObject::invokeMethod(this, [this, to, set] {
            if (set > 0 && m_inspectorDock)
                resizeDocks({ m_inspectorDock }, { set }, Qt::Horizontal);
            osc::Message r;
            r.address = QStringLiteral("/quewi/test/reply/inspectorWidth");
            r.args = { osc::Argument::i(m_inspectorDock ? m_inspectorDock->width() : -1) };
            // And the minimum the rest of the window claims (what squeezes it).
            if (auto *c = centralWidget()) r.args.push_back(osc::Argument::i(c->minimumSizeHint().width()));
            m_oscEngine->sendReply(to, r);
        }, Qt::QueuedConnection);
    });
    // [s name] adds an empty Normal cue list (no tab switch).
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/addList"), [this](const osc::Message &m) {
        if (m.args.empty() || !std::holds_alternative<QString>(m.args[0].value)) return;
        const QString name = std::get<QString>(m.args[0].value);
        QMetaObject::invokeMethod(this, [this, name] {
            if (!m_workspace) return;
            m_workspace->addCueList(std::make_unique<core::CueList>(name));
            rebuildListTabs();
        }, Qt::QueuedConnection);
    });
    // [s listName] presses that list's GO button on the transport bar (the
    // real wiring, not a shortcut) and replies /quewi/test/reply/goList with
    // [fired cue number (-1 none), the list's standby cue number after (-1
    // none), the number of per-list GO buttons showing].
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/goList"), [this](const osc::Message &m) {
        if (m.args.empty() || !std::holds_alternative<QString>(m.args[0].value)) return;
        const QString name = std::get<QString>(m.args[0].value);
        osc::Destination to;
        to.host = m_oscEngine->lastSenderHost();
        to.port = m_oscEngine->lastSenderPort();
        to.transport = osc::Destination::Udp;
        QMetaObject::invokeMethod(this, [this, name, to] {
            core::CueList *list = nullptr;
            if (m_workspace)
                for (const auto &l : m_workspace->cueLists())
                    if (l->name() == name && l->kind() == core::CueList::Kind::Normal) { list = l.get(); break; }
            double fired = -1;
            auto conn = connect(m_goEngine.get(), &GoEngine::cueFired, this,
                                [&fired](cues::Cue *c) { if (fired < 0 && c) fired = c->number(); });
            QPushButton *btn = (list && m_transport) ? m_transport->listGoButton(list->id().toString()) : nullptr;
            if (btn) btn->click();
            disconnect(conn);
            auto *next = list ? standbyCueFor(list) : nullptr;
            int shown = 0;
            if (m_transport)
                for (const auto &l : m_workspace->cueLists())
                    if (auto *b = m_transport->listGoButton(l->id().toString()); b && b->isVisibleTo(m_transport)
                        && !b->isHidden())
                        ++shown;
            osc::Message r;
            r.address = QStringLiteral("/quewi/test/reply/goList");
            r.args = { osc::Argument::f(float(fired)), osc::Argument::f(float(next ? next->number() : -1.0)),
                       osc::Argument::i(btn ? shown : -1) };
            m_oscEngine->sendReply(to, r);
        }, Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/windowSize"), [this](const osc::Message &m) {
        if (m.args.size() < 2 || !std::holds_alternative<qint32>(m.args[0].value)
            || !std::holds_alternative<qint32>(m.args[1].value)) return;
        const int w = std::get<qint32>(m.args[0].value), h = std::get<qint32>(m.args[1].value);
        QMetaObject::invokeMethod(this, [this, w, h] { resize(w, h); }, Qt::QueuedConnection);
    });
    // Replies /quewi/test/reply/history s JSON: the last 50 history entries
    // [{who, text}] and this computer's name ("me").
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/history"), [this](const osc::Message &) {
        osc::Destination to;
        to.host = m_oscEngine->lastSenderHost();
        to.port = m_oscEngine->lastSenderPort();
        to.transport = osc::Destination::Udp;
        QMetaObject::invokeMethod(this, [this, to] {
            QJsonArray arr;
            if (m_history) {
                const auto &es = m_history->entries();
                for (qsizetype i = std::max<qsizetype>(0, es.size() - 50); i < es.size(); ++i)
                    arr.append(QJsonObject{ { QStringLiteral("who"), es[i].whoName },
                                            { QStringLiteral("text"), es[i].text } });
            }
            const QJsonObject o{ { QStringLiteral("me"), collab::Identity::myName() },
                                 { QStringLiteral("entries"), arr } };
            osc::Message r;
            r.address = QStringLiteral("/quewi/test/reply/history");
            r.args = { osc::Argument::s(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))) };
            m_oscEngine->sendReply(to, r);
        }, Qt::QueuedConnection);
    });
    // [i on] — the ACTIVE strip's Waveform toggle.
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/activeWaveform"), [this](const osc::Message &m) {
        const bool on = !m.args.empty() && std::holds_alternative<qint32>(m.args[0].value)
                        && std::get<qint32>(m.args[0].value) != 0;
        QMetaObject::invokeMethod(this, [this, on] {
            if (m_activePanel) m_activePanel->setWaveformMode(on);
        }, Qt::QueuedConnection);
    });
    // Replies /quewi/test/reply/activeRows s JSON: the ACTIVE strip's rows
    // [{wave: shown?, waveH, bar: shown?}].
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/activeRows"), [this](const osc::Message &) {
        osc::Destination to;
        to.host = m_oscEngine->lastSenderHost();
        to.port = m_oscEngine->lastSenderPort();
        to.transport = osc::Destination::Udp;
        QMetaObject::invokeMethod(this, [this, to] {
            QJsonArray arr;
            if (m_activePanel) {
                for (auto *row : m_activePanel->findChildren<QWidget *>(QStringLiteral("activeCueRow"))) {
                    auto *wave = row->findChild<QWidget *>(QStringLiteral("activeCueWave"));
                    arr.append(QJsonObject{
                        { QStringLiteral("wave"), wave && wave->isVisibleTo(row) },
                        { QStringLiteral("waveH"), wave ? wave->height() : 0 } });
                }
            }
            const QJsonObject o{ { QStringLiteral("waveformMode"), m_activePanel && m_activePanel->waveformMode() },
                                 { QStringLiteral("rows"), arr } };
            osc::Message r;
            r.address = QStringLiteral("/quewi/test/reply/activeRows");
            r.args = { osc::Argument::s(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))) };
            m_oscEngine->sendReply(to, r);
        }, Qt::QueuedConnection);
    });
    // Replies /quewi/test/reply/inspectorMetrics s JSON: what the Inspector and
    // the window measure right now. "contentMin" over "viewport" means the
    // right-hand side of the panel is cut off; "windowMin" is how narrow the
    // window can go; "widest" names the widgets asking for the most room.
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/inspectorMetrics"), [this](const osc::Message &) {
        osc::Destination to;
        to.host = m_oscEngine->lastSenderHost();
        to.port = m_oscEngine->lastSenderPort();
        to.transport = osc::Destination::Udp;
        QMetaObject::invokeMethod(this, [this, to] {
            QJsonObject o;
            auto *scroll = m_inspector ? m_inspector->findChild<QScrollArea *>(QStringLiteral("inspectorScroll"))
                                       : nullptr;
            QWidget *content = scroll ? scroll->widget() : nullptr;
            o[QStringLiteral("dock")] = m_inspectorDock ? m_inspectorDock->width() : -1;
            o[QStringLiteral("dockMin")] = m_inspectorDock ? m_inspectorDock->minimumSizeHint().width() : -1;
            o[QStringLiteral("floating")] = m_inspectorDock && m_inspectorDock->isFloating();
            o[QStringLiteral("inspector")] = m_inspector ? m_inspector->width() : -1;
            o[QStringLiteral("inspectorMin")] = m_inspector ? m_inspector->minimumSizeHint().width() : -1;
            o[QStringLiteral("viewport")] = scroll ? scroll->viewport()->width() : -1;
            o[QStringLiteral("content")] = content ? content->width() : -1;
            o[QStringLiteral("contentMin")] = content ? content->minimumSizeHint().width() : -1;
            o[QStringLiteral("window")] = width();
            o[QStringLiteral("windowMin")] = std::max(minimumSizeHint().width(), minimumWidth());
            o[QStringLiteral("centralMin")] = centralWidget() ? centralWidget()->minimumSizeHint().width() : -1;
            // Anything in the panel that sticks out past its right edge.
            int overhang = 0;
            QJsonArray widest;
            if (content && scroll) {
                const int edge = scroll->viewport()->width();
                for (auto *w : content->findChildren<QWidget *>()) {
                    if (!w->isVisibleTo(content)) continue;
                    const int right = w->mapTo(content, QPoint(w->width(), 0)).x();
                    overhang = std::max(overhang, right - edge);
                    if (w->minimumSizeHint().width() > 150)
                        widest.append(QStringLiteral("%1/%2 min %3")
                                          .arg(QString::fromLatin1(w->metaObject()->className()), w->objectName())
                                          .arg(w->minimumSizeHint().width()));
                }
            }
            // Fields squeezed too small to read or hit.
            QJsonArray crushed;
            if (content)
                for (auto *w : content->findChildren<QWidget *>()) {
                    if (!w->isVisibleTo(content)) continue;
                    const bool field = qobject_cast<QAbstractSpinBox *>(w) || qobject_cast<QComboBox *>(w)
                                       || (qobject_cast<QLineEdit *>(w)
                                           && !qobject_cast<QAbstractSpinBox *>(w->parentWidget())
                                           && !qobject_cast<QComboBox *>(w->parentWidget()));
                    if (field && w->width() < 44)
                        crushed.append(QStringLiteral("%1 %2 px")
                                           .arg(QString::fromLatin1(w->metaObject()->className())).arg(w->width()));
                }
            o[QStringLiteral("crushed")] = crushed;
            o[QStringLiteral("overhang")] = overhang;
            o[QStringLiteral("widest")] = widest;
            osc::Message r;
            r.address = QStringLiteral("/quewi/test/reply/inspectorMetrics");
            r.args = { osc::Argument::s(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))) };
            m_oscEngine->sendReply(to, r);
        }, Qt::QueuedConnection);
    });
    // [i on] floats the Inspector dock (as dragging it out would), or docks it.
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/inspectorFloat"), [this](const osc::Message &m) {
        const bool on = !m.args.empty() && std::holds_alternative<qint32>(m.args[0].value)
                        && std::get<qint32>(m.args[0].value) != 0;
        QMetaObject::invokeMethod(this, [this, on] {
            if (m_inspectorDock) m_inspectorDock->setFloating(on);
        }, Qt::QueuedConnection);
    });
    // [s "classic"|"new"] switches the Inspector's design (as View → Inspector
    // Design does, but without remembering it: a test must not change the
    // operator's own setting). Replies /quewi/test/reply/inspectorDesign s.
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/inspectorDesign"), [this](const osc::Message &m) {
        osc::Destination to;
        to.host = m_oscEngine->lastSenderHost();
        to.port = m_oscEngine->lastSenderPort();
        to.transport = osc::Destination::Udp;
        QString want;
        if (!m.args.empty() && std::holds_alternative<QString>(m.args[0].value))
            want = std::get<QString>(m.args[0].value);
        QMetaObject::invokeMethod(this, [this, to, want] {
            if (!want.isEmpty()) setInspectorDesign(want, false);
            osc::Message r;
            r.address = QStringLiteral("/quewi/test/reply/inspectorDesign");
            r.args = { osc::Argument::s(inspectorDesign()) };
            m_oscEngine->sendReply(to, r);
        }, Qt::QueuedConnection);
    });
    // [i w, i h] resizes the floating Inspector window.
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/inspectorFloatSize"), [this](const osc::Message &m) {
        if (m.args.size() < 2 || !std::holds_alternative<qint32>(m.args[0].value)
            || !std::holds_alternative<qint32>(m.args[1].value)) return;
        const int w = std::get<qint32>(m.args[0].value), h = std::get<qint32>(m.args[1].value);
        QMetaObject::invokeMethod(this, [this, w, h] {
            if (m_inspectorDock && m_inspectorDock->isFloating()) m_inspectorDock->resize(w, h);
        }, Qt::QueuedConnection);
    });
    // [s path] saves a picture of just the Inspector.
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/grabInspector"), [this](const osc::Message &m) {
        if (m.args.empty() || !std::holds_alternative<QString>(m.args[0].value)) return;
        const QString path = std::get<QString>(m.args[0].value);
        QMetaObject::invokeMethod(this, [this, path] {
            if (m_inspector) m_inspector->grab().save(path);
        }, Qt::QueuedConnection);
    });
    m_oscEngine->subscribe(QStringLiteral("/quewi/test/grab"), [this](const osc::Message &m) {
        if (m.args.empty() || !std::holds_alternative<QString>(m.args[0].value)) return;
        const QString path = std::get<QString>(m.args[0].value);
        QMetaObject::invokeMethod(this, [this, path] { grab().save(path); }, Qt::QueuedConnection);
    });
    registerCollabPart3TestHooks();
}

// The cue the operator is on, for the people list.
void MainWindow::noteCollabSelection()
{
    auto *cue = m_cueListView ? m_cueListView->nextCue() : nullptr;
    const QUuid id = cue ? cue->id() : QUuid();
    if (collabHosting()) {
        m_collabHost->setHostCue(id);
        updateCollabState();
    } else if (collabGuestJoined()) {
        m_collabGuest->setMyCue(id);
    }
}
